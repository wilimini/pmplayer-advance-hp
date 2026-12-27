/*
 * PMPlayer Advance HP - Unified Native Media Engine H.264 Player Backend
 *
 * Bridges PMPlayer Advance's full native playback experience (all pad.png
 * keybindings, external subtitles, multi-audio-track switching, volume boost,
 * L/R channel selection, aspect ratios, zoom, luminosity boost, 180-deg flip,
 * TV-Out interlace/progressive, native PPA OSD bar, loop, moviestat resume,
 * and pause PNG screenshot) onto our custom Media Engine decoder backend:
 *   - Baseline/Main H.264 -> open-psp-avc (full ME AVC hardware ASIC)
 *   - High Profile H.264  -> WiliMini MEFP (ME HW-MC + SC entropy)
 */
#include "hp_play.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspkernel.h>
#include <psppower.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "gu_font.h"

extern "C" {
#include "psp_video.h"
#include "decoder/me/me_diagnostics.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include "common/framebuffer.h"
#include "common/graphics.h"
#include "common/m33sdk.h"
#include "common/texture_subdivision.h"
#include "aspect_ratio.h"
#include "cpu_clock.h"
#include "gu_draw.h"
#include "me_boot_start.h"
#include "movie_interface.h"
#include "movie_stat.h"
#include "subtitle_parse.h"
}

#include "ge_yuv_renderer.hpp"

