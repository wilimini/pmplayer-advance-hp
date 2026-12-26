#include "open_avc.h"
#include "avc_asic.h"
#include "avc_internal.h"

/*
 * H.264 Decoded Picture Buffer (DPB), POC derivation, Reference Picture Lists
 * (L0/L1), Reordering (RPLR), MMCO/Sliding Window, and Display-Order Output.
 */

void avc_dpb_reset(OpenAvcCtx *ctx)
{
    for (uint32_t i = 0; i < OPEN_AVC_MAX_DPB_FRAMES; i++) {
        AvcDpbSlot *s = &ctx->dpb[i];
        avc_memzero(s, sizeof(*s));
        s->slot_idx = (uint8_t)i;
        if (ctx->has_col_buf && ctx->col_mv_buf) {
            uint8_t *base = ctx->col_mv_buf + i * (ctx->col_mv_stride + ctx->col_info_stride);
            s->col_mv   = (uint32_t *)base;
            s->col_info = (uint32_t *)(base + ctx->col_mv_stride);
        }
    }
    ctx->cur_slot              = -1;
    ctx->prev_poc_msb          = 0;
    ctx->prev_poc_lsb          = 0;
    ctx->prev_frame_num_offset = 0;
    ctx->prev_frame_num        = 0;
    ctx->cur_gop_id            = 0;
}

static int32_t derive_poc(OpenAvcCtx *ctx)
{
    const AvcSps *sps = &ctx->sps;
    const AvcSliceHdr *sh = &ctx->sh;
    int is_idr = (sh->nal_unit_type == 5u);

    if (sps->poc_type == 0) {
        int32_t max_lsb = 1 << (sps->log2_max_pic_order_cnt_lsb_minus4 + 4u);
        int32_t lsb = (int32_t)sh->pic_order_cnt_lsb;
        int32_t prev_msb = is_idr ? 0 : ctx->prev_poc_msb;
        int32_t prev_lsb = is_idr ? 0 : (int32_t)ctx->prev_poc_lsb;
        int32_t msb;

        if (lsb < prev_lsb && (prev_lsb - lsb) >= (max_lsb >> 1)) {
            msb = prev_msb + max_lsb;
        } else if (lsb > prev_lsb && (lsb - prev_lsb) > (max_lsb >> 1)) {
            msb = prev_msb - max_lsb;
        } else {
            msb = prev_msb;
        }

        if (sh->nal_ref_idc != 0) {
            ctx->prev_poc_msb = msb;
            ctx->prev_poc_lsb = (uint32_t)lsb;
        }
        return msb + lsb;
    } else if (sps->poc_type == 2) {
        int32_t max_fn = 1 << (sps->log2_max_frame_num_minus4 + 4u);
        int32_t fno = is_idr ? 0 : ctx->prev_frame_num_offset;
        if (!is_idr && sh->frame_num < ctx->prev_frame_num) {
            fno += max_fn;
        }
        int32_t poc = is_idr ? 0 : ((sh->nal_ref_idc != 0) ? (2 * (fno + (int32_t)sh->frame_num))
                                                           : (2 * (fno + (int32_t)sh->frame_num) - 1));
        ctx->prev_frame_num_offset = fno;
        ctx->prev_frame_num = sh->frame_num;
        return poc;
    } else {
        /* POC type 1 */
        int32_t max_fn = 1 << (sps->log2_max_frame_num_minus4 + 4u);
        int32_t fno = is_idr ? 0 : ctx->prev_frame_num_offset;
        if (!is_idr && sh->frame_num < ctx->prev_frame_num) {
            fno += max_fn;
        }
        int32_t abs_fn = (sps->num_ref_frames_in_poc_cycle != 0) ? (fno + (int32_t)sh->frame_num) : 0;
        if (sh->nal_ref_idc == 0 && abs_fn > 0) abs_fn--;
        int32_t expected = 0;
        if (abs_fn > 0) {
            int32_t cycle_sum = 0;
            for (uint32_t i = 0; i < sps->num_ref_frames_in_poc_cycle; i++)
                cycle_sum += sps->offset_for_ref_frame[i];
            int32_t cycles = (abs_fn - 1) / (int32_t)sps->num_ref_frames_in_poc_cycle;
            int32_t rem    = (abs_fn - 1) % (int32_t)sps->num_ref_frames_in_poc_cycle;
            expected = cycles * cycle_sum;
            for (int32_t i = 0; i <= rem; i++)
                expected += sps->offset_for_ref_frame[i];
        }
        if (sh->nal_ref_idc == 0) expected += sps->offset_for_non_ref_pic;
        ctx->prev_frame_num_offset = fno;
        ctx->prev_frame_num = sh->frame_num;
        return expected + sh->delta_pic_order_cnt[0];
    }
}

