/*
 * open_avc_worker.c - Pure ME-side worker for open-psp-avc inside hp_decoder.
 *
 * MUST be compiled with OPEN_AVC_CFLAGS (-fno-tree-loop-distribute-patterns -fno-builtin)
 * so ZERO libc/kernel stubs are reachable from the Media Engine.
 */
#include <stdint.h>
#include "open_avc.h"
#include "me_bridge.h"

/* Mirror of OpenAvcMeJob layout from open_avc_bridge.h without pulling FFmpeg headers */
enum {
    OPEN_AVC_CMD_INIT     = 1,
    OPEN_AVC_CMD_DECODE   = 2,
    OPEN_AVC_CMD_FLUSH    = 3,
    OPEN_AVC_CMD_RESET    = 4,
    OPEN_AVC_CMD_SHUTDOWN = 5
};

typedef struct __attribute__((aligned(64))) OpenAvcMeJob {
    uint32_t      cmd;
    OpenAvcCtx   *ctx;
    OpenAvcConfig cfg;
    uint32_t      au_phys;
    uint32_t      au_size;
    uint8_t      *dst_y;
    uint8_t      *dst_cb;
    uint8_t      *dst_cr;
    uint32_t      stride_y;
    uint32_t      stride_cb;
    uint32_t      stride_cr;
    OpenAvcFrame  frame;
    OpenAvcStats  stats;
    int32_t       ret;
} OpenAvcMeJob;

static inline void *me_kseg1(const void *p)
{
    return (void *)(((uintptr_t)p & 0x1fffffffu) | 0xa0000000u);
}

int __attribute__((noinline)) open_avc_me_worker(int index, void *param)
{
    (void)index;
    MeJob *j = (MeJob *)me_kseg1(param);

    /* Operation 0 is Custom Core's meLabInit probe job */
    if (j->operation == 0u) {
        j->value = 0x41564330u; /* "AVC0" */
        j->done = 1u;
        __asm__ volatile("sync" ::: "memory");
        return 0;
    }

    OpenAvcMeJob *aj = (OpenAvcMeJob *)me_kseg1(j->output);
    int r = 0;

    if (aj->cmd == OPEN_AVC_CMD_INIT || aj->cmd == OPEN_AVC_CMD_RESET) {
        r = open_avc_init(aj->ctx, &aj->cfg);
        open_avc_get_stats(aj->ctx, &aj->stats);
    } else if (aj->cmd == OPEN_AVC_CMD_DECODE) {
        r = open_avc_decode_au(aj->ctx, aj->au_phys, aj->au_size, &aj->frame);
        open_avc_get_stats(aj->ctx, &aj->stats);
        if (r > 0 && aj->frame.valid && aj->dst_y && aj->dst_cb && aj->dst_cr) {
            uint8_t *dy  = (uint8_t *)me_kseg1(aj->dst_y);
            uint8_t *dcb = (uint8_t *)me_kseg1(aj->dst_cb);
            uint8_t *dcr = (uint8_t *)me_kseg1(aj->dst_cr);
            open_avc_detile_yuv420p(&aj->frame,
                                    dy,  aj->stride_y,
                                    dcb, aj->stride_cb,
                                    dcr, aj->stride_cr);
        }
    } else if (aj->cmd == OPEN_AVC_CMD_FLUSH) {
        r = open_avc_flush(aj->ctx, &aj->frame);
        open_avc_get_stats(aj->ctx, &aj->stats);
        if (r > 0 && aj->frame.valid && aj->dst_y && aj->dst_cb && aj->dst_cr) {
            uint8_t *dy  = (uint8_t *)me_kseg1(aj->dst_y);
            uint8_t *dcb = (uint8_t *)me_kseg1(aj->dst_cb);
            uint8_t *dcr = (uint8_t *)me_kseg1(aj->dst_cr);
            open_avc_detile_yuv420p(&aj->frame,
                                    dy,  aj->stride_y,
                                    dcb, aj->stride_cb,
                                    dcr, aj->stride_cr);
        }
    } else if (aj->cmd == OPEN_AVC_CMD_SHUTDOWN) {
        open_avc_shutdown(aj->ctx);
        r = 0;
    } else {
        r = -99;
    }

    aj->ret  = r;
    j->value = (uint32_t)r;
    j->done  = 1u;
    __asm__ volatile("sync" ::: "memory");
    return 0;
}
