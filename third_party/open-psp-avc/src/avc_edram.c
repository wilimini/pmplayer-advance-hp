#include "open_avc.h"
#include "avc_asic.h"
#include "avc_internal.h"

/*
 * EDRAM DPB Pool layout & tiled-to-linear YUV420P detiler.
 *
 * Slim Mode 5 (0x0112 = 5): 4 MiB EDRAM, bank 0 = 0x000000, bank 1 = 0x200000.
 * Phat Mode 0 (0x0112 = 0): 2 MiB EDRAM, bank 0 = 0x000000, bank 1 = 0x080000.
 *
 * Units in 0x0403..0x041a are 8 bytes:
 *   Line buffers: 0x0000, 0x0200, 0x0100, 0x0300 (reserve 0x0000..0x03ff = 8 KiB/bank)
 *   Luma DPB base: 0x0400 units
 *   Each frame uses 2 field-slots (even MB cols = 2*s, odd MB cols = 2*s + 1).
 *   Within each slot: bank 0 holds top-field (even rows), bank 1 holds bot-field (odd rows).
 */

int avc_edram_configure(OpenAvcCtx *ctx, uint32_t max_w, uint32_t max_h,
                        uint32_t max_refs, uint32_t edram_mode)
{
    if (max_refs < 1) max_refs = 1;
    if (max_refs > OPEN_AVC_MAX_REF_FRAMES) max_refs = OPEN_AVC_MAX_REF_FRAMES;

    uint32_t mb_w = (max_w + 15u) >> 4;
    uint32_t h_aligned = (max_h + 15u) & ~15u;
    uint32_t field_slots = max_refs * 2u + 2u; /* up to 8 slots = 4 frames */
    if (field_slots > OPEN_AVC_MAX_DPB_FRAMES * 2u) {
        return -1;
    }

    uint32_t area = (mb_w + (mb_w & 1u)) * h_aligned;
    uint32_t y_field_bytes = ((area * 8u) + 0x3ffu) & ~0x3ffu;
    uint32_t c_field_bytes = ((area * 4u) + 0x3ffu) & ~0x3ffu;

    uint32_t total = (y_field_bytes + c_field_bytes) * field_slots + 0x4000u;
    uint32_t limit = (edram_mode == OPEN_AVC_EDRAM_MODE5_4MB) ? 0x00400000u : 0x00200000u;
    if (total > limit) {
        return -2;
    }

    ctx->edram_mode    = edram_mode;
    ctx->bank_stride   = (edram_mode == OPEN_AVC_EDRAM_MODE5_4MB) ? 0x00200000u : 0x00080000u;
    ctx->max_refs      = max_refs;
    ctx->num_dpb_frames = max_refs + 1u;
    ctx->y_base_units  = 0x0400u;
    ctx->y_step_units  = y_field_bytes >> 4;
    ctx->c_base_units  = ctx->y_base_units + ctx->y_step_units * field_slots;
    ctx->c_step_units  = c_field_bytes >> 4;
    ctx->y_field_bytes = y_field_bytes;
    return 0;
}

uint32_t avc_edram_unit_to_uncached(const OpenAvcCtx *ctx, uint32_t units, uint32_t bank)
{
    /*
     * Matches me_t2img.img avc_edram_unit_to_phys_addr (0x88366fb0..0x88367038):
     *   Mode 5 (4 MiB Slim): off = (((units >> 1) & 0x1ffff) << 4) + (bank << 21)
     *   Mode 0 (2 MiB Phat): off = (((units & 0x30000) | ((units >> 1) & 0x7fff)) << 4) + (bank << 19)
     * Returned in ME kseg1 uncached space (0xa0000000 | off).
     */
    uint32_t off;
    if (ctx->edram_mode == OPEN_AVC_EDRAM_MODE5_4MB) {
        off = (((units >> 1) & 0x1ffffu) << 4) + ((bank & 0xffu) << 21);
    } else {
        off = (((units & 0x30000u) | ((units >> 1) & 0x7fffu)) << 4) + ((bank & 0xffu) << 19);
    }
    return 0xa0000000u | off;
}

