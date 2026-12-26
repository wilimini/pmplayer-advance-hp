#include "open_avc.h"
#include "avc_asic.h"
#include "avc_internal.h"

/*
 * Top-level open-psp-avc firmware API.
 */

size_t open_avc_ctx_size(void)
{
    return sizeof(OpenAvcCtx);
}

static void avc_me_delay(unsigned n)
{
    for (volatile unsigned i = 0; i < n; ++i) {
        __asm__ volatile("nop");
    }
}

/*
 * Per-AU clock/bus enable and soft-reset pulse (matches me_t2img.img
 * 0x88300764..0x883008e8 and 0x88300948..0x88300994):
 * clears the extra prefetched MB header queued before EOS so the next AU starts clean.
 */
static void avc_hw_frame_begin(void)
{
    *(volatile uint32_t *)0xbc100050u |= 0x80u;
    *(volatile uint32_t *)0xbc100054u |= 0x02u;
    __asm__ volatile("sync" ::: "memory");
}

static void avc_hw_frame_end(void)
{
    AVC_WR(0x0000, 1u);
    *(volatile uint32_t *)0xbc100050u |= 0x80u;
    *(volatile uint32_t *)0xbc100054u |= 0x02u;
    __asm__ volatile("sync" ::: "memory");
    *(volatile uint32_t *)0xbc100050u &= ~0x80u;
    *(volatile uint32_t *)0xbc100054u &= ~0x02u;
    __asm__ volatile("sync" ::: "memory");
    avc_me_delay(100);
    AVC_WR0(0x0000);
}

void open_avc_hw_reset(void)
{
    /*
     * Enable ME memory-controller, VME/EDRAM aperture, and AVC clocks
     * (verified on PSP-3000 hardware).
     */
    volatile uint32_t *r_bc00_30 = (volatile uint32_t *)0xbc000030u;
    volatile uint32_t *r_bc00_34 = (volatile uint32_t *)0xbc000034u;
    volatile uint32_t *r_bc00_38 = (volatile uint32_t *)0xbc000038u;
    volatile uint32_t *r_bc00_40 = (volatile uint32_t *)0xbc000040u;
    volatile uint32_t *r_bc00_44 = (volatile uint32_t *)0xbc000044u;
    volatile uint32_t *r_bcc0_10 = (volatile uint32_t *)0xbcc00010u;
    volatile uint32_t *r_bcc0_20 = (volatile uint32_t *)0xbcc00020u;
    volatile uint32_t *r_bcc0_30 = (volatile uint32_t *)0xbcc00030u;
    volatile uint32_t *r_bcc0_40 = (volatile uint32_t *)0xbcc00040u;
    volatile uint32_t *r_bcc0_70 = (volatile uint32_t *)0xbcc00070u;
    volatile uint32_t *r_bc10_50 = (volatile uint32_t *)0xbc100050u;
    volatile uint32_t *r_bc10_54 = (volatile uint32_t *)0xbc100054u;
    volatile uint32_t *r_bc10_5c = (volatile uint32_t *)0xbc10005cu;

    *r_bc00_30 = 0x0300u;
    *r_bc00_34 = 0x3f00u;
    *r_bc00_38 = 0u;
    *r_bc00_40 = 0u;
    *r_bc00_44 = (*r_bc00_44) & ~0x3fu;
    *r_bcc0_10 = 1u;
    for (volatile int i = 0; i < 10000 && ((*r_bcc0_10) & 1u); ++i) {
        __asm__ volatile("nop");
    }
    *r_bcc0_20 = 0x1388u;
    *r_bcc0_70 = 1u;
    *r_bcc0_30 = 8u;
    *r_bcc0_40 = 2u;
    *r_bc10_5c = ((*r_bc10_5c) & ~3u) | 2u;
    *r_bc10_50 = (*r_bc10_50) | 0x90u;
    *r_bc10_54 = (*r_bc10_54) | 0x02u;
    __asm__ volatile("sync" ::: "memory");
    avc_me_delay(500);

    /* Soft-reset AVC ASIC */
    AVC_WR(0x0000, 1u);
    avc_me_delay(200);
    AVC_WR0(0x0000);
    avc_me_delay(300);
}

void open_avc_shutdown(OpenAvcCtx *ctx)
{
    AVC_WR(0x0000, 1u);
    avc_me_delay(200);
    if (ctx && ctx->regs_saved) {
        *(volatile uint32_t *)0xbc10005cu = ctx->saved_regs[2];
        *(volatile uint32_t *)0xbc100054u = ctx->saved_regs[1];
        *(volatile uint32_t *)0xbc100050u = ctx->saved_regs[0];
        *(volatile uint32_t *)0xbcc00070u = ctx->saved_regs[11];
        *(volatile uint32_t *)0xbcc00040u = ctx->saved_regs[10];
        *(volatile uint32_t *)0xbcc00030u = ctx->saved_regs[9];
        *(volatile uint32_t *)0xbcc00020u = ctx->saved_regs[8];
        *(volatile uint32_t *)0xbc000044u = ctx->saved_regs[7];
        *(volatile uint32_t *)0xbc000040u = ctx->saved_regs[6];
        *(volatile uint32_t *)0xbc000038u = ctx->saved_regs[5];
        *(volatile uint32_t *)0xbc000034u = ctx->saved_regs[4];
        *(volatile uint32_t *)0xbc000030u = ctx->saved_regs[3];
        __asm__ volatile("sync" ::: "memory");
        ctx->regs_saved = 0;
    }
}