static int find_free_slot(OpenAvcCtx *ctx)
{
    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        if (!ctx->dpb[i].in_use) return (int)i;
    }
    /* Evict any non-ref slot that has already been output */
    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        if (!ctx->dpb[i].is_ref && !ctx->dpb[i].output_needed) return (int)i;
    }
    /* Fallback 1: evict oldest already-outputted slot (never drop un-displayed frame first) */
    int best = -1;
    uint32_t best_order = 0xffffffffu;
    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        if (!ctx->dpb[i].output_needed && ctx->dpb[i].decode_order < best_order) {
            best_order = ctx->dpb[i].decode_order;
            best = (int)i;
        }
    }
    if (best >= 0) return best;

    /* Fallback 2: evict oldest slot overall */
    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        if (ctx->dpb[i].decode_order < best_order) {
            best_order = ctx->dpb[i].decode_order;
            best = (int)i;
        }
    }
    return best;
}

int avc_dpb_begin_picture(OpenAvcCtx *ctx)
{
    const AvcSliceHdr *sh = &ctx->sh;
    if (sh->nal_unit_type == 5u) {
        ctx->cur_gop_id++;
        /* IDR: mark all existing refs unused */
        for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
            ctx->dpb[i].is_ref = 0;
            if (sh->no_output_of_prior_pics_flag) {
                ctx->dpb[i].output_needed = 0;
                ctx->dpb[i].in_use = 0;
            } else if (!ctx->dpb[i].output_needed) {
                ctx->dpb[i].in_use = 0;
            }
        }
    }

    int slot = find_free_slot(ctx);
    if (slot < 0) return -1;

    AvcDpbSlot *s = &ctx->dpb[slot];
    s->in_use        = 1;
    s->is_ref        = 0; /* marked at finish_picture */
    s->output_needed = 1;
    s->slice_type    = sh->slice_type;
    s->is_idr        = (sh->nal_unit_type == 5u) ? 1 : 0;
    s->frame_num     = sh->frame_num;
    s->pic_num       = (int32_t)sh->frame_num;
    s->long_term_frame_idx = -1;
    s->poc           = derive_poc(ctx);
    s->gop_id        = ctx->cur_gop_id;
    s->decode_order  = ++ctx->decode_counter;
    s->width         = ctx->sps.pic_width_in_mbs * 16u;
    s->height        = ctx->sps.pic_height_in_mbs * 16u;

    ctx->cur_slot = slot;
    return 0;
}

static void update_pic_nums(OpenAvcCtx *ctx)
{
    int32_t max_fn = 1 << (ctx->sps.log2_max_frame_num_minus4 + 4u);
    int32_t cur_fn = (int32_t)ctx->sh.frame_num;

    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        AvcDpbSlot *s = &ctx->dpb[i];
        if (s->in_use && s->is_ref == 1) {
            int32_t fn = (int32_t)s->frame_num;
            s->pic_num = (fn > cur_fn) ? (fn - max_fn) : fn;
        }
    }
}

