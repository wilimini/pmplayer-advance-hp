/*
 * open_avc_bridge.h - Bridge between pmplayer-advance-hp (SC) and open-psp-avc (ME)
 *
 * Enables full hardware Baseline/Main H.264 decoding on ME Custom Core
 * (zero Sony me_t2img.img dependency), coexisting cleanly with WiliMini's
 * High Profile HW-MC decoder on the same me_bridge_custom_core.prx.
 */
#ifndef PPA_OPEN_AVC_BRIDGE_H
#define PPA_OPEN_AVC_BRIDGE_H

#include <stdint.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include "open_avc.h"
#include "me_bridge.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    OPEN_AVC_CMD_INIT     = 1,
    OPEN_AVC_CMD_DECODE   = 2,
    OPEN_AVC_CMD_FLUSH    = 3,
    OPEN_AVC_CMD_RESET    = 4,
    OPEN_AVC_CMD_SHUTDOWN = 5
};

typedef struct __attribute__((aligned(64))) OpenAvcMeJob {
    uint32_t      cmd;
    OpenAvcCtx   *ctx;        /* ME kseg1 uncached pointer */
    OpenAvcConfig cfg;
    uint32_t      au_phys;    /* 512-byte aligned physical address */
    uint32_t      au_size;
    uint8_t      *dst_y;      /* Physical/SC address of YUV planes */
    uint8_t      *dst_cb;
    uint8_t      *dst_cr;
    uint32_t      stride_y;
    uint32_t      stride_cb;
    uint32_t      stride_cr;
    OpenAvcFrame  frame;
    OpenAvcStats  stats;
    int32_t       ret;
} OpenAvcMeJob;

#define OPEN_AVC_MAX_YUV_RING 10
#define OPEN_AVC_PTS_CAP      16

typedef struct OpenAvcSession {
    int            active;
    int            me_started;
    int            is_avcc;
    int            nal_len_size;
    int            need_sps_pps;
    uint32_t       coded_w;
    uint32_t       coded_h;
    uint32_t       disp_w;
    uint32_t       disp_h;

    /* Single contiguous allocation for DMA/ME structures */
    uint8_t       *raw_mem;
    uint8_t       *au_buf;
    uint32_t       au_cap;
    uint8_t       *ctx_mem;
    uint8_t       *col_buf;
    uint32_t       col_size;
    OpenAvcMeJob  *avc_job;
    MeJob         *me_job;

    /* Cached SPS/PPS in Annex-B format for prepending on IDR/seek */
    uint8_t        sps_pps[512];
    uint32_t       sps_pps_len;

    /* YUV420P AVFrame ring (ME detiles uncached directly into frame->data) */
    AVFrame       *yuv_ring[OPEN_AVC_MAX_YUV_RING];
    uint32_t       yuv_ring_cnt;
    uint32_t       yuv_ring_idx;

    /* Display-order min-PTS reorder bag (matches DPB output order) */
    int64_t        pts_bag[OPEN_AVC_PTS_CAP];
    uint32_t       pts_cnt;

    OpenAvcStats   last_stats;
} OpenAvcSession;

/* ME-side entry point (registered via meLabInit) */
int open_avc_me_worker(int index, void *param);

/* Returns non-zero if open-psp-avc can fully hardware-decode this stream. */
int open_avc_can_decode(const AVCodecParameters *par, int is_slim);

/* Open ME hardware session and allocate DMA/YUV buffers. Returns 0 or < 0. */
int open_avc_session_open(OpenAvcSession *s, const AVCodecParameters *par,
                          int is_slim, unsigned pacer_slots);

/* Decode one AVPacket. Returns 1 if a frame is ready (*out_frame, *out_pts),
 * 0 if buffered (EAGAIN), or < 0 on error. */
int open_avc_session_decode(OpenAvcSession *s, const AVPacket *pkt,
                            AVFrame **out_frame, int64_t *out_pts);

/* Flush one remaining reordered frame at EOF. Returns 1 if frame ready, 0 if done. */
int open_avc_session_flush(OpenAvcSession *s, AVFrame **out_frame, int64_t *out_pts);

/* Reset DPB & PTS queue after a seek or keyframe catchup. */
int open_avc_session_reset(OpenAvcSession *s);

/* Shutdown ME hardware session and free all buffers. */
int open_avc_session_close(OpenAvcSession *s);

#ifdef __cplusplus
}
#endif

#endif /* PPA_OPEN_AVC_BRIDGE_H */
