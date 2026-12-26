#include "open_avc.h"
#include "avc_asic.h"
#include "avc_internal.h"

/*
 * H.264/AVC NAL header parsers (SPS, PPS, Slice Header, SEI)
 * using the hardware Bank 3 RBSP bit reader (0x0360..0x0364).
 */

static void skip_hrd_params(OpenAvcCtx *ctx)
{
    uint32_t cpb_cnt_m1 = avc_bs_ue(ctx);
    (void)avc_bs_u(ctx, 4); /* bit_rate_scale */
    (void)avc_bs_u(ctx, 4); /* cpb_size_scale */
    for (uint32_t i = 0; i <= cpb_cnt_m1 && !ctx->error; i++) {
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
        (void)avc_bs_u(ctx, 1);
    }
    (void)avc_bs_u(ctx, 5);
    (void)avc_bs_u(ctx, 5);
    (void)avc_bs_u(ctx, 5);
    (void)avc_bs_u(ctx, 5);
}

static void parse_vui_skip(OpenAvcCtx *ctx)
{
    if (avc_bs_u(ctx, 1)) { /* aspect_ratio_info_present_flag */
        uint32_t idc = avc_bs_u(ctx, 8);
        if (idc == 255u) {
            (void)avc_bs_u(ctx, 16);
            (void)avc_bs_u(ctx, 16);
        }
    }
    if (avc_bs_u(ctx, 1)) (void)avc_bs_u(ctx, 1); /* overscan */
    if (avc_bs_u(ctx, 1)) { /* video_signal_type */
        (void)avc_bs_u(ctx, 3);
        (void)avc_bs_u(ctx, 1);
        if (avc_bs_u(ctx, 1)) { /* colour_description */
            (void)avc_bs_u(ctx, 8);
            (void)avc_bs_u(ctx, 8);
            (void)avc_bs_u(ctx, 8);
        }
    }
    if (avc_bs_u(ctx, 1)) { /* chroma_loc_info */
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
    }
    if (avc_bs_u(ctx, 1)) { /* timing_info */
        (void)avc_bs_u(ctx, 32);
        (void)avc_bs_u(ctx, 32);
        (void)avc_bs_u(ctx, 1);
    }
    uint32_t nal_hrd = avc_bs_u(ctx, 1);
    if (nal_hrd) skip_hrd_params(ctx);
    uint32_t vcl_hrd = avc_bs_u(ctx, 1);
    if (vcl_hrd) skip_hrd_params(ctx);
    if (nal_hrd || vcl_hrd) (void)avc_bs_u(ctx, 1);
    (void)avc_bs_u(ctx, 1); /* pic_struct_present_flag */
    if (avc_bs_u(ctx, 1)) { /* bitstream_restriction */
        (void)avc_bs_u(ctx, 1);
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
        (void)avc_bs_ue(ctx);
    }
}