static void apply_rplr(OpenAvcCtx *ctx, int32_t *list, uint32_t *cnt,
                       uint32_t active_cnt, const AvcRplrCmd *cmds)
{
    int32_t max_fn = 1 << (ctx->sps.log2_max_frame_num_minus4 + 4u);
    int32_t pred   = (int32_t)ctx->sh.frame_num;
    uint32_t ref_idx = 0;

    for (int n = 0; n < 16; n++) {
        uint8_t idc = cmds[n].idc;
        if (idc == 3u) break;

        int found = -1;
        if (idc == 0u || idc == 1u) {
            int32_t diff = (int32_t)cmds[n].val + 1;
            if (idc == 0u) {
                pred -= diff;
                if (pred < 0) pred += max_fn;
            } else {
                pred += diff;
                if (pred >= max_fn) pred -= max_fn;
            }
            int32_t target_pn = (pred > (int32_t)ctx->sh.frame_num) ? (pred - max_fn) : pred;
            for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 1 && ctx->dpb[i].pic_num == target_pn) {
                    found = (int)i;
                    break;
                }
            }
        } else if (idc == 2u) {
            int32_t lt = (int32_t)cmds[n].val;
            for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 2 && ctx->dpb[i].long_term_frame_idx == lt) {
                    found = (int)i;
                    break;
                }
            }
        }

        if (found >= 0 && ref_idx < 16u) {
            for (uint32_t c = active_cnt; c > ref_idx; c--) {
                if (c < 16u) list[c] = list[c - 1];
            }
            list[ref_idx++] = found;
            uint32_t nidx = ref_idx;
            for (uint32_t c = ref_idx; c <= active_cnt && c < 16u; c++) {
                if (list[c] != found) list[nidx++] = list[c];
            }
            if (*cnt < active_cnt) *cnt = active_cnt;
        }
    }
}

