/*
 * PMPlayer Advance HP - WiliMini Media Engine H.264 High Profile playback backend
 *
 * Bridges PMPlayer Advance's file browser / playback dispatch to WiliMini's
 * Media Engine HW-MC H.264 High Profile player (psp_video_play + GeYuvRenderer).
 */
#include "hp_play.h"

#include <pspdisplay.h>
#include <pspgu.h>
#include <pspkernel.h>
#include <pspctrl.h>
#include <psppower.h>

#include <algorithm>
#include <cstdint>
#include <pspctrl.h>
#include <psppower.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>

extern "C" {
#include "psp_video.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include "common/graphics.h"
#include "me_boot_start.h"
}

#include "ge_yuv_renderer.hpp"

namespace {

int g_hp_bridge_loaded = 0;
int g_hp_me_taken_over = 0;
char g_hp_error[256];

inline void* vramAddr(unsigned offset) {
    return reinterpret_cast<void*>(0x44000000u + offset);
}

class HpPresenter {
public:
    HpPresenter() {
        std::memset(vramAddr(0), 0, 3 * kFrameBytes);
        sceDisplaySetMode(0, 480, 272);
        sceGuStart(GU_DIRECT, commands_);
        sceGuDrawBuffer(GU_PSM_8888, nullptr, 512);
        sceGuDispBuffer(480, 272, reinterpret_cast<void*>(kFrameBytes), 512);
        sceGuOffset(2048 - 240, 2048 - 136);
        sceGuViewport(2048, 2048, 480, 272);
        sceGuScissor(0, 0, 480, 272);
        sceGuEnable(GU_SCISSOR_TEST);
        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuDisplay(GU_TRUE);
        sceDisplaySetFrameBuf(vramAddr(kFrameBytes), 512,
                              PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
    }

    int present(const void* pixels, PspVideoPixelFormat format, const PspVideoStatus* status) {
        if (!status) return 0;
        const PspVideoYuvFrame* yuv =
            (pixels && format == PSP_VIDEO_PIXEL_FORMAT_YUV420P)
                ? static_cast<const PspVideoYuvFrame*>(pixels)
                : nullptr;
        const bool validYuv = yuv && yuv->planes[0] && yuv->planes[1] && yuv->planes[2] &&
                              yuv->width > 1 && yuv->height > 1;
        const bool hasOverlay =
            status->controls_visible || status->seeking || status->paused || status->buffering;

        // Only wait for VBlank if the previous NEXTFRAME flip has not latched yet.
        if (hasFlipped_ && sceDisplayGetVcount() == lastFlipVcount_) {
            sceDisplayWaitVblankStart();
        }

        const unsigned drawOffset = page_ * kFrameBytes;
        sceGuStart(GU_DIRECT, commands_);
        sceGuOffset(2048 - 240, 2048 - 136);
        sceGuViewport(2048, 2048, 480, 272);
        sceGuScissor(0, 0, 480, 272);
        sceGuEnable(GU_SCISSOR_TEST);
        sceGuDisable(GU_DEPTH_TEST);
        sceGuDisable(GU_CULL_FACE);
        sceGuDisable(GU_ALPHA_TEST);

        if (validYuv && !hasOverlay) {
            // Zero-copy fast path: convert YUV directly into the display page.
            sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(drawOffset), 512);
            yuv_.draw(*yuv, 480, 272, 270, 480, 270);
            cleanPage_ = static_cast<int>(page_);
        } else {
            if (validYuv) {
                sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(2u * kFrameBytes), 512);
                yuv_.draw(*yuv, 480, 272, 270, 480, 270);
                sceGuTexSync();
                cleanPage_ = 2;
            }
            sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(drawOffset), 512);
            if (cleanPage_ < 0) {
                fillRect(0, 0, 480, 272, 0xff000000u);
            } else if (!validYuv && hasOverlay && cleanPage_ == static_cast<int>(page_)) {
                sceGuCopyImage(GU_PSM_8888, 0, 0, 480, 272, 512, vramAddr(cleanPage_ * kFrameBytes),
                               0, 0, 512, vramAddr(2u * kFrameBytes));
                sceGuTexSync();
                cleanPage_ = 2;
            } else if (cleanPage_ != static_cast<int>(page_)) {
                sceGuCopyImage(GU_PSM_8888, 0, 0, 480, 272, 512, vramAddr(cleanPage_ * kFrameBytes),
                               0, 0, 512, vramAddr(drawOffset));
                sceGuTexSync();
            }
        }