namespace {

int g_hp_bridge_loaded = 0;
int g_hp_me_taken_over = 0;
char g_hp_error[256];

constexpr unsigned int kFontColors[NUMBER_OF_FONTCOLORS] = {
    0xffffffu, 0xff0000u, 0x00ff00u, 0x0000ffu, 0xffff00u, 0x00ffffu
};
constexpr unsigned int kBorderColors[NUMBER_OF_BORDERCOLORS] = {
    0x000000u, 0x7f0000u, 0x007f00u, 0x00007fu, 0x7f7f00u, 0x007f7fu
};

inline void* vramAddr(unsigned offset) {
    return reinterpret_cast<void*>(0x44000000u + offset);
}

inline const char* baseName(const char* path) {
    if (!path) return "";
    const char* slash = std::strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

struct UiSnapshot {
    int mediaReady;
    int aspectRatio;
    int zoom;
    int luminosityBoost;
    int showInterface;
    uint64_t osdAutoHideUs;
    unsigned subtitle;
    unsigned subtitleCount;
    int subtitleFontColor;
    int subtitleBorderColor;
    int fontColorDirty;
    int audioStream;
    int audioTrackCount;
    int volumeBoost;
    int audioChannel;
    int loop;
    int outputInversion;
    unsigned fpsNum;
    unsigned fpsDen;
    unsigned totalFrames;
    int64_t durationMs;
    uint64_t infoUntilUs;
    char infoText[256];
};

class HpSession {
public:
    HpSession(struct movie_file_struct* movie,
              int pspType,
              int tvAspectRatio,
              int left, int top, int right, int bottom,
              int videoMode,
              const struct movie_stat_struct& initialStat,
              bool loadedStat)
        : movie_(movie),
          pspType_(pspType),
          tvAspectRatio_(tvAspectRatio),
          videoMode_(videoMode),
          loadedStat_(loadedStat) {
        uiLock_ = sceKernelCreateSema("hp_ui_lock", 0, 1, 1, nullptr);

        tvOut_ = (m33IsTVOutSupported(pspType_) && videoMode_ != 0 && getSlimFrameBufferBase() != nullptr);
        if (tvOut_) {
            viewW_ = 720;
            viewH_ = 480;
            outLeft_ = std::clamp(left, 0, 160);
            outTop_ = std::clamp(top, 0, 120);
            outW_ = std::max(64, 720 - outLeft_ - std::clamp(right, 0, 160));
            outH_ = std::max(64, 480 - outTop_ - std::clamp(bottom, 0, 120));
            unsigned char* slimBase = static_cast<unsigned char*>(getSlimFrameBufferBase());
            tvFb_[0] = slimBase;
            tvFb_[1] = slimBase + kTvSlotBytes;
            tvCleanFb_ = slimBase + 2u * kTvSlotBytes;
            if (slimBase) {
                std::memset(tvFb_[0], 0, 3u * kTvSlotBytes);
                sceKernelDcacheWritebackRange(tvFb_[0], 3u * kTvSlotBytes);
            }
        } else {
            viewW_ = 480;
            viewH_ = 272;
            outLeft_ = 0;
            outTop_ = 0;
            outW_ = 480;
            outH_ = 272;
        }
        gu_font_output_set(outLeft_, outTop_, outW_, outH_);

        ui_.mediaReady = 0;
        ui_.aspectRatio = std::clamp(initialStat.aspect_ratio, 0, number_of_aspect_ratios - 1);
        ui_.zoom = (initialStat.zoom >= 100 && initialStat.zoom <= 200) ? initialStat.zoom : 100;
        ui_.luminosityBoost = std::clamp(initialStat.luminosity_boost, 0, number_of_luminosity_boosts - 1);
        ui_.showInterface = 0;
        ui_.osdAutoHideUs = 0;
        ui_.subtitle = static_cast<unsigned>(std::max(0, initialStat.subtitle));
        ui_.subtitleCount = 0;
        ui_.subtitleFontColor = std::clamp(initialStat.subtitle_fontcolor, 0, NUMBER_OF_FONTCOLORS - 1);
        ui_.subtitleBorderColor = std::clamp(initialStat.subtitle_bordercolor, 0, NUMBER_OF_BORDERCOLORS - 1);
        ui_.fontColorDirty = loadedStat ? 1 : 0;
        ui_.audioStream = std::max(0, initialStat.audio_stream);
        ui_.audioTrackCount = 1;
        ui_.volumeBoost = loadedStat ? std::clamp(initialStat.volume_boost, 0, 6) : 3;
        ui_.audioChannel = 0;
        ui_.loop = 0;
        ui_.outputInversion = 0;
        ui_.fpsNum = 30;
        ui_.fpsDen = 1;
        ui_.totalFrames = 1;
        ui_.durationMs = 0;
        ui_.infoUntilUs = 0;
        ui_.infoText[0] = '\0';

        // Initialize GU for playback. Keep DVE TV-out display mode intact if active.
        if (tvOut_) {
            std::memset(vramAddr(0), 0, kTvVramBytes);
            sceGuStart(GU_DIRECT, commands_);
            sceGuDrawBuffer(GU_PSM_8888, nullptr, 768);
            sceGuDispBuffer(720, 480, nullptr, 768);
            sceGuOffset(2048 - 360, 2048 - 240);
            sceGuViewport(2048, 2048, 720, 480);
            sceGuScissor(0, 0, 720, 480);
            sceGuEnable(GU_SCISSOR_TEST);
            sceGuFinish();
            sceGuSync(0, 0);
            if (tvFb_[0]) {
                sceDisplayWaitVblankStart();
                sceDisplaySetFrameBuf(tvFb_[0], 768,
                                      PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
            }
        } else {
            std::memset(vramAddr(0), 0, 3u * kLcdFrameBytes);
            sceDisplaySetMode(0, 480, 272);
            sceGuStart(GU_DIRECT, commands_);
            sceGuDrawBuffer(GU_PSM_8888, nullptr, 512);
            sceGuDispBuffer(480, 272, reinterpret_cast<void*>(kLcdFrameBytes), 512);
            sceGuOffset(2048 - 240, 2048 - 136);
            sceGuViewport(2048, 2048, 480, 272);
            sceGuScissor(0, 0, 480, 272);
            sceGuEnable(GU_SCISSOR_TEST);
            sceGuFinish();
            sceGuSync(0, 0);
            sceDisplayWaitVblankStart();
            sceGuDisplay(GU_TRUE);
            sceDisplaySetFrameBuf(vramAddr(kLcdFrameBytes), 512,
                                  PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
        }
    }

    ~HpSession() {
        for (unsigned i = 0; i < loadedSubtitles_; ++i) {
            subtitle_parse_close(&subtitle_parser[i]);
        }
        if (uiLock_ >= 0) {
            sceKernelDeleteSema(uiLock_);
            uiLock_ = -1;
        }
    }

    void onMediaInfo(const PspVideoMediaInfo* info) {
        if (!info) return;
        const unsigned fpsNum = info->fps_num ? info->fps_num : 30u;
        const unsigned fpsDen = info->fps_den ? info->fps_den : 1u;
        const int vw = info->video_width > 0 ? info->video_width : 480;
        const int vh = info->video_height > 0 ? info->video_height : 272;
        const int dw = info->display_width > 0 ? info->display_width : vw;
        const int dh = info->display_height > 0 ? info->display_height : vh;

        aspect_ratio_struct_init(
            static_cast<unsigned>(vw), static_cast<unsigned>(vh),
            static_cast<unsigned>(dw), static_cast<unsigned>(dh),
            pspType_, tvAspectRatio_, outW_, outH_, videoMode_);

        unsigned subCount = 0;
        if (movie_ && movie_->movie_subtitle_num > 0) {
            subtitle_parse_search(movie_, fpsNum, fpsDen, &subCount);
        }
        loadedSubtitles_ = subCount;

        lockUi();
        ui_.fpsNum = fpsNum;
        ui_.fpsDen = fpsDen;
        ui_.totalFrames = info->total_frames > 0 ? info->total_frames : 1u;
        ui_.durationMs = info->duration_ms;
        ui_.audioTrackCount = info->audio_track_count > 0 ? info->audio_track_count : 1;
        if (ui_.audioStream >= ui_.audioTrackCount) ui_.audioStream = 0;
        ui_.subtitleCount = subCount;
        if (subCount == 0) {
            ui_.subtitle = 0;
        } else if (!loadedStat_) {
            ui_.subtitle = 1;
        } else if (ui_.subtitle > subCount) {
            ui_.subtitle = subCount;
        }
        ui_.mediaReady = 1;
        unlockUi();

        // For full hardware open-psp-avc, run at user's clock (minimum 222/111 MHz
        // so GE YUV + software AAC + ME bus stay completely smooth while saving power).
        if (info->using_open_avc) {
            if (current_speed.cpu >= 266) {
                cpu_clock_set_minimum();
            } else {
                scePowerSetClockFrequency(222, 222, 111);
            }
        } else {
            scePowerSetClockFrequency(333, 333, 166);
        }

        std::printf("[hp_play] media %dx%d (disp %dx%d) fps=%u/%u dur=%lldms audio=%d subs=%u decoder=%s cpu=%d/%d\n",
                    vw, vh, dw, dh, fpsNum, fpsDen,
                    static_cast<long long>(info->duration_ms),
                    info->audio_track_count, subCount,
                    info->using_open_avc ? "open-psp-avc" : "mefp-hp",
                    scePowerGetCpuClockFrequencyInt(),
                    scePowerGetBusClockFrequencyInt());
    }

    void pollInput(const PspVideoStatus* status, int canSeek, PspVideoHostAction* action) {
        if (!status || !action) return;
        SceCtrlData pad{};
        sceCtrlReadBufferPositive(&pad, 1);
        const uint32_t buttons = pad.Buttons;
        const uint64_t now = sceKernelGetSystemTimeWide();

        // Wait until all buttons held when launching the movie are released.
        if (!armed_) {
            prevButtons_ = buttons;
            if ((buttons & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS | PSP_CTRL_TRIANGLE |
                            PSP_CTRL_SQUARE | PSP_CTRL_START | PSP_CTRL_SELECT)) == 0) {
                armed_ = true;
            }
            lockUi();
            action->volume_boost = ui_.volumeBoost;
            action->audio_channel = ui_.audioChannel;
            action->loop_enabled = ui_.loop;
            unlockUi();
            return;
        }

        const uint32_t pressed = buttons & ~prevButtons_;
        const uint32_t released = ~buttons & prevButtons_;
        prevButtons_ = buttons;

        // TRIANGLE release exits playback (exact PPA convention).
        if (released & PSP_CTRL_TRIANGLE) {
            action->request_exit = 1;
            return;
        }

        if (status->paused) {
            if (pressed & PSP_CTRL_SQUARE) {
                action->request_pause_toggle = 1;
            } else if (pressed & PSP_CTRL_CIRCLE) {
                __atomic_store_n(&screenshotRequested_, 1, __ATOMIC_RELEASE);
            }
            lockUi();
            action->volume_boost = ui_.volumeBoost;
            action->audio_channel = ui_.audioChannel;
            action->loop_enabled = ui_.loop;
            unlockUi();
            return;
        }

        const bool holdCross = (buttons & PSP_CTRL_CROSS) != 0;
        const bool seekDirHeld = ((buttons & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) != 0);
        if (!seekDirHeld) {
            lastSeekAtUs_ = 0;
            seekAnchorValid_ = false;
        }

        auto doSeekDelta = [&](int64_t deltaMs, const char* label) {
            if (!canSeek || !status->seekable) return;
            if (!seekAnchorValid_) {
                seekAnchorMs_ = status->position_ms;
                seekAnchorValid_ = true;
            }
            int64_t target = seekAnchorMs_ + deltaMs;
            if (target < 0) target = 0;
            if (status->duration_ms > 0 && target >= status->duration_ms) {
                target = status->duration_ms > 1000 ? status->duration_ms - 1000 : 0;
            }
            seekAnchorMs_ = target;
            action->request_seek = 1;
            action->seek_target_ms = target;
            lastSeekAtUs_ = now;
            lockUi();
            ui_.osdAutoHideUs = now + 2500000ULL;
            setToastLocked(now, "%s", label);
            unlockUi();
        };

        if (holdCross) {
            if ((pressed & PSP_CTRL_RIGHT) ||
                ((buttons & PSP_CTRL_RIGHT) && lastSeekAtUs_ && now - lastSeekAtUs_ >= 450000ULL)) {
                doSeekDelta(30000, "[i]Seek +30s[/i]");
            } else if ((pressed & PSP_CTRL_LEFT) ||
                       ((buttons & PSP_CTRL_LEFT) && lastSeekAtUs_ && now - lastSeekAtUs_ >= 450000ULL)) {
                doSeekDelta(-30000, "[i]Seek -30s[/i]");
            } else if ((pressed & PSP_CTRL_UP) ||
                       ((buttons & PSP_CTRL_UP) && now - lastRepeatAtUs_ >= 140000ULL)) {
                lastRepeatAtUs_ = now;
                lockUi();
                if (ui_.zoom < 200) ui_.zoom += 5;
                setToastLocked(now, "[i]Zoom %d%%[/i]", ui_.zoom);
                unlockUi();
            } else if ((pressed & PSP_CTRL_DOWN) ||
                       ((buttons & PSP_CTRL_DOWN) && now - lastRepeatAtUs_ >= 140000ULL)) {
                lastRepeatAtUs_ = now;
                lockUi();
                if (ui_.zoom > 100) ui_.zoom -= 5;
                setToastLocked(now, "[i]Zoom %d%%[/i]", ui_.zoom);
                unlockUi();
            } else if (pressed & PSP_CTRL_RTRIGGER) {
                lockUi();
                ui_.loop = ui_.loop ? 0 : 1;
                setToastLocked(now, ui_.loop ? "[i]Loop: ON[/i]" : "[i]Loop: OFF[/i]");
                unlockUi();
            } else if (pressed & PSP_CTRL_LTRIGGER) {
                lockUi();
                if (ui_.subtitleCount > 0) {
                    ui_.subtitle = (ui_.subtitle + 1u) % (ui_.subtitleCount + 1u);
                    if (ui_.subtitle > 0) {
                        setToastLocked(now, "[i]%s[/i]",
                                       baseName(subtitle_parser[ui_.subtitle - 1u].filename));
                    } else {
                        setToastLocked(now, "[i]no subtitle[/i]");
                    }
                } else {
                    setToastLocked(now, "[i]no subtitle[/i]");
                }
                unlockUi();
            } else if (pressed & PSP_CTRL_SQUARE) {
                lockUi();
                ui_.subtitleFontColor = (ui_.subtitleFontColor + 1) % NUMBER_OF_FONTCOLORS;
                ui_.fontColorDirty = 1;
                setToastLocked(now, "[i]Sub Color %d/%d[/i]",
                               ui_.subtitleFontColor + 1, NUMBER_OF_FONTCOLORS);
                unlockUi();
            } else if (pressed & PSP_CTRL_CIRCLE) {
                lockUi();
                ui_.subtitleBorderColor = (ui_.subtitleBorderColor + 1) % NUMBER_OF_BORDERCOLORS;
                ui_.fontColorDirty = 1;
                setToastLocked(now, "[i]Border Color %d/%d[/i]",
                               ui_.subtitleBorderColor + 1, NUMBER_OF_BORDERCOLORS);
                unlockUi();
            } else if (pressed & PSP_CTRL_SELECT) {
                lockUi();
                if (ui_.audioChannel > -1) ui_.audioChannel--;
                else ui_.audioChannel = 1;
                const char* chName = (ui_.audioChannel < 0) ? "Left"
                                   : (ui_.audioChannel > 0) ? "Right" : "Stereo";
                setToastLocked(now, "[i]Audio: %s[/i]", chName);
                unlockUi();
            } else if (pressed & PSP_CTRL_START) {
                if (!tvOut_) {
                    lockUi();
                    ui_.outputInversion = ui_.outputInversion ? 0 : 1;
                    setToastLocked(now, ui_.outputInversion ? "[i]Flip 180: ON[/i]" : "[i]Flip 180: OFF[/i]");
                    unlockUi();
                }
            }
        } else {
            if (pressed & PSP_CTRL_SQUARE) {
                action->request_pause_toggle = 1;
            } else if (pressed & PSP_CTRL_CIRCLE) {
                lockUi();
                ui_.showInterface = ui_.showInterface ? 0 : 1;
                ui_.osdAutoHideUs = 0;
                unlockUi();
            } else if ((pressed & PSP_CTRL_RIGHT) ||
                       ((buttons & PSP_CTRL_RIGHT) && lastSeekAtUs_ && now - lastSeekAtUs_ >= 450000ULL)) {
                doSeekDelta(10000, "[i]Seek +10s[/i]");
            } else if ((pressed & PSP_CTRL_LEFT) ||
                       ((buttons & PSP_CTRL_LEFT) && lastSeekAtUs_ && now - lastSeekAtUs_ >= 450000ULL)) {
                doSeekDelta(-10000, "[i]Seek -10s[/i]");
            } else if (pressed & PSP_CTRL_SELECT) {
                lockUi();
                if (ui_.audioTrackCount > 1 && canSeek) {
                    ui_.audioStream = (ui_.audioStream + 1) % ui_.audioTrackCount;
                    action->request_audio_track = ui_.audioStream;
                    ui_.osdAutoHideUs = now + 2500000ULL;
                    setToastLocked(now, "[i]Audio Track %d/%d[/i]",
                                   ui_.audioStream + 1, ui_.audioTrackCount);
                } else {
                    setToastLocked(now, "[i]Audio Track 1/1[/i]");
                }
                unlockUi();
            } else if ((pressed & PSP_CTRL_UP) ||
                       ((buttons & PSP_CTRL_UP) && now - lastRepeatAtUs_ >= 180000ULL)) {
                lastRepeatAtUs_ = now;
                lockUi();
                if (ui_.volumeBoost < 6) ui_.volumeBoost++;
                ui_.osdAutoHideUs = now + 2000000ULL;
                setToastLocked(now, "[i]Volume Boost %d/6[/i]", ui_.volumeBoost);
                unlockUi();
            } else if ((pressed & PSP_CTRL_DOWN) ||
                       ((buttons & PSP_CTRL_DOWN) && now - lastRepeatAtUs_ >= 180000ULL)) {
                lastRepeatAtUs_ = now;
                lockUi();
                if (ui_.volumeBoost > 0) ui_.volumeBoost--;
                ui_.osdAutoHideUs = now + 2000000ULL;
                setToastLocked(now, "[i]Volume Boost %d/6[/i]", ui_.volumeBoost);
                unlockUi();
            } else if ((pressed & PSP_CTRL_RTRIGGER) ||
                       ((buttons & PSP_CTRL_RTRIGGER) && now - lastRepeatAtUs_ >= 150000ULL)) {
                lastRepeatAtUs_ = now;
                lockUi();
                if (ui_.luminosityBoost < number_of_luminosity_boosts - 1) ui_.luminosityBoost++;
                ui_.osdAutoHideUs = now + 2000000ULL;
                setToastLocked(now, "[i]Brightness +%d[/i]", ui_.luminosityBoost);
                unlockUi();
            } else if ((pressed & PSP_CTRL_LTRIGGER) ||
                       ((buttons & PSP_CTRL_LTRIGGER) && now - lastRepeatAtUs_ >= 150000ULL)) {
                lastRepeatAtUs_ = now;
                lockUi();
                if (ui_.luminosityBoost > 0) ui_.luminosityBoost--;
                ui_.osdAutoHideUs = now + 2000000ULL;
                setToastLocked(now, "[i]Brightness +%d[/i]", ui_.luminosityBoost);
                unlockUi();
            } else if (pressed & PSP_CTRL_START) {
                lockUi();
                ui_.aspectRatio = (ui_.aspectRatio + 1) % number_of_aspect_ratios;
                setToastLocked(now, "[i]Aspect: %s[/i]", aspect_ratios[ui_.aspectRatio].description);
                unlockUi();
            }
        }

        lockUi();
        action->volume_boost = ui_.volumeBoost;
        action->audio_channel = ui_.audioChannel;
        action->loop_enabled = ui_.loop;
        unlockUi();
    }

    int present(const void* pixels, PspVideoPixelFormat format, const PspVideoStatus* status) {
        if (!status) return 0;

        UiSnapshot snap{};
        lockUi();
        snap = ui_;
        if (ui_.fontColorDirty) ui_.fontColorDirty = 0;
        unlockUi();

        if (snap.fontColorDirty) {
            gu_font_color_set(kFontColors[snap.subtitleFontColor]);
            gu_font_border_color_set(kBorderColors[snap.subtitleBorderColor]);
        }

        const PspVideoYuvFrame* yuv =
            (pixels && format == PSP_VIDEO_PIXEL_FORMAT_YUV420P)
                ? static_cast<const PspVideoYuvFrame*>(pixels)
                : nullptr;
        const bool validYuv = yuv && yuv->planes[0] && yuv->planes[1] && yuv->planes[2] &&
                              yuv->width > 1 && yuv->height > 1;

        const uint64_t now = sceKernelGetSystemTimeWide();
        const bool showToast = (snap.infoText[0] != '\0' && now < snap.infoUntilUs);
        const bool showOsd = (snap.showInterface != 0) ||
                             (now < snap.osdAutoHideUs) ||
                             (status->seeking != 0) ||
                             (status->buffering != 0) ||
                             (status->paused != 0);

        const int64_t shownMs = std::max<int64_t>(0, status->seeking ? status->preview_ms : status->position_ms);
        const unsigned frameNumber = snap.mediaReady
            ? static_cast<unsigned>((static_cast<uint64_t>(shownMs) * snap.fpsNum) /
                                    (1000ULL * snap.fpsDen))
            : 0u;

        // Look up current subtitle frame (if subtitles are active).
        struct subtitle_frame_struct* subFrame = nullptr;
        if (snap.mediaReady && snap.subtitle > 0 && snap.subtitle <= snap.subtitleCount) {
            subtitle_parse_get_frame(&subtitle_parser[snap.subtitle - 1u], &subFrame, frameNumber);
            if (subFrame && subFrame->p_string[0] == '\0') subFrame = nullptr;
        }

        const bool hasOverlay = (snap.luminosityBoost > 0) || showOsd || showToast || (subFrame != nullptr);
        const bool invert = (!tvOut_ && snap.outputInversion != 0);

        // Compute PPA destination rectangle from aspect_ratios[] + zoom.
        int dstX = outLeft_;
        int dstY = outTop_;
        int dstW = outW_;
        int dstH = outH_;
        if (snap.mediaReady && aspect_ratios[snap.aspectRatio].psp_width > 0 &&
            aspect_ratios[snap.aspectRatio].psp_height > 0) {
            dstW = (snap.zoom * static_cast<int>(aspect_ratios[snap.aspectRatio].psp_width)) / 100;
            dstH = (snap.zoom * static_cast<int>(aspect_ratios[snap.aspectRatio].psp_height)) / 100;
            dstX = outLeft_ + (outW_ - dstW) / 2;
            dstY = outTop_ + (outH_ - dstH) / 2;
        } else if (validYuv) {
            const auto r = pspapp::computeYuvViewportRect(
                yuv->width, yuv->height, outW_, outH_, outH_, outW_, outH_);
            dstX = outLeft_ + r.x;
            dstY = outTop_ + r.y;
            dstW = r.w;
            dstH = r.h;
        }

        // Only wait for VBlank if the previous NEXTFRAME flip has not latched yet.
        if (hasFlipped_ && sceDisplayGetVcount() == lastFlipVcount_) {
            sceDisplayWaitVblankStart();
        }

        const int drawStride = tvOut_ ? 768 : 512;
        const unsigned drawOffset = tvOut_ ? 0u : (page_ * kLcdFrameBytes);

        auto beginGuList = [&](unsigned offset) {
            sceGuStart(GU_DIRECT, commands_);
            sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(offset), drawStride);
            sceGuOffset(2048 - (viewW_ / 2), 2048 - (viewH_ / 2));
            sceGuViewport(2048, 2048, viewW_, viewH_);
            sceGuScissor(0, 0, viewW_, viewH_);
            sceGuEnable(GU_SCISSOR_TEST);
            sceGuDisable(GU_DEPTH_TEST);
            sceGuDisable(GU_CULL_FACE);
            sceGuDisable(GU_ALPHA_TEST);
        };

        if (!tvOut_) {
            beginGuList(drawOffset);
            if (validYuv && !hasOverlay) {
                // Zero-copy fast path: convert YUV directly into display page.
                yuv_.drawRect(*yuv, dstX, dstY, dstW, dstH, viewW_, viewH_, invert);
                cleanPage_ = static_cast<int>(page_);
            } else {
                if (validYuv) {
                    sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(2u * kLcdFrameBytes), 512);
                    yuv_.drawRect(*yuv, dstX, dstY, dstW, dstH, viewW_, viewH_, invert);
                    sceGuTexSync();
                    cleanPage_ = 2;
                }
                sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(drawOffset), 512);
                if (cleanPage_ < 0) {
                    fillRect(0, 0, viewW_, viewH_, 0xff000000u);
                } else if (!validYuv && hasOverlay && cleanPage_ == static_cast<int>(page_)) {
                    sceGuCopyImage(GU_PSM_8888, 0, 0, 480, 272, 512, vramAddr(cleanPage_ * kLcdFrameBytes),
                                   0, 0, 512, vramAddr(2u * kLcdFrameBytes));
                    sceGuTexSync();
                    cleanPage_ = 2;
                } else if (cleanPage_ != static_cast<int>(page_)) {
                    sceGuCopyImage(GU_PSM_8888, 0, 0, 480, 272, 512, vramAddr(cleanPage_ * kLcdFrameBytes),
                                   0, 0, 512, vramAddr(drawOffset));
                    sceGuTexSync();
                }
            }
        } else {
            beginGuList(0u);
            if (validYuv) {
                yuv_.drawRect(*yuv, dstX, dstY, dstW, dstH, viewW_, viewH_, false);
                if (tvCleanFb_) {
                    sceGuCopyImage(GU_PSM_8888, 0, 0, 720, 480, 768, vramAddr(0),
                                   0, 0, 768, tvCleanFb_);
                    sceGuTexSync();
                    tvHasClean_ = true;
                }
            } else if (tvHasClean_ && tvCleanFb_) {
                sceGuCopyImage(GU_PSM_8888, 0, 0, 720, 480, 768, tvCleanFb_,
                               0, 0, 768, vramAddr(0));
                sceGuTexSync();
            } else {
                fillRect(0, 0, viewW_, viewH_, 0xff000000u);
            }
        }

        // 1. Additive luminosity boost (+4 per step, matching PPA luminosity_textures).
        if (snap.luminosityBoost > 0) {
            const uint32_t v = static_cast<uint32_t>(snap.luminosityBoost * 4);
            const uint32_t addCol = (v << 16) | (v << 8) | v;
            const int cx0 = std::max(0, dstX);
            const int cy0 = std::max(0, dstY);
            const int cx1 = std::min(viewW_, dstX + dstW);
            const int cy1 = std::min(viewH_, dstY + dstH);
            if (cx1 > cx0 && cy1 > cy0) {
                sceGuEnable(GU_BLEND);
                sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0xffffffffu, 0xffffffffu);
                fillRect(cx0, cy0, cx1 - cx0, cy1 - cy0, addCol);
                sceGuDisable(GU_BLEND);
            }
        }