void avc_dpb_build_ref_lists(OpenAvcCtx *ctx)
{
    update_pic_nums(ctx);

    for (int i = 0; i < 16; i++) {
        ctx->ref_l0[i] = -1;
        ctx->ref_l1[i] = -1;
    }
    ctx->ref_l0_cnt = 0;
    ctx->ref_l1_cnt = 0;

    if (ctx->sh.slice_type == AVC_SLICE_P) {
        /* P-slice L0: short-term descending PicNum, then long-term ascending */
        int32_t st[OPEN_AVC_MAX_DPB_FRAMES], lt[OPEN_AVC_MAX_DPB_FRAMES];
        uint32_t st_n = 0, lt_n = 0;
        for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
            if (!ctx->dpb[i].in_use) continue;
            if (ctx->dpb[i].is_ref == 1) st[st_n++] = (int32_t)i;
            else if (ctx->dpb[i].is_ref == 2) lt[lt_n++] = (int32_t)i;
        }
        for (uint32_t a = 0; a < st_n; a++)
            for (uint32_t b = a + 1; b < st_n; b++)
                if (ctx->dpb[st[b]].pic_num > ctx->dpb[st[a]].pic_num) {
                    int32_t t = st[a]; st[a] = st[b]; st[b] = t;
                }
        for (uint32_t a = 0; a < lt_n; a++)
            for (uint32_t b = a + 1; b < lt_n; b++)
                if (ctx->dpb[lt[b]].long_term_frame_idx < ctx->dpb[lt[a]].long_term_frame_idx) {
                    int32_t t = lt[a]; lt[a] = lt[b]; lt[b] = t;
                }
        for (uint32_t i = 0; i < st_n; i++) ctx->ref_l0[ctx->ref_l0_cnt++] = st[i];
        for (uint32_t i = 0; i < lt_n; i++) ctx->ref_l0[ctx->ref_l0_cnt++] = lt[i];

        if (ctx->sh.rplr_l0_flag) {
            apply_rplr(ctx, ctx->ref_l0, &ctx->ref_l0_cnt,
                       (uint32_t)ctx->sh.num_ref_idx_l0_active_minus1 + 1u, ctx->sh.rplr_l0);
        }
    } else if (ctx->sh.slice_type == AVC_SLICE_B) {
        int32_t cur_poc = ctx->dpb[ctx->cur_slot].poc;
        int32_t lt_arr[OPEN_AVC_MAX_DPB_FRAMES], past[OPEN_AVC_MAX_DPB_FRAMES], fut[OPEN_AVC_MAX_DPB_FRAMES];
        uint32_t lt_n = 0, past_n = 0, fut_n = 0;

        for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
            if (!ctx->dpb[i].in_use) continue;
            if (ctx->dpb[i].is_ref == 1) {
                if (ctx->dpb[i].poc < cur_poc) past[past_n++] = (int32_t)i;
                else                           fut[fut_n++]   = (int32_t)i;
            } else if (ctx->dpb[i].is_ref == 2) {
                lt_arr[lt_n++] = (int32_t)i;
            }
        }
        /* past: descending POC */
        for (uint32_t a = 0; a < past_n; a++)
            for (uint32_t b = a + 1; b < past_n; b++)
                if (ctx->dpb[past[b]].poc > ctx->dpb[past[a]].poc) {
                    int32_t t = past[a]; past[a] = past[b]; past[b] = t;
                }
        /* fut: ascending POC */
        for (uint32_t a = 0; a < fut_n; a++)
            for (uint32_t b = a + 1; b < fut_n; b++)
                if (ctx->dpb[fut[b]].poc < ctx->dpb[fut[a]].poc) {
                    int32_t t = fut[a]; fut[a] = fut[b]; fut[b] = t;
                }
        /* lt: ascending long_term_frame_idx */
        for (uint32_t a = 0; a < lt_n; a++)
            for (uint32_t b = a + 1; b < lt_n; b++)
                if (ctx->dpb[lt_arr[b]].long_term_frame_idx < ctx->dpb[lt_arr[a]].long_term_frame_idx) {
                    int32_t t = lt_arr[a]; lt_arr[a] = lt_arr[b]; lt_arr[b] = t;
                }

        /* L0: past, then fut, then lt */
        for (uint32_t i = 0; i < past_n; i++) ctx->ref_l0[ctx->ref_l0_cnt++] = past[i];
        for (uint32_t i = 0; i < fut_n;  i++) ctx->ref_l0[ctx->ref_l0_cnt++] = fut[i];
        for (uint32_t i = 0; i < lt_n;   i++) ctx->ref_l0[ctx->ref_l0_cnt++] = lt_arr[i];

        /* L1: fut, then past, then lt */
        for (uint32_t i = 0; i < fut_n;  i++) ctx->ref_l1[ctx->ref_l1_cnt++] = fut[i];
        for (uint32_t i = 0; i < past_n; i++) ctx->ref_l1[ctx->ref_l1_cnt++] = past[i];
        for (uint32_t i = 0; i < lt_n;   i++) ctx->ref_l1[ctx->ref_l1_cnt++] = lt_arr[i];

        /* Swap L1[0] and L1[1] if L0 == L1 and len > 1 */
        if (ctx->ref_l1_cnt > 1 && ctx->ref_l0_cnt == ctx->ref_l1_cnt) {
            int eq = 1;
            for (uint32_t i = 0; i < ctx->ref_l0_cnt; i++) {
                if (ctx->ref_l0[i] != ctx->ref_l1[i]) { eq = 0; break; }
            }
            if (eq) {
                int32_t t = ctx->ref_l1[0];
                ctx->ref_l1[0] = ctx->ref_l1[1];
                ctx->ref_l1[1] = t;
            }
        }

        if (ctx->sh.rplr_l0_flag) {
            apply_rplr(ctx, ctx->ref_l0, &ctx->ref_l0_cnt,
                       (uint32_t)ctx->sh.num_ref_idx_l0_active_minus1 + 1u, ctx->sh.rplr_l0);
        }
        if (ctx->sh.rplr_l1_flag) {
            apply_rplr(ctx, ctx->ref_l1, &ctx->ref_l1_cnt,
                       (uint32_t)ctx->sh.num_ref_idx_l1_active_minus1 + 1u, ctx->sh.rplr_l1);
        }
    }

    /*
     * Pack hardware ref code tables (0x0550 / 0x0551): 4 bytes per word, 8 words per list.
     * Unused entries MUST be 0xff (invalid sentinel, matching me_t2img.img 0x883672c0).
     */
    for (int i = 0; i < 16; i++) ctx->hw_ref_codes[i] = 0xffffffffu;
    for (int i = 0; i < 8; i++)  ctx->hw_ref_map[i]   = 0xff;

    for (uint32_t i = 0; i < ctx->ref_l0_cnt && i < 16u; i++) {
        uint8_t code = (uint8_t)(ctx->ref_l0[i] * 2); /* frame slot -> even field slot index */
        uint32_t shift = (i & 3u) * 8u;
        ctx->hw_ref_codes[i >> 2] = (ctx->hw_ref_codes[i >> 2] & ~(0xffu << shift)) |
                                    ((uint32_t)code << shift);
        if (code < 8u && ctx->hw_ref_map[code] == 0xff) {
            ctx->hw_ref_map[code] = (int32_t)i;
        }
    }
    for (uint32_t i = 0; i < ctx->ref_l1_cnt && i < 16u; i++) {
        uint8_t code = (uint8_t)(ctx->ref_l1[i] * 2);
        uint32_t shift = (i & 3u) * 8u;
        ctx->hw_ref_codes[8u + (i >> 2)] = (ctx->hw_ref_codes[8u + (i >> 2)] & ~(0xffu << shift)) |
                                           ((uint32_t)code << shift);
    }

    /* Compute implicit B-frame weights & temporal direct dist_scale_factor */
    if (ctx->sh.slice_type == AVC_SLICE_B) {
        int32_t cur_poc = ctx->dpb[ctx->cur_slot].poc;
        for (uint32_t l0 = 0; l0 < 8u; l0++) {
            int s0 = (l0 < ctx->ref_l0_cnt) ? ctx->ref_l0[l0] : -1;
            int32_t p0 = (s0 >= 0) ? ctx->dpb[s0].poc : 0;
            int lt0 = (s0 >= 0 && ctx->dpb[s0].is_ref == 2);
            for (uint32_t l1 = 0; l1 < 8u; l1++) {
                int s1 = (l1 < ctx->ref_l1_cnt) ? ctx->ref_l1[l1] : -1;
                int32_t p1 = (s1 >= 0) ? ctx->dpb[s1].poc : 0;
                int lt1 = (s1 >= 0 && ctx->dpb[s1].is_ref == 2);

                int32_t td = p1 - p0;
                int32_t td_c = (td < -128) ? -128 : ((td > 127) ? 127 : td);
                int32_t abs_td2 = td_c / 2;
                if (abs_td2 < 0) abs_td2 = -abs_td2;
                int32_t tb = cur_poc - p0;
                if (tb < -128) tb = -128;
                if (tb > 127)  tb = 127;

                uint16_t wpack = 0x2020u;
                int32_t dsf = 0;
                if (td != 0 && s0 >= 0 && s1 >= 0) {
                    int32_t tx = (0x4000 + abs_td2) / td_c;
                    int32_t v  = tb * tx + 32;
                    dsf = v >> 6;
                    if ((uint32_t)(dsf + 256) < 0x301u && !lt0 && !lt1) {
                        uint32_t w1 = ((uint32_t)v >> 8) & 0xffu;
                        wpack = (uint16_t)(((64u - w1) & 0xffu) | (w1 << 8));
                    } else {
                        if (dsf < -1024) dsf = -1024;
                        if (dsf > 1023)  dsf = 1023;
                    }
                }
                ctx->implicit_w[l1 * 8u + l0] = wpack;
                if (l1 == 0) {
                    ctx->dist_scale[l0] = (uint16_t)(((uint32_t)dsf & 0x7fffu) |
                                                     ((uint32_t)(lt0 || td == 0) << 15));
                }
            }
        }
    }
}