int avc_parse_sps(OpenAvcCtx *ctx)
{
    AvcSps *s = &ctx->sps;
    avc_memzero(s, sizeof(*s));
    ctx->error = 0;

    avc_bs_header_begin(ctx);
    s->profile_idc      = (uint8_t)avc_bs_u(ctx, 8);
    s->constraint_flags = (uint8_t)avc_bs_u(ctx, 8);
    s->level_idc        = (uint8_t)avc_bs_u(ctx, 8);
    s->sps_id           = (uint8_t)avc_bs_ue(ctx);

    /* Reject High Profile (profile_idc >= 100) since PSP ASIC is Baseline/Main */
    if (s->profile_idc >= 100u) {
        avc_bs_header_end();
        avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
        return -1;
    }

    s->log2_max_frame_num_minus4 = (uint8_t)avc_bs_ue(ctx);
    s->poc_type                  = (uint8_t)avc_bs_ue(ctx);
    if (s->poc_type == 0) {
        s->log2_max_pic_order_cnt_lsb_minus4 = (uint8_t)avc_bs_ue(ctx);
    } else if (s->poc_type == 1) {
        s->delta_pic_order_always_zero_flag = (uint8_t)avc_bs_u(ctx, 1);
        s->offset_for_non_ref_pic           = avc_bs_se(ctx);
        s->offset_for_top_to_bottom_field   = avc_bs_se(ctx);
        s->num_ref_frames_in_poc_cycle      = (uint8_t)avc_bs_ue(ctx);
        for (uint32_t i = 0; i < s->num_ref_frames_in_poc_cycle && !ctx->error; i++) {
            s->offset_for_ref_frame[i] = avc_bs_se(ctx);
        }
    }

    s->num_ref_frames = (uint8_t)avc_bs_ue(ctx);
    s->gaps_allowed   = (uint8_t)avc_bs_u(ctx, 1);
    uint32_t w_m1     = avc_bs_ue(ctx);
    uint32_t h_m1     = avc_bs_ue(ctx);
    s->frame_mbs_only_flag = (uint8_t)avc_bs_u(ctx, 1);
    if (!s->frame_mbs_only_flag) {
        s->mbaff_flag = (uint8_t)avc_bs_u(ctx, 1);
    }
    s->direct_8x8_inference_flag = (uint8_t)avc_bs_u(ctx, 1);
    s->crop_flag = (uint8_t)avc_bs_u(ctx, 1);
    if (s->crop_flag) {
        s->crop_left   = avc_bs_ue(ctx);
        s->crop_right  = avc_bs_ue(ctx);
        s->crop_top    = avc_bs_ue(ctx);
        s->crop_bottom = avc_bs_ue(ctx);
    }
    s->vui_present = (uint8_t)avc_bs_u(ctx, 1);
    if (s->vui_present) {
        parse_vui_skip(ctx);
    }
    avc_bs_header_end();

    s->pic_width_in_mbs  = w_m1 + 1u;
    s->pic_height_in_mbs = (h_m1 + 1u) * (2u - s->frame_mbs_only_flag);

    if (ctx->error != 0 ||
        s->pic_width_in_mbs > OPEN_AVC_MAX_MB_W ||
        s->pic_height_in_mbs > OPEN_AVC_MAX_MB_H ||
        s->log2_max_frame_num_minus4 > 12u ||
        s->poc_type > 2u ||
        s->num_ref_frames > OPEN_AVC_MAX_REF_FRAMES) {
        avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
        return -1;
    }

    s->valid = 1;
    return 0;
}

int avc_parse_pps(OpenAvcCtx *ctx)
{
    AvcPps *p = &ctx->pps;
    avc_memzero(p, sizeof(*p));
    ctx->error = 0;

    avc_bs_header_begin(ctx);
    p->pps_id                   = (uint8_t)avc_bs_ue(ctx);
    p->sps_id                   = (uint8_t)avc_bs_ue(ctx);
    p->entropy_coding_mode_flag = (uint8_t)avc_bs_u(ctx, 1);
    p->pic_order_present_flag   = (uint8_t)avc_bs_u(ctx, 1);
    uint32_t num_slice_groups_m1 = avc_bs_ue(ctx);
    if (num_slice_groups_m1 != 0) {
        avc_bs_header_end();
        avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
        return -1;
    }
    p->num_ref_idx_l0_default_active_minus1 = (uint8_t)avc_bs_ue(ctx);
    p->num_ref_idx_l1_default_active_minus1 = (uint8_t)avc_bs_ue(ctx);
    p->weighted_pred_flag       = (uint8_t)avc_bs_u(ctx, 1);
    p->weighted_bipred_idc      = (uint8_t)avc_bs_u(ctx, 2);
    p->pic_init_qp_minus26      = (int8_t)avc_bs_se(ctx);
    p->pic_init_qs_minus26      = (int8_t)avc_bs_se(ctx);
    p->chroma_qp_index_offset   = (int8_t)avc_bs_se(ctx);
    p->deblocking_filter_control_present_flag = (uint8_t)avc_bs_u(ctx, 1);
    p->constrained_intra_pred_flag            = (uint8_t)avc_bs_u(ctx, 1);
    p->redundant_pic_cnt_present_flag         = (uint8_t)avc_bs_u(ctx, 1);
    avc_bs_header_end();

    if (ctx->error != 0) return -1;
    p->valid = 1;
    return 0;
}

static void parse_pred_weight_list(OpenAvcCtx *ctx, int list_id, uint32_t max_idx)
{
    AvcSliceHdr *sh = &ctx->sh;
    uint32_t def_luma = (sh->luma_log2_weight_denom == 7) ? 0x7fu : (1u << sh->luma_log2_weight_denom);
    uint32_t def_chr  = (sh->chroma_log2_weight_denom == 7) ? 0x7f007fu : (0x00010001u << sh->chroma_log2_weight_denom);
    uint32_t *wl = (list_id == 0) ? sh->w_luma_l0 : sh->w_luma_l1;
    uint32_t *wc = (list_id == 0) ? sh->w_chroma_l0 : sh->w_chroma_l1;

    for (uint32_t i = 0; i <= max_idx && i < 32u && !ctx->error; i++) {
        if (avc_bs_u(ctx, 1)) {
            uint32_t w = (uint32_t)avc_bs_se(ctx) & 0xffu;
            uint32_t o = (uint32_t)avc_bs_se(ctx) & 0xffu;
            wl[i] = (o << 8) | w;
        } else {
            wl[i] = def_luma;
        }
        if (avc_bs_u(ctx, 1)) {
            uint32_t w0 = (uint32_t)avc_bs_se(ctx) & 0xffu;
            uint32_t o0 = (uint32_t)avc_bs_se(ctx) & 0xffu;
            uint32_t w1 = (uint32_t)avc_bs_se(ctx) & 0xffu;
            uint32_t o1 = (uint32_t)avc_bs_se(ctx) & 0xffu;
            wc[i] = (o1 << 24) | (w1 << 16) | (o0 << 8) | w0;
        } else {
            wc[i] = def_chr;
        }
    }
}