        // 2. External subtitle rendering (PPA gu_font_print).
        bool drewSubtitle = false;
        if (subFrame) {
            int flags = 0;
            int pwidth = 0;
            if (gufont_haveflags & GU_FONT_HAS_UNICODE_CHARMAP) {
                flags = FLAG_UTF8;
                pwidth = gu_font_utf8_width_get(subFrame->p_string, 0);
            } else {
                pwidth = gu_font_width_get(subFrame->p_string, 0);
            }
            const unsigned int subDist = gu_font_distance_get();
            const int subY = (gu_font_align_get() > 0)
                ? (272 - static_cast<int>(subFrame->p_num_lines) * gu_font_height() - static_cast<int>(subDist))
                : static_cast<int>(subDist);
            gu_font_print((480 - pwidth) / 2, std::max(0, subY),
                          flags | FLAG_ALIGN_CENTER, subFrame->p_string, invert ? 1 : 0);
            drewSubtitle = true;
        }

        // 3. Brief status toast (PPA info_string). If a subtitle was already drawn
        // in this GU list, finish/sync first so sub_8888 is never overwritten mid-draw.
        if (showToast) {
            if (drewSubtitle) {
                sceGuFinish();
                sceGuSync(0, 0);
                beginGuList(drawOffset);
            }
            const int tw = gu_font_width_get(snap.infoText, 0);
            const int tx = std::max(4, 476 - tw);
            gu_font_print(tx, showOsd ? 36 : 4, 0, snap.infoText, invert ? 1 : 0);
        }