static void mark_current_picture(OpenAvcCtx *ctx)
{
    const AvcSliceHdr *sh = &ctx->sh;
    AvcDpbSlot *cur = &ctx->dpb[ctx->cur_slot];

    if (sh->nal_ref_idc == 0) {
        cur->is_ref = 0;
        return;
    }

    if (sh->nal_unit_type == 5u) {
        cur->is_ref = sh->long_term_reference_flag ? 2 : 1;
        cur->long_term_frame_idx = sh->long_term_reference_flag ? 0 : -1;
        return;
    }

    if (sh->adaptive_ref_pic_marking_mode_flag) {
        int cur_marked_lt = 0;
        for (int n = 0; n < 16; n++) {
            uint8_t op = sh->mmco[n].op;
            if (op == 0) break;
            if (op == 1) {
                int32_t target_pn = (int32_t)sh->frame_num - (int32_t)(sh->mmco[n].arg1 + 1u);
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 1 && ctx->dpb[i].pic_num == target_pn) {
                        ctx->dpb[i].is_ref = 0;
                        if (!ctx->dpb[i].output_needed) ctx->dpb[i].in_use = 0;
                    }
                }
            } else if (op == 2) {
                int32_t lt = (int32_t)sh->mmco[n].arg1;
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 2 && ctx->dpb[i].long_term_frame_idx == lt) {
                        ctx->dpb[i].is_ref = 0;
                        if (!ctx->dpb[i].output_needed) ctx->dpb[i].in_use = 0;
                    }
                }
            } else if (op == 3) {
                int32_t target_pn = (int32_t)sh->frame_num - (int32_t)(sh->mmco[n].arg1 + 1u);
                int32_t lt = (int32_t)sh->mmco[n].arg2;
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 2 && ctx->dpb[i].long_term_frame_idx == lt) {
                        ctx->dpb[i].is_ref = 0;
                        if (!ctx->dpb[i].output_needed) ctx->dpb[i].in_use = 0;
                    }
                }
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 1 && ctx->dpb[i].pic_num == target_pn) {
                        ctx->dpb[i].is_ref = 2;
                        ctx->dpb[i].long_term_frame_idx = lt;
                    }
                }
            } else if (op == 4) {
                int32_t max_lt = (int32_t)sh->mmco[n].arg1 - 1;
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 2 && ctx->dpb[i].long_term_frame_idx > max_lt) {
                        ctx->dpb[i].is_ref = 0;
                        if (!ctx->dpb[i].output_needed) ctx->dpb[i].in_use = 0;
                    }
                }
            } else if (op == 5) {
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if ((int)i == ctx->cur_slot) continue;
                    ctx->dpb[i].is_ref = 0;
                    if (!ctx->dpb[i].output_needed) ctx->dpb[i].in_use = 0;
                }
            } else if (op == 6) {
                int32_t lt = (int32_t)sh->mmco[n].arg1;
                for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
                    if (ctx->dpb[i].in_use && ctx->dpb[i].is_ref == 2 && ctx->dpb[i].long_term_frame_idx == lt) {
                        ctx->dpb[i].is_ref = 0;
                        if (!ctx->dpb[i].output_needed) ctx->dpb[i].in_use = 0;
                    }
                }
                cur->is_ref = 2;
                cur->long_term_frame_idx = lt;
                cur_marked_lt = 1;
            }
        }
        if (!cur_marked_lt) cur->is_ref = 1;
    } else {
        /* Sliding window: if active refs == max_refs, unmark lowest pic_num short-term ref */
        uint32_t ref_cnt = 0;
        int oldest_st = -1;
        int32_t min_pn = 0x7fffffff;
        for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
            if (!ctx->dpb[i].in_use || !ctx->dpb[i].is_ref) continue;
            ref_cnt++;
            if (ctx->dpb[i].is_ref == 1 && ctx->dpb[i].pic_num < min_pn) {
                min_pn = ctx->dpb[i].pic_num;
                oldest_st = (int)i;
            }
        }
        uint32_t limit = ctx->sps.num_ref_frames ? ctx->sps.num_ref_frames : 1u;
        if (limit > ctx->max_refs) limit = ctx->max_refs;
        if (ref_cnt >= limit && oldest_st >= 0) {
            ctx->dpb[oldest_st].is_ref = 0;
            if (!ctx->dpb[oldest_st].output_needed) {
                ctx->dpb[oldest_st].in_use = 0;
            }
        }
        cur->is_ref = 1;
    }
}