int avc_parse_slice_header(OpenAvcCtx *ctx, uint32_t nal_header)
{
    AvcSps *s = &ctx->sps;
    AvcPps *p = &ctx->pps;
    AvcSliceHdr *sh = &ctx->sh;
    avc_memzero(sh, sizeof(*sh));
    ctx->error = 0;

    sh->nal_ref_idc   = (uint8_t)((nal_header >> 5) & 3u);
    sh->nal_unit_type = (uint8_t)(nal_header & 0x1fu);

    avc_bs_header_begin(ctx);
    sh->first_mb_in_slice = avc_bs_ue(ctx);
    sh->raw_slice_type    = (uint8_t)avc_bs_ue(ctx);
    sh->pps_id            = (uint8_t)avc_bs_ue(ctx);

    uint8_t st = sh->raw_slice_type;
    if (st >= 5u) st -= 5u;
    if (st == 3u) st = AVC_SLICE_P;
    if (st == 4u) st = AVC_SLICE_I;
    sh->slice_type = st;

    sh->frame_num = avc_bs_u(ctx, (uint32_t)s->log2_max_frame_num_minus4 + 4u);
    if (!s->frame_mbs_only_flag) {
        sh->field_pic_flag = (uint8_t)avc_bs_u(ctx, 1);
        if (sh->field_pic_flag) {
            sh->bottom_field_flag = (uint8_t)avc_bs_u(ctx, 1);
            avc_bs_header_end();
            avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
            return -1; /* Interlaced field slices not supported */
        }
    }
    if (sh->nal_unit_type == 5u) {
        sh->idr_pic_id = avc_bs_ue(ctx);
    }
    if (s->poc_type == 0) {
        sh->pic_order_cnt_lsb = avc_bs_u(ctx, (uint32_t)s->log2_max_pic_order_cnt_lsb_minus4 + 4u);
        if (p->pic_order_present_flag && !sh->field_pic_flag) {
            sh->delta_pic_order_cnt_bottom = avc_bs_se(ctx);
        }
    } else if (s->poc_type == 1 && !s->delta_pic_order_always_zero_flag) {
        sh->delta_pic_order_cnt[0] = avc_bs_se(ctx);
        if (p->pic_order_present_flag && !sh->field_pic_flag) {
            sh->delta_pic_order_cnt[1] = avc_bs_se(ctx);
        }
    }
    if (p->redundant_pic_cnt_present_flag) {
        (void)avc_bs_ue(ctx);
    }

    int is_b = (st == AVC_SLICE_B);
    int is_p = (st == AVC_SLICE_P);
    int is_i = (st == AVC_SLICE_I);

    if (is_b) {
        sh->direct_spatial_mv_pred_flag = (uint8_t)avc_bs_u(ctx, 1);
    }
    if (is_p || is_b) {
        uint32_t override = avc_bs_u(ctx, 1);
        if (override) {
            sh->num_ref_idx_l0_active_minus1 = (uint8_t)avc_bs_ue(ctx);
            if (is_b) {
                sh->num_ref_idx_l1_active_minus1 = (uint8_t)avc_bs_ue(ctx);
            }
        } else {
            sh->num_ref_idx_l0_active_minus1 = p->num_ref_idx_l0_default_active_minus1;
            sh->num_ref_idx_l1_active_minus1 = p->num_ref_idx_l1_default_active_minus1;
        }
    }

    /* Reference picture list reordering */
    if (!is_i) {
        sh->rplr_l0_flag = (uint8_t)avc_bs_u(ctx, 1);
        if (sh->rplr_l0_flag) {
            for (int n = 0; n < 16 && !ctx->error; n++) {
                uint32_t idc = avc_bs_ue(ctx);
                sh->rplr_l0[n].idc = (uint8_t)idc;
                if (idc == 3u) break;
                sh->rplr_l0[n].val = avc_bs_ue(ctx);
            }
        }
    }
    if (is_b) {
        sh->rplr_l1_flag = (uint8_t)avc_bs_u(ctx, 1);
        if (sh->rplr_l1_flag) {
            for (int n = 0; n < 16 && !ctx->error; n++) {
                uint32_t idc = avc_bs_ue(ctx);
                sh->rplr_l1[n].idc = (uint8_t)idc;
                if (idc == 3u) break;
                sh->rplr_l1[n].val = avc_bs_ue(ctx);
            }
        }
    }

    /* Prediction weight table */
    if ((p->weighted_pred_flag && is_p) || (p->weighted_bipred_idc == 1 && is_b)) {
        sh->luma_log2_weight_denom   = (uint8_t)avc_bs_ue(ctx);
        sh->chroma_log2_weight_denom = (uint8_t)avc_bs_ue(ctx);
        parse_pred_weight_list(ctx, 0, sh->num_ref_idx_l0_active_minus1);
        if (is_b) {
            parse_pred_weight_list(ctx, 1, sh->num_ref_idx_l1_active_minus1);
        } else {
            for (int i = 0; i < 32; i++) {
                sh->w_luma_l1[i]   = 1u;
                sh->w_chroma_l1[i] = 0x00010001u;
            }
        }
    }

    /* Decoded reference picture marking */
    if (sh->nal_ref_idc != 0) {
        if (sh->nal_unit_type == 5u) {
            sh->no_output_of_prior_pics_flag = (uint8_t)avc_bs_u(ctx, 1);
            sh->long_term_reference_flag     = (uint8_t)avc_bs_u(ctx, 1);
        } else {
            sh->adaptive_ref_pic_marking_mode_flag = (uint8_t)avc_bs_u(ctx, 1);
            if (sh->adaptive_ref_pic_marking_mode_flag) {
                for (int n = 0; n < 16 && !ctx->error; n++) {
                    uint32_t op = avc_bs_ue(ctx);
                    sh->mmco[n].op = (uint8_t)op;
                    if (op == 0) break;
                    if (op == 1 || op == 3) sh->mmco[n].arg1 = avc_bs_ue(ctx);
                    if (op == 2)            sh->mmco[n].arg1 = avc_bs_ue(ctx);
                    if (op == 3)            sh->mmco[n].arg2 = avc_bs_ue(ctx);
                    if (op == 4 || op == 6) sh->mmco[n].arg1 = avc_bs_ue(ctx);
                }
            }
        }
    }

    if (p->entropy_coding_mode_flag && !is_i) {
        sh->cabac_init_idc = (uint8_t)avc_bs_ue(ctx);
    }
    sh->slice_qp_delta = (int8_t)avc_bs_se(ctx);
    if (sh->raw_slice_type == 3u || sh->raw_slice_type == 8u) {
        (void)avc_bs_u(ctx, 1); /* sp_for_switch_flag */
    }
    if (sh->raw_slice_type == 3u || sh->raw_slice_type == 4u ||
        sh->raw_slice_type == 8u || sh->raw_slice_type == 9u) {
        (void)avc_bs_se(ctx); /* slice_qs_delta */
    }

    if (p->deblocking_filter_control_present_flag) {
        sh->disable_deblocking_filter_idc = (uint8_t)avc_bs_ue(ctx);
        if (sh->disable_deblocking_filter_idc != 1u) {
            sh->slice_alpha_c0_offset_div2 = (int8_t)avc_bs_se(ctx);
            sh->slice_beta_offset_div2     = (int8_t)avc_bs_se(ctx);
        }
    }
    avc_bs_header_end();

    int32_t qp = 26 + (int32_t)p->pic_init_qp_minus26 + (int32_t)sh->slice_qp_delta;
    if (ctx->error != 0 || qp < 0 || qp > 51 ||
        sh->disable_deblocking_filter_idc > 2u ||
        sh->num_ref_idx_l0_active_minus1 >= 8u ||
        sh->num_ref_idx_l1_active_minus1 >= 8u ||
        sh->slice_alpha_c0_offset_div2 < -6 || sh->slice_alpha_c0_offset_div2 > 6 ||
        sh->slice_beta_offset_div2 < -6 || sh->slice_beta_offset_div2 > 6) {
        avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
        return -1;
    }
    return 0;
}

int avc_parse_sei_skip(OpenAvcCtx *ctx)
{
    /* Hardware start-code search (0x0350=0) skips straight to the next NAL */
    (void)ctx;
    return 0;
}