        // 4. Native PPA top OSD bar (draw_interface + background_8888) and pause indicator.
        if (showOsd) {
            const unsigned totalF = std::max(1u, snap.totalFrames);
            const unsigned curF = std::min(frameNumber, totalF);
            draw_interface(
                snap.fpsDen,
                snap.fpsNum,
                totalF,
                curF,
                static_cast<unsigned>(snap.aspectRatio),
                static_cast<unsigned>(snap.zoom),
                static_cast<unsigned>(snap.luminosityBoost),
                static_cast<unsigned>(snap.audioStream),
                static_cast<unsigned>(snap.volumeBoost),
                static_cast<unsigned>(snap.loop));
            sceKernelDcacheWritebackRange(background_8888, sizeof(background_8888));
            sceGuTexFlush();

            sceGuEnable(GU_TEXTURE_2D);
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
            sceGuTexMode(GU_PSM_8888, 0, 0, 0);
            sceGuTexImage(0, 512, 512, 512, background_8888);
            sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
            sceGuTexFilter(GU_NEAREST, GU_NEAREST);
            sceGuTexWrap(GU_CLAMP, GU_CLAMP);

            struct texture_subdivision_struct sub{};
            const int barH = interface_height * outH_ / 272;
            texture_subdivision_constructor(&sub, 480, interface_height, 16,
                                            outW_, barH, outLeft_, outTop_);
            do {
                texture_subdivision_get(&sub);
                drawTexSprite(sub);
            } while (sub.output_last == 0);

            if (status->paused) {
                const int cx = outLeft_ + outW_ / 2;
                const int cy = outTop_ + outH_ / 2;
                fillRect(cx - 24, cy - 24, 48, 48, 0x88000000u);
                fillRect(cx - 12, cy - 14, 8, 28, 0xffffffffu);
                fillRect(cx + 4,  cy - 14, 8, 28, 0xffffffffu);
            }
            sceGuDisable(GU_BLEND);
        }