        if (hasOverlay) {
            drawMinimalOsd(*status);
        }

        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplaySetFrameBuf(vramAddr(drawOffset), 512,
                              PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
        lastFlipVcount_ = sceDisplayGetVcount();
        hasFlipped_ = true;
        page_ ^= 1u;
        return 0;
    }

private:
    static constexpr unsigned kFrameBytes = 512u * 272u * 4u;
    alignas(16) unsigned int commands_[16384]{};
    pspapp::GeYuvRenderer yuv_;
    unsigned page_ = 0;
    int cleanPage_ = -1;
    unsigned int lastFlipVcount_ = 0;
    bool hasFlipped_ = false;

    void fillRect(int x, int y, int w, int h, uint32_t abgr) {
        if (w <= 0 || h <= 0) return;
        struct V { uint32_t color; int16_t x, y, z; int16_t pad; };
        auto* v = static_cast<V*>(sceGuGetMemory(2 * sizeof(V)));
        v[0] = {abgr, static_cast<int16_t>(x), static_cast<int16_t>(y), 0, 0};
        v[1] = {abgr, static_cast<int16_t>(x + w), static_cast<int16_t>(y + h), 0, 0};
        sceGuDisable(GU_TEXTURE_2D);
        sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, nullptr, v);
    }

    void drawMinimalOsd(const PspVideoStatus& st) {
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);

        // Bottom translucent scrim + progress track.
        fillRect(0, 232, 480, 40, 0x99000000u);
        const int barX = 24, barY = 250, barW = 432, barH = 6;
        fillRect(barX, barY, barW, barH, 0x55ffffffu);
        if (st.duration_ms > 0) {
            const int64_t shown = st.seeking ? st.preview_ms : st.position_ms;
            const int64_t clamped = std::clamp<int64_t>(shown, 0, st.duration_ms);
            const int filled = static_cast<int>(barW * clamped / st.duration_ms);
            if (filled > 0) fillRect(barX, barY, filled, barH, 0xff9972fbu); // WiliMini pink
            fillRect(barX + filled - 2, barY - 2, 4, barH + 4, 0xffffffffu);
        }

        // Center pause glyph when paused.
        if (st.paused) {
            fillRect(216, 112, 48, 48, 0x88000000u);
            fillRect(228, 122, 8, 28, 0xffffffffu);
            fillRect(244, 122, 8, 28, 0xffffffffu);
        }
        sceGuDisable(GU_BLEND);
    }
};

int presentBridge(void* opaque, const void* pixels, PspVideoPixelFormat format,
                  const PspVideoStatus* status) {
    return static_cast<HpPresenter*>(opaque)->present(pixels, format, status);
}

} // namespace

extern "C" {

void hp_set_bridge_loaded(int loaded) {
    g_hp_bridge_loaded = loaded ? 1 : 0;
}

int hp_decoder_available(void) {
    return g_hp_bridge_loaded;
}

int hp_me_taken_over(void) {
    return g_hp_me_taken_over;
}

static void formatFfmpegFileUrl(const char* path, char* out, size_t cap) {
    if (!path || !out || cap == 0) return;
    if (std::strncmp(path, "file:", 5) == 0) {
        std::snprintf(out, cap, "%s", path);
    } else {
        std::snprintf(out, cap, "file:%s", path);
    }
}

int hp_file_is_h264(const char* path) {
    if (!path || !path[0]) return 0;
    char url[1024];
    formatFfmpegFileUrl(path, url, sizeof(url));
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, url, nullptr, nullptr) < 0) {
        return 0;
    }
    int isH264 = 0;
    if (avformat_find_stream_info(fmt, nullptr) >= 0) {
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const AVCodecParameters* par = fmt->streams[i]->codecpar;
            if (par->codec_type != AVMEDIA_TYPE_VIDEO) continue;
            if (par->codec_id == AV_CODEC_ID_H264) {
                isH264 = 1;
            }
            break;
        }
    }
    avformat_close_input(&fmt);
    return isH264;
}