void avc_edram_fill_frame_addrs(const OpenAvcCtx *ctx, uint32_t slot_idx, OpenAvcFrame *f)
{
    /*
     * Slot 2*s holds top field (even rows), slot 2*s+1 holds bottom field (odd rows).
     * Within each field slot: bank 0 = even MB columns, bank 1 = odd MB columns.
     */
    uint32_t yt = ctx->y_base_units + (slot_idx * 2u) * ctx->y_step_units;
    uint32_t yb = ctx->y_base_units + (slot_idx * 2u + 1u) * ctx->y_step_units;
    uint32_t ct = ctx->c_base_units + (slot_idx * 2u) * ctx->c_step_units;
    uint32_t cb = ctx->c_base_units + (slot_idx * 2u + 1u) * ctx->c_step_units;

    f->slot_idx   = (uint8_t)slot_idx;
    f->y_even_top = avc_edram_unit_to_uncached(ctx, yt, 0);
    f->y_odd_top  = avc_edram_unit_to_uncached(ctx, yt, 1);
    f->y_even_bot = avc_edram_unit_to_uncached(ctx, yb, 0);
    f->y_odd_bot  = avc_edram_unit_to_uncached(ctx, yb, 1);
    f->c_even_top = avc_edram_unit_to_uncached(ctx, ct, 0);
    f->c_odd_top  = avc_edram_unit_to_uncached(ctx, ct, 1);
    f->c_even_bot = avc_edram_unit_to_uncached(ctx, cb, 0);
    f->c_odd_bot  = avc_edram_unit_to_uncached(ctx, cb, 1);
}

void avc_edram_program_dpb_regs(OpenAvcCtx *ctx, uint32_t out_slot_idx)
{
    uint32_t ye = ctx->y_base_units + (out_slot_idx * 2u) * ctx->y_step_units;
    uint32_t yo = ctx->y_base_units + (out_slot_idx * 2u + 1u) * ctx->y_step_units;
    uint32_t ce = ctx->c_base_units + (out_slot_idx * 2u) * ctx->c_step_units;
    uint32_t co = ctx->c_base_units + (out_slot_idx * 2u + 1u) * ctx->c_step_units;

    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0400) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_RECON_READY);
        return;
    }

    AVC_WR(0x0403, ctx->y_base_units);
    AVC_WR(0x0404, ctx->y_step_units);
    AVC_WR(0x0405, ctx->c_base_units);
    AVC_WR(0x0406, ctx->c_step_units);

    /* Line buffers (0x0413=y_even, 0x0414=y_odd, 0x0415=c_even, 0x0416=c_odd) */
    AVC_WR(0x0413, 0x0000u);
    AVC_WR(0x0414, 0x0100u);
    AVC_WR(0x0415, 0x0200u);
    AVC_WR(0x0416, 0x0300u);

    /* Output picture */
    AVC_WR(0x0417, ye);
    AVC_WR(0x0418, yo);
    AVC_WR(0x0419, ce);
    AVC_WR(0x041a, co);

    AVC_WR0(0x0430);
    AVC_WR0(0x0431);
    AVC_WR0(0x0432);
    AVC_WR0(0x0433);
    AVC_WR0(0x0434);
    AVC_WR0(0x0436);
    AVC_WR0(0x0437);
    AVC_WR0(0x0438);
}

static void detile_luma_plane(uint32_t src_addr, uint8_t *dst_y, uint32_t stride_y,
                              uint32_t height, uint32_t num_cols,
                              uint32_t is_odd_col, uint32_t is_bot_field)
{
    uint32_t rows = height >> 1;
    uint32_t row_stride = stride_y * 2u;

    for (uint32_t col = 0; col < num_cols; col++) {
        const volatile uint32_t *src =
            (const volatile uint32_t *)(src_addr + col * height * 8u);
        uint8_t *dst = dst_y + is_bot_field * stride_y + col * 32u + (is_odd_col << 4);
        for (uint32_t r = 0; r < rows; r++) {
            uint32_t *d = (uint32_t *)dst;
            d[0] = src[0];
            d[1] = src[1];
            d[2] = src[2];
            d[3] = src[3];
            src += 4;
            dst += row_stride;
        }
    }
}