        // 5. TV-Out copy to Slim extra RAM double buffer (interlace or progressive).
        if (tvOut_ && tvFb_[page_]) {
            if (videoMode_ == 1 || videoMode_ == 2) {
                unsigned char* s0 = static_cast<unsigned char*>(vramAddr(0));
                unsigned char* d0 = tvFb_[page_];
                unsigned char* d1 = d0 + 804864;
                for (int i = 0; i < 240; ++i) {
                    sceGuCopyImage(GU_PSM_8888, 0, 0, 720, 1, 768, s0, 0, 0, 768, d1);
                    sceGuTexSync();
                    s0 += 3072;
                    d1 += 3072;
                    sceGuCopyImage(GU_PSM_8888, 0, 0, 720, 1, 768, s0, 0, 0, 768, d0);
                    sceGuTexSync();
                    s0 += 3072;
                    d0 += 3072;
                }
            } else {
                sceGuCopyImage(GU_PSM_8888, 0, 0, 720, 480, 768, vramAddr(0),
                               0, 0, 768, tvFb_[page_]);
                sceGuTexSync();
            }
        }

        sceGuFinish();
        sceGuSync(0, 0);

        if (tvOut_ && tvFb_[page_]) {
            sceDisplaySetFrameBuf(tvFb_[page_], 768,
                                  PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
        } else {
            sceDisplaySetFrameBuf(vramAddr(drawOffset), 512,
                                  PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
        }
        lastFlipVcount_ = sceDisplayGetVcount();
        hasFlipped_ = true;
        page_ ^= 1u;

        // Handle paused PNG screenshot cleanly once GE is completely idle.
        if (status->paused && __atomic_exchange_n(&screenshotRequested_, 0, __ATOMIC_ACQ_REL)) {
            if (!tvOut_) {
                sceDisplayWaitVblankStart();
                make_screenshot();
                lockUi();
                setToastLocked(sceKernelGetSystemTimeWide(), "[i]Screenshot saved[/i]");
                unlockUi();
            }
        }

        return 0;
    }

    void exportStat(struct movie_stat_struct* out, int resumePosMs) {
        if (!out) return;
        lockUi();
        out->resume_pos = resumePosMs;
        out->audio_stream = ui_.audioStream;
        out->volume_boost = ui_.volumeBoost;
        out->aspect_ratio = ui_.aspectRatio;
        out->zoom = ui_.zoom;
        out->luminosity_boost = ui_.luminosityBoost;
        out->subtitle = static_cast<int>(ui_.subtitle);
        out->subtitle_format = (gufont_haveflags & GU_FONT_HAS_UNICODE_CHARMAP) ? 1 : 0;
        out->subtitle_fontcolor = ui_.subtitleFontColor;
        out->subtitle_bordercolor = ui_.subtitleBorderColor;
        unlockUi();
    }

private:
    static constexpr unsigned kLcdFrameBytes = 512u * 272u * 4u;
    static constexpr unsigned kTvVramBytes = 768u * 480u * 4u;
    static constexpr unsigned kTvSlotBytes = 1572864u;

    struct movie_file_struct* movie_ = nullptr;
    int pspType_ = 0;
    int tvAspectRatio_ = 0;
    int videoMode_ = 0;
    bool loadedStat_ = false;
    bool tvOut_ = false;
    int viewW_ = 480;
    int viewH_ = 272;
    int outLeft_ = 0;
    int outTop_ = 0;
    int outW_ = 480;
    int outH_ = 272;
    unsigned char* tvFb_[2] = {nullptr, nullptr};
    unsigned char* tvCleanFb_ = nullptr;
    bool tvHasClean_ = false;

    alignas(16) unsigned int commands_[16384]{};
    pspapp::GeYuvRenderer yuv_;
    unsigned page_ = 0;
    int cleanPage_ = -1;
    unsigned int lastFlipVcount_ = 0;
    bool hasFlipped_ = false;

    SceUID uiLock_ = -1;
    UiSnapshot ui_{};
    unsigned loadedSubtitles_ = 0;

    // Input thread state (accessed only on video_cancel thread)
    bool armed_ = false;
    uint32_t prevButtons_ = 0;
    uint64_t lastSeekAtUs_ = 0;
    uint64_t lastRepeatAtUs_ = 0;
    bool seekAnchorValid_ = false;
    int64_t seekAnchorMs_ = 0;
    volatile int screenshotRequested_ = 0;

    void lockUi() {
        if (uiLock_ >= 0) sceKernelWaitSema(uiLock_, 1, nullptr);
    }
    void unlockUi() {
        if (uiLock_ >= 0) sceKernelSignalSema(uiLock_, 1);
    }

    template <typename... Args>
    void setToastLocked(uint64_t now, const char* fmt, Args... args) {
        std::snprintf(ui_.infoText, sizeof(ui_.infoText), fmt, args...);
        ui_.infoUntilUs = now + 2000000ULL;
    }

    void fillRect(int x, int y, int w, int h, uint32_t abgr) {
        if (w <= 0 || h <= 0) return;
        struct V { uint32_t color; int16_t x, y, z; int16_t pad; };
        auto* v = static_cast<V*>(sceGuGetMemory(2 * sizeof(V)));
        v[0] = {abgr, static_cast<int16_t>(x), static_cast<int16_t>(y), 0, 0};
        v[1] = {abgr, static_cast<int16_t>(x + w), static_cast<int16_t>(y + h), 0, 0};
        sceGuDisable(GU_TEXTURE_2D);
        sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, nullptr, v);
    }