int open_avc_init(OpenAvcCtx *ctx, const OpenAvcConfig *cfg)
{
    if (!ctx || !cfg) return -1;
    avc_memzero(ctx, sizeof(*ctx));

    if (avc_edram_configure(ctx, cfg->max_width, cfg->max_height,
                            cfg->max_refs, cfg->edram_mode) < 0) {
        return -2;
    }

    ctx->dma_window_phys = cfg->dma_window_phys & ~0x3fffffu;

    /* Optional colocated MV buffer for B-frames */
    if (cfg->col_mv_buf && cfg->col_mv_buf_size > 0) {
        uint32_t max_mbs = ((cfg->max_width + 15u) >> 4) * ((cfg->max_height + 15u) >> 4);
        uint32_t mv_stride   = max_mbs * 64u; /* up to 16 u32s per MB */
        uint32_t info_stride = max_mbs * 8u;  /* 2 u32s per MB */
        uint32_t need = (mv_stride + info_stride) * ctx->num_dpb_frames;
        if (cfg->col_mv_buf_size >= need) {
            ctx->col_mv_buf      = (uint8_t *)cfg->col_mv_buf;
            ctx->col_mv_buf_size = cfg->col_mv_buf_size;
            ctx->col_mv_stride   = mv_stride;
            ctx->col_info_stride = info_stride;
            ctx->has_col_buf     = 1;
        }
    }

    /* Save ME clock/controller registers before modifying */
    ctx->saved_regs[0]  = *(volatile uint32_t *)0xbc100050u;
    ctx->saved_regs[1]  = *(volatile uint32_t *)0xbc100054u;
    ctx->saved_regs[2]  = *(volatile uint32_t *)0xbc10005cu;
    ctx->saved_regs[3]  = *(volatile uint32_t *)0xbc000030u;
    ctx->saved_regs[4]  = *(volatile uint32_t *)0xbc000034u;
    ctx->saved_regs[5]  = *(volatile uint32_t *)0xbc000038u;
    ctx->saved_regs[6]  = *(volatile uint32_t *)0xbc000040u;
    ctx->saved_regs[7]  = *(volatile uint32_t *)0xbc000044u;
    ctx->saved_regs[8]  = *(volatile uint32_t *)0xbcc00020u;
    ctx->saved_regs[9]  = *(volatile uint32_t *)0xbcc00030u;
    ctx->saved_regs[10] = *(volatile uint32_t *)0xbcc00040u;
    ctx->saved_regs[11] = *(volatile uint32_t *)0xbcc00070u;
    ctx->regs_saved = 1;

    avc_dpb_reset(ctx);
    open_avc_hw_reset();
    avc_bs_set_window_and_mode(ctx->dma_window_phys, ctx->edram_mode);
    return 0;
}

int open_avc_decode_au(OpenAvcCtx *ctx, uint32_t au_phys, uint32_t au_size,
                       OpenAvcFrame *out_frame)
{
    if (!ctx || !out_frame || au_size == 0) return -1;
    avc_memzero(out_frame, sizeof(*out_frame));

    au_phys &= 0x0fffffffu;
    if ((au_phys & 0x1ffu) != 0u) return -6; /* must be 512-byte aligned */

    ctx->error = 0;
    int ret = 0;

    avc_hw_frame_begin();

    /* Update 4 MiB DMA window if AU is in a different 4 MiB bank */
    uint32_t win = au_phys & ~0x3fffffu;
    if (win != ctx->dma_window_phys) {
        ctx->dma_window_phys = win;
    }
    avc_bs_set_window_and_mode(ctx->dma_window_phys, ctx->edram_mode);

    if (avc_bs_dma_start(ctx, au_phys, au_size) < 0) {
        ret = -2;
        goto done;
    }

    int pic_started = 0;
    int pic_done    = 0;

    while (ctx->error == 0 && !pic_done) {
        uint32_t nal = avc_bs_next_nal(ctx);
        if (ctx->error != 0) break;

        uint32_t ntype = nal & 0x1fu;
        switch (ntype) {
        case 7: /* SPS */
            if (avc_parse_sps(ctx) < 0) { ret = -3; goto done; }
            break;
        case 8: /* PPS */
            if (avc_parse_pps(ctx) < 0) { ret = -4; goto done; }
            break;
        case 6: /* SEI */
            avc_parse_sei_skip(ctx);
            break;
        case 5: /* IDR slice */
        case 1: /* Non-IDR slice */
            if (!ctx->sps.valid || !ctx->pps.valid) {
                avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
                ret = -5;
                goto done;
            }
            if (avc_parse_slice_header(ctx, nal) < 0) {
                ret = -7;
                goto done;
            }
            if (!pic_started) {
                if (avc_dpb_begin_picture(ctx) < 0) {
                    ret = -8;
                    goto done;
                }
                pic_started = 1;
            }
            avc_dpb_build_ref_lists(ctx);
            if (avc_hw_decode_slice(ctx, (ctx->sh.first_mb_in_slice == 0), &pic_done) < 0) {
                ret = -9;
                goto done;
            }
            break;
        default:
            /* Skip AUD (9), filler (12), etc. */
            break;
        }
    }

    if (ctx->error != 0 || !pic_done) {
        ret = -10;
        goto done;
    }

    ret = avc_dpb_finish_picture(ctx, out_frame);

done:
    avc_hw_frame_end();
    return ret;
}

int open_avc_flush(OpenAvcCtx *ctx, OpenAvcFrame *out_frame)
{
    if (!ctx || !out_frame) return 0;
    avc_memzero(out_frame, sizeof(*out_frame));
    return avc_dpb_flush_one(ctx, out_frame);
}

void open_avc_get_stats(const OpenAvcCtx *ctx, OpenAvcStats *stats)
{
    if (!ctx || !stats) return;
    stats->last_error     = ctx->error;
    stats->mbs_decoded    = ctx->mbs_decoded;
    stats->frames_decoded = ctx->frames_decoded;
    stats->hw_status_0002 = ctx->last_0002;
}