static inline uint32_t pack_even_bytes(uint32_t w0, uint32_t w1)
{
    uint32_t lo0 = w0 & 0x00ff00ffu;
    uint32_t lo1 = w1 & 0x00ff00ffu;
    return (((lo1 & 0x00ff0000u) | ((lo1 & 0xffu) << 8)) << 8) |
           (((lo0 & 0x00ff0000u) | ((lo0 & 0xffu) << 8)) >> 8);
}

static inline uint32_t pack_odd_bytes(uint32_t w0, uint32_t w1)
{
    return ((w1 & 0xff000000u) | ((w1 & 0xff00u) << 8)) |
           (((w0 & 0xff000000u) | ((w0 & 0xff00u) << 8)) >> 16);
}

static void detile_chroma_plane(uint32_t src_addr,
                                uint8_t *dst_cb, uint32_t stride_cb,
                                uint8_t *dst_cr, uint32_t stride_cr,
                                uint32_t height, uint32_t num_cols,
                                uint32_t is_odd_col, uint32_t is_bot_field)
{
    uint32_t rows = height >> 2;
    uint32_t step_cb = stride_cb * 2u;
    uint32_t step_cr = stride_cr * 2u;

    for (uint32_t col = 0; col < num_cols; col++) {
        const volatile uint32_t *src =
            (const volatile uint32_t *)(src_addr + col * height * 4u);
        uint8_t *cb = dst_cb + is_bot_field * stride_cb + col * 16u + (is_odd_col << 3);
        uint8_t *cr = dst_cr + is_bot_field * stride_cr + col * 16u + (is_odd_col << 3);
        for (uint32_t r = 0; r < rows; r++) {
            uint32_t w0 = src[0], w1 = src[1], w2 = src[2], w3 = src[3];
            src += 4;
            ((uint32_t *)cb)[0] = pack_even_bytes(w0, w1);
            ((uint32_t *)cr)[0] = pack_odd_bytes(w0, w1);
            ((uint32_t *)cb)[1] = pack_even_bytes(w2, w3);
            ((uint32_t *)cr)[1] = pack_odd_bytes(w2, w3);
            cb += step_cb;
            cr += step_cr;
        }
    }
}

void open_avc_detile_yuv420p(const OpenAvcFrame *f,
                             uint8_t *dst_y, uint32_t stride_y,
                             uint8_t *dst_cb, uint32_t stride_cb,
                             uint8_t *dst_cr, uint32_t stride_cr)
{
    if (!f || !f->valid) return;
    uint32_t mb_w = f->width >> 4;
    uint32_t odd_cols  = mb_w >> 1;
    uint32_t even_cols = odd_cols + (mb_w & 1u);

    detile_luma_plane(f->y_even_top, dst_y, stride_y, f->height, even_cols, 0, 0);
    detile_luma_plane(f->y_odd_top,  dst_y, stride_y, f->height, odd_cols,  1, 0);
    detile_luma_plane(f->y_even_bot, dst_y, stride_y, f->height, even_cols, 0, 1);
    detile_luma_plane(f->y_odd_bot,  dst_y, stride_y, f->height, odd_cols,  1, 1);

    detile_chroma_plane(f->c_even_top, dst_cb, stride_cb, dst_cr, stride_cr, f->height, even_cols, 0, 0);
    detile_chroma_plane(f->c_odd_top,  dst_cb, stride_cb, dst_cr, stride_cr, f->height, odd_cols,  1, 0);
    detile_chroma_plane(f->c_even_bot, dst_cb, stride_cb, dst_cr, stride_cr, f->height, even_cols, 0, 1);
    detile_chroma_plane(f->c_odd_bot,  dst_cb, stride_cb, dst_cr, stride_cr, f->height, odd_cols,  1, 1);
}