    void drawTexSprite(const struct texture_subdivision_struct& t) {
        struct V { int16_t u, v; float x, y, z; };
        auto* v = static_cast<V*>(sceGuGetMemory(2 * sizeof(V)));
        v[0] = {static_cast<int16_t>(t.output_texture_x_start),
                static_cast<int16_t>(t.output_texture_y_start),
                static_cast<float>(static_cast<int>(t.output_vertex_x_start)),
                t.output_vertex_y_start, 0.0f};
        v[1] = {static_cast<int16_t>(t.output_texture_x_end),
                static_cast<int16_t>(t.output_texture_y_end),
                static_cast<float>(static_cast<int>(t.output_vertex_x_end)),
                t.output_vertex_y_end, 0.0f};
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, nullptr, v);
    }
};

int presentBridge(void* opaque, const void* pixels, PspVideoPixelFormat format,
                  const PspVideoStatus* status) {
    return static_cast<HpSession*>(opaque)->present(pixels, format, status);
}

void mediaInfoBridge(void* opaque, const PspVideoMediaInfo* info) {
    static_cast<HpSession*>(opaque)->onMediaInfo(info);
}

void pollInputBridge(void* opaque, const PspVideoStatus* status,
                     int canSeek, PspVideoHostAction* action) {
    static_cast<HpSession*>(opaque)->pollInput(status, canSeek, action);
}