static inline int slot_precedes(const AvcDpbSlot *a, const AvcDpbSlot *b)
{
    if (a->gop_id != b->gop_id) return a->gop_id < b->gop_id;
    return a->poc < b->poc;
}

static int emit_lowest_poc(OpenAvcCtx *ctx, OpenAvcFrame *out_frame)
{
    int best = -1;
    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        if (ctx->dpb[i].in_use && ctx->dpb[i].output_needed) {
            if (best < 0 || slot_precedes(&ctx->dpb[i], &ctx->dpb[best])) {
                best = (int)i;
            }
        }
    }
    if (best < 0) return 0;

    AvcDpbSlot *s = &ctx->dpb[best];
    avc_memzero(out_frame, sizeof(*out_frame));
    out_frame->width       = s->width;
    out_frame->height      = s->height;
    out_frame->crop_left   = ctx->sps.crop_left * 2u;
    out_frame->crop_right  = ctx->sps.crop_right * 2u;
    out_frame->crop_top    = ctx->sps.crop_top * 2u;
    out_frame->crop_bottom = ctx->sps.crop_bottom * 2u;
    out_frame->poc         = s->poc;
    out_frame->frame_num   = s->frame_num;
    out_frame->slice_type  = s->slice_type;
    out_frame->is_idr      = s->is_idr;
    out_frame->valid       = 1;
    avc_edram_fill_frame_addrs(ctx, s->slot_idx, out_frame);

    s->output_needed = 0;
    if (!s->is_ref) {
        s->in_use = 0;
    }
    return 1;
}