int hp_file_needs_high_profile(const char* path) {
    if (!path || !path[0]) return 0;
    char url[1024];
    formatFfmpegFileUrl(path, url, sizeof(url));
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, url, nullptr, nullptr) < 0) {
        return 0;
    }
    int needsHp = 0;
    if (avformat_find_stream_info(fmt, nullptr) >= 0) {
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const AVCodecParameters* par = fmt->streams[i]->codecpar;
            if (par->codec_type != AVMEDIA_TYPE_VIDEO) continue;
            if (par->codec_id == AV_CODEC_ID_H264) {
                if (par->profile >= FF_PROFILE_H264_HIGH) {
                    needsHp = 1;
                } else if (par->extradata && par->extradata_size >= 2 &&
                           par->extradata[0] == 1 && par->extradata[1] >= 100) {
                    needsHp = 1;
                }
            }
            break;
        }
    }
    avformat_close_input(&fmt);
    return needsHp;
}

char* hp_play(struct movie_file_struct* movie,
              int usePos,
              int pspType,
              int tvAspectRatio,
              int left,
              int top,
              int right,
              int bottom,
              int videoMode) {
    (void)usePos;
    (void)tvAspectRatio;
    (void)left;
    (void)top;
    (void)right;
    (void)bottom;
    (void)videoMode;

    if (!movie || !movie->movie_file[0]) {
        std::snprintf(g_hp_error, sizeof(g_hp_error), "hp_play: empty movie path");
        return g_hp_error;
    }
    if (!g_hp_bridge_loaded) {
        std::snprintf(g_hp_error, sizeof(g_hp_error), "hp_play: me_bridge_custom_core.prx not loaded");
        return g_hp_error;
    }

    char logRoot[256];
    if (!getcwd(logRoot, sizeof(logRoot))) {
        std::snprintf(logRoot, sizeof(logRoot), "ms0:/PSP/GAME/PPA_HP");
    }

    // Boost CPU/bus clock to 333/166 MHz for High Profile H.264 decoding.
    scePowerSetClockFrequency(333, 333, 166);

    // Wait briefly for the launch button to be released so cancel_button does not trigger immediately.
    for (int i = 0; i < 20; ++i) {
        SceCtrlData pad{};
        sceCtrlPeekBufferPositive(&pad, 1);
        if ((pad.Buttons & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS)) == 0) break;
        sceKernelDelayThread(15000);
    }

    HpPresenter presenter;
    PspVideoPresenter callbacks{};
    callbacks.opaque = &presenter;
    callbacks.present = presentBridge;

    char fileUrl[1024];
    formatFfmpegFileUrl(movie->movie_file, fileUrl, sizeof(fileUrl));

    PspVideoOptions opts{};
    opts.log_root = logRoot;
    opts.path = fileUrl;
    opts.buffer_frames = (pspType >= 1) ? 8 : 4;
    opts.backend = PSP_VIDEO_BACKEND_NATIVE_ME;
    opts.cancel_button = PSP_VIDEO_CANCEL_CIRCLE;
    opts.presenter = &callbacks;

    g_hp_me_taken_over = 1;
    PspVideoResult res{};
    const int rc = psp_video_play(&opts, &res);

    // Custom Core replaced Sony's ME firmware; force legacy decoders to re-boot Sony ME next time.
    me_boot_invalidate();

    // Restore PPA's graphics context before returning to the file browser.
    initGraphics(pspType, videoMode);

    if (res.cleanup_error < 0) {
        std::snprintf(g_hp_error, sizeof(g_hp_error),
                      "hp_play: ME cleanup failed (%d), reboot PSP", res.cleanup_error);
        return g_hp_error;
    }
    if (rc < 0 && !res.cancelled) {
        std::snprintf(g_hp_error, sizeof(g_hp_error),
                      "hp_play: decode failed (%d) at stage %s",
                      res.error ? res.error : rc,
                      psp_video_stage_name(res.error_stage));
        return g_hp_error;
    }
    return nullptr;
}

} // extern "C"