bool checkMeResidentActive() {
    MeDiagnostics diag{};
    if (meLabGetDiagnostics(&diag, sizeof(diag)) != 0) return false;
    const unsigned count = std::min<unsigned>(diag.sequence, ME_DIAGNOSTICS_CAPACITY);
    const MeDiagnosticRecord* best = nullptr;
    for (unsigned i = 0; i < count; ++i) {
        const MeDiagnosticRecord& r = diag.records[i];
        if (r.event == ME_DIAG_RESTORED && (!best || r.sequence > best->sequence)) {
            best = &r;
        }
    }
    if (!best) return false;
    std::printf("[hp_play] ME_DIAG_RESIDENT result=%d resident=%u rpcs=%u busdiv=0x%08x\n",
                static_cast<int>(best->result),
                static_cast<unsigned>(best->a),
                static_cast<unsigned>(best->b),
                static_cast<unsigned>(best->c));
    return (best->result == 0 && best->a != 0);
}

inline const char* stripFileScheme(const char* path) {
    if (!path) return "";
    return (std::strncmp(path, "file:", 5) == 0) ? (path + 5) : path;
}

// 64-bit sceIo-backed PspVideoSource so files > 2 GiB (up to 4 GiB FAT32)
// open and seek cleanly despite PSP newlib's 32-bit off_t / lseek().
class SceIoFileSource {
public:
    SceIoFileSource() = default;
    ~SceIoFileSource() { close(); }

    SceIoFileSource(const SceIoFileSource&) = delete;
    SceIoFileSource& operator=(const SceIoFileSource&) = delete;

    bool open(const char* path) {
        close();
        const char* raw = stripFileScheme(path);
        if (!raw || !raw[0]) return false;
        fd_ = sceIoOpen(raw, PSP_O_RDONLY, 0);
        if (fd_ < 0) return false;
        const SceOff end = sceIoLseek(fd_, 0, PSP_SEEK_END);
        if (end <= 0 || sceIoLseek(fd_, 0, PSP_SEEK_SET) < 0) {
            close();
            return false;
        }
        size_ = static_cast<int64_t>(end);
        curPos_ = 0;
        src_.opaque = this;
        src_.size = size_;
        src_.read_at = &SceIoFileSource::readAt;
        return true;
    }

    void close() {
        if (fd_ >= 0) {
            sceIoClose(fd_);
            fd_ = -1;
        }
        size_ = 0;
        curPos_ = 0;
    }

    bool valid() const { return fd_ >= 0 && size_ > 0; }
    const PspVideoSource* ptr() const { return valid() ? &src_ : nullptr; }

    int readAtOffset(int64_t offset, uint8_t* buffer, int bytes) {
        if (fd_ < 0 || !buffer || bytes <= 0) return -1;
        if (offset < 0 || offset >= size_) return 0;
        if (offset != curPos_) {
            const SceOff pos = sceIoLseek(fd_, static_cast<SceOff>(offset), PSP_SEEK_SET);
            if (pos < 0) return -1;
            curPos_ = static_cast<int64_t>(pos);
        }
        const int n = sceIoRead(fd_, buffer, bytes);
        if (n > 0) curPos_ += n;
        return n;
    }

    int64_t size() const { return size_; }

private:
    static int readAt(void* opaque, int64_t offset, void* buffer, int bytes) {
        return static_cast<SceIoFileSource*>(opaque)->readAtOffset(
            offset, static_cast<uint8_t*>(buffer), bytes);
    }

    SceUID fd_ = -1;
    int64_t size_ = 0;
    int64_t curPos_ = 0;
    PspVideoSource src_{};
};

struct ProbeIoContext {
    SceIoFileSource file;
    int64_t offset = 0;
    AVIOContext* avio = nullptr;

    static int readPacket(void* opaque, uint8_t* buf, int size) {
        auto* ctx = static_cast<ProbeIoContext*>(opaque);
        const int n = ctx->file.readAtOffset(ctx->offset, buf, size);
        if (n > 0) {
            ctx->offset += n;
            return n;
        }
        return (n == 0) ? AVERROR_EOF : AVERROR(EIO);
    }

    static int64_t seekPacket(void* opaque, int64_t offset, int whence) {
        auto* ctx = static_cast<ProbeIoContext*>(opaque);
        if (whence == AVSEEK_SIZE) return ctx->file.size();
        whence &= ~AVSEEK_FORCE;
        const int64_t base = (whence == SEEK_SET) ? 0
                           : (whence == SEEK_CUR) ? ctx->offset
                           : (whence == SEEK_END) ? ctx->file.size()
                           : -1;
        if (base < 0 || offset < -base || offset > ctx->file.size() - base)
            return AVERROR(EINVAL);
        ctx->offset = base + offset;
        return ctx->offset;
    }

    bool openFormat(const char* path, AVFormatContext** fmtOut) {
        *fmtOut = nullptr;
        if (!file.open(path)) return false;
        AVFormatContext* fmt = avformat_alloc_context();
        uint8_t* buf = static_cast<uint8_t*>(av_malloc(32768));
        if (!fmt || !buf) {
            av_free(buf);
            avformat_free_context(fmt);
            return false;
        }
        avio = avio_alloc_context(buf, 32768, 0, this, &ProbeIoContext::readPacket,
                                  nullptr, &ProbeIoContext::seekPacket);
        if (!avio) {
            av_free(buf);
            avformat_free_context(fmt);
            return false;
        }
        fmt->pb = avio;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        AVDictionary* opts = nullptr;
        av_dict_set_int(&opts, "index_filter", 1, 0);
        av_dict_set(&opts, "advanced_editlist", "0", 0);
        const int rc = avformat_open_input(&fmt, nullptr, nullptr, &opts);
        av_dict_free(&opts);
        if (rc < 0) {
            closeFormat(&fmt);
            return false;
        }
        *fmtOut = fmt;
        return true;
    }