int avc_dpb_finish_picture(OpenAvcCtx *ctx, OpenAvcFrame *out_frame)
{
    mark_current_picture(ctx);
    ctx->frames_decoded++;

    uint32_t out_cnt = 0;
    uint32_t used_cnt = 0;
    int prior_gop_pending = 0;
    for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
        if (ctx->dpb[i].in_use) used_cnt++;
        if (ctx->dpb[i].in_use && ctx->dpb[i].output_needed) {
            out_cnt++;
            if (ctx->dpb[i].gop_id < ctx->cur_gop_id) {
                prior_gop_pending = 1;
            }
        }
    }

    const AvcDpbSlot *cur = &ctx->dpb[ctx->cur_slot];
    uint32_t reorder_limit = (ctx->num_dpb_frames > 2u) ? (ctx->num_dpb_frames - 2u) : 1u;
    int low_delay = (ctx->sps.profile_idc == 66u || ctx->sps.poc_type == 2u);

    /*
     * H.264 bumping:
     *   - Always drain any remaining frames from a prior GOP first.
     *   - Low-delay streams (Baseline / POC type 2) and IDR frames (no later frame
     *     in the same GOP can precede an IDR in output order) emit immediately.
     *   - Non-B anchor frames (I/P) emit the previous anchor once >= 2 frames await output.
     *   - Also emit when DPB reaches capacity or exceeds reorder_limit.
     */
    if (low_delay || prior_gop_pending || cur->is_idr ||
        (cur->slice_type != AVC_SLICE_B && out_cnt >= 2u) ||
        used_cnt >= ctx->num_dpb_frames || out_cnt > reorder_limit) {
        return emit_lowest_poc(ctx, out_frame);
    }

    /* Emit non-ref B-frame immediately when it is the earliest (gop_id, poc) */
    if (cur->slice_type == AVC_SLICE_B && cur->is_ref == 0) {
        int is_min = 1;
        for (uint32_t i = 0; i < ctx->num_dpb_frames; i++) {
            if ((int)i == ctx->cur_slot) continue;
            if (ctx->dpb[i].in_use && ctx->dpb[i].output_needed &&
                slot_precedes(&ctx->dpb[i], cur)) {
                is_min = 0;
                break;
            }
        }
        if (is_min) return emit_lowest_poc(ctx, out_frame);
    }

    out_frame->valid = 0;
    return 0;
}

int avc_dpb_flush_one(OpenAvcCtx *ctx, OpenAvcFrame *out_frame)
{
    return emit_lowest_poc(ctx, out_frame);
}