    void closeFormat(AVFormatContext** fmtOut) {
        if (fmtOut && *fmtOut) avformat_close_input(fmtOut);
        if (avio) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
        }
        file.close();
    }
};

} // namespace

extern "C" {

void hp_set_bridge_loaded(int loaded) {
    g_hp_bridge_loaded = loaded ? 1 : 0;
    if (g_hp_bridge_loaded) {
        MeDiagnostics diag{};
        if (meLabGetDiagnostics(&diag, sizeof(diag)) == 0 && diag.sequence > 0) {
            const unsigned count = std::min<unsigned>(diag.sequence, ME_DIAGNOSTICS_CAPACITY);
            for (unsigned i = 0; i < count; ++i) {
                const MeDiagnosticRecord& r = diag.records[i];
                if ((r.event == ME_DIAG_READY || r.event == ME_DIAG_RESTORED) && r.a != 0) {
                    g_hp_me_taken_over = 1;
                    break;
                }
            }
        }
    }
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
    ProbeIoContext probe{};
    AVFormatContext* fmt = nullptr;
    bool customIo = probe.openFormat(path, &fmt);
    if (!customIo) {
        char url[1024];
        formatFfmpegFileUrl(path, url, sizeof(url));
        if (avformat_open_input(&fmt, url, nullptr, nullptr) < 0) {
            return 0;
        }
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
    if (customIo) probe.closeFormat(&fmt);
    else avformat_close_input(&fmt);
    return isH264;
}

int hp_file_needs_high_profile(const char* path) {
    if (!path || !path[0]) return 0;
    ProbeIoContext probe{};
    AVFormatContext* fmt = nullptr;
    bool customIo = probe.openFormat(path, &fmt);
    if (!customIo) {
        char url[1024];
        formatFfmpegFileUrl(path, url, sizeof(url));
        if (avformat_open_input(&fmt, url, nullptr, nullptr) < 0) {
            return 0;
        }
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
    if (customIo) probe.closeFormat(&fmt);
    else avformat_close_input(&fmt);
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

    struct movie_stat_struct stat{};
    std::memcpy(stat.hash, movie->movie_hash, 16);
    stat.volume_boost = 3;
    stat.zoom = 100;
    const bool loadedStat = (usePos != 0) && (hp_stat_load(movie->movie_hash, &stat) != 0);

    // Boost CPU/bus clock to 333/166 during container open & ME init.
    scePowerSetClockFrequency(333, 333, 166);

    HpSession session(movie, pspType, tvAspectRatio, left, top, right, bottom,
                      videoMode, stat, loadedStat);
    PspVideoPresenter callbacks{};
    callbacks.opaque = &session;
    callbacks.present = presentBridge;
    callbacks.on_media_info = mediaInfoBridge;
    callbacks.poll_input = pollInputBridge;

    char fileUrl[1024];
    formatFfmpegFileUrl(movie->movie_file, fileUrl, sizeof(fileUrl));

    // Use two independent 64-bit sceIo file handles (video + audio) so >2 GiB
    // FAT32 movies (up to 4 GiB) work cleanly despite 32-bit off_t in newlib.
    SceIoFileSource videoFileSrc;
    SceIoFileSource audioFileSrc;
    const bool useSceIo = videoFileSrc.open(movie->movie_file) && audioFileSrc.open(movie->movie_file);
    if (!useSceIo) {
        videoFileSrc.close();
        audioFileSrc.close();
    }

    PspVideoOptions opts{};
    opts.log_root = logRoot;
    if (useSceIo) {
        opts.source = videoFileSrc.ptr();
        opts.audio_source = audioFileSrc.ptr();
    } else {
        opts.path = fileUrl;
    }
    opts.start_ms = (loadedStat && stat.resume_pos > 0) ? stat.resume_pos : 0;
    opts.buffer_frames = (getSlimFrameBufferBase() != nullptr) ? 8 : 2;
    opts.backend = PSP_VIDEO_BACKEND_NATIVE_ME;
    opts.cancel_button = PSP_VIDEO_CANCEL_CIRCLE;
    opts.presenter = &callbacks;
    opts.initial_audio_track = loadedStat ? std::max(0, stat.audio_stream) : 0;
    opts.initial_volume_boost = loadedStat ? std::clamp(stat.volume_boost, 0, 6) : 3;
    opts.initial_volume_set = 1;
    opts.initial_audio_channel = 0;
    opts.initial_loop = 0;
    opts.keep_host_clock = 1;

    g_hp_me_taken_over = 1;
    PspVideoResult res{};
    const int rc = psp_video_play(&opts, &res);

    // Save resume position & per-movie PPA settings (reset resume_pos to 0 on natural EOF).
    const int savedPosMs = res.eof ? 0 : static_cast<int>(std::max<int64_t>(0, res.position_ms));
    session.exportStat(&stat, savedPosMs);
    hp_stat_save(&stat);

    // Keep our lightweight Custom Core resident on ME so Sony clock-change RPCs
    // (scePowerSetClockFrequency in PPA Settings and between videos) continue
    // working without ever needing an EDRAM firmware dump/restore.
    const bool meResident = (res.cleanup_error >= 0) && checkMeResidentActive();
    g_hp_me_taken_over = 1;
    // Invalidate cooleyesBridge's cached booter type for clean legacy state.
    me_boot_invalidate();

    // Restore PPA's configured menu clock while resident Custom Core handles ME RPCs.
    if (meResident) {
        cpu_clock_set_minimum();
        std::printf("[hp_play] menu clock restored: cpu=%d/%d\n",
                    scePowerGetCpuClockFrequencyInt(),
                    scePowerGetBusClockFrequencyInt());
    }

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
    // Match legacy mp4_play.c: manual exit returns "exit: manual" so play_mode
    // ("group"/"all") stops advancing; natural EOF returns NULL to advance.
    if (res.cancelled) {
        return const_cast<char*>("exit: manual");
    }
    return nullptr;
}

} // extern "C"
