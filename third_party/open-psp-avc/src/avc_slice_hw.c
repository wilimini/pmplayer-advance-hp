#include "open_avc.h"
#include "avc_asic.h"
#include "avc_internal.h"

/*
 * Full hardware H.264 slice decoder & pipelined MB loop (Banks 0x03xx, 0x04xx, 0x05xx).
 *
 * Supports Baseline & Main Profile progressive frames:
 *   - CABAC (0x0350=2) and CAVLC (0x0350=3)
 *   - I, P, and B slices (I_4x4, I_16x16, I_PCM, P_SKIP, P_16x16..P_8x8, B_SKIP/Direct/Bi)
 *   - Hardware Intra4x4 predictor (0x0580..0x058f)
 *   - Hardware MV predictor (0x0500..0x0551)
 *   - Explicit & Implicit Weighted Prediction (0x043f, 0x044a..0x047c)
 *   - In-loop Hardware Deblocking (0x0402, 0x0433, 0x0480, 0x0481, 0x0482)
 */

/* I-slice mb_type (0..25) -> low byte: 0=I_4x4, 4=I_16x16; high byte: I_16x16 pred mode (0..3) */
static const uint16_t k_intra_mb_tbl[26] = {
    0x0000, /* 0: I_4x4 */
    0x0004, 0x0104, 0x0204, 0x0304, /* 1..4:   I_16x16_{0..3}_0_0 */
    0x0004, 0x0104, 0x0204, 0x0304, /* 5..8:   I_16x16_{0..3}_1_0 */
    0x0004, 0x0104, 0x0204, 0x0304, /* 9..12:  I_16x16_{0..3}_2_0 */
    0x0004, 0x0104, 0x0204, 0x0304, /* 13..16: I_16x16_{0..3}_0_1 */
    0x0004, 0x0104, 0x0204, 0x0304, /* 17..20: I_16x16_{0..3}_1_1 */
    0x0004, 0x0104, 0x0204, 0x0304, /* 21..24: I_16x16_{0..3}_2_1 */
    0x0000  /* 25: I_PCM */
};

/* Partition mode per mb_type: 0=16x16, 1=16x8, 2=8x16, 3=8x8 */
static const uint8_t k_p_part_tbl[24] = {
    0, 1, 2, 3, 3, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};
static const uint8_t k_b_part_tbl[24] = {
    0, 0, 0, 0,             /* 0: Direct, 1..3: 16x16 */
    1, 2, 1, 2, 1, 2, 1, 2, /* 4..11:  16x8 / 8x16 */
    1, 2, 1, 2, 1, 2, 1, 2, /* 12..19: 16x8 / 8x16 */
    1, 2,                   /* 20..21: 16x8 / 8x16 */
    3, 0                    /* 22: B_8x8 */
};

/* 1 if B mb_type is 16x8 (quadrants 0&1 share dir, 2&3 share dir) */
static const uint8_t k_b_is_16x8[24] = {
    0, 0, 0, 0,
    1, 0, 1, 0, 1, 0, 1, 0,
    1, 0, 1, 0, 1, 0, 1, 0,
    1, 0, 0, 0
};

/* Colocated 4x4 block indices for direct_8x8_inference_flag=1 */
static const uint8_t k_col_blk_tbl[4] = { 0, 2, 5, 7 };

static inline void wait_reg_0300(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0300) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_MB_HDR_READY);
}
static inline void wait_reg_0301(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0301) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_MB_HDR_DONE);
}
static inline void wait_reg_0330(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0330) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_CABAC_RES_READY);
}
static inline void wait_reg_0331(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0331) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_CABAC_RES_DONE);
}
static inline void wait_reg_033e(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x033e) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_CAVLC_RES_READY);
}
static inline void wait_reg_0400(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0400) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_RECON_READY);
}
static inline void wait_reg_0500(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0500) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_MVPRED_READY);
}
static inline void wait_reg_0502(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0502) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_MVPRED_DONE);
}
static inline void wait_reg_0580(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0580) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_INTRA_PRED_READY);
}
static inline void wait_reg_0581(OpenAvcCtx *ctx) {
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) { if (AVC_RD(0x0581) & 1u) return; }
    avc_set_error(ctx, AVC_ERR_INTRA_PRED_DONE);
}

static inline uint32_t cavlc_nb_class(uint32_t info)
{
    if (info & 0x100u) return 0u; /* unavailable */
    uint32_t idx = ((info >> 9) & 1u) | (((info >> 17) & 1u) << 1);
    return (0x3231u >> (idx << 2)) & 3u;
}

static void clear_mv_ctx(AvcMbRec *m)
{
    for (int i = 0; i < 4; i++) {
        m->mv_l0[i] = 0x4000u;
        m->mv_l1[i] = 0x4000u;
    }
}

static void clear_cabac_ctx(AvcMbRec *m)
{
    for (int i = 0; i < 8; i++) {
        m->cabac_ctx[i] = 0;
    }
}

static void linebuf_init_pic(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    uint32_t cnt = st->ring_stride;
    for (uint32_t i = 0; i < cnt; i++) {
        avc_memzero(&ctx->mb_ring[i], sizeof(AvcMbRec));
        ctx->mb_ring[i].info = 0x100u; /* unavailable */
        ctx->mb_ring[i].intra_modes = 0x2222u;
        clear_mv_ctx(&ctx->mb_ring[i]);
    }
    for (int i = 0; i < 2; i++) {
        avc_memzero(&ctx->mb_left[i], sizeof(AvcMbRec));
        ctx->mb_left[i].info = 0x100u;
        ctx->mb_left[i].intra_modes = 0x2222u;
        clear_mv_ctx(&ctx->mb_left[i]);
    }
    avc_memzero(&ctx->mb_dummy, sizeof(AvcMbRec));
    ctx->mb_dummy.info = 0x100u;
    ctx->mb_dummy.intra_modes = 0x2222u;
    clear_mv_ctx(&ctx->mb_dummy);

    st->ring_idx     = 0;
    st->hdr_cur      = &ctx->mb_ring[0];
    st->hdr_nb_l     = &ctx->mb_dummy;
    st->hdr_nb_t     = &ctx->mb_dummy;
    st->hdr_prev     = &ctx->mb_dummy;
    st->hdr_left_src = &ctx->mb_dummy;
    st->hdr_left_dst = &ctx->mb_left[1];

    st->rec_cur      = &ctx->mb_ring[0];
    st->rec_nb_l     = &ctx->mb_dummy;
    st->rec_nb_t     = &ctx->mb_dummy;
    st->rec_nb_tr    = &ctx->mb_dummy;
    st->rec_nb_tl    = &ctx->mb_dummy;
    st->rec_left_src = &ctx->mb_dummy;
    st->rec_left_dst = &ctx->mb_left[1];
}

/*
 * Reset slice prediction context while preserving QP, intra/PCM flags, CBF and MVs
 * for cross-slice in-loop deblocking (matches me_t2img.img 0x8836b160..0x8836b2a0).
 */
static void linebuf_reset_rec(AvcMbRec *m)
{
    m->info        = ((m->info | 0x100u) & 0xfc030102u);
    m->sub_mb_type = 0;
    m->intra_modes = 0;
    m->word2       = 0;
    clear_cabac_ctx(m);
}

static void linebuf_reset_slice(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    uint32_t cnt = st->ring_stride;
    for (uint32_t i = 0; i < cnt; i++) {
        linebuf_reset_rec(&ctx->mb_ring[i]);
    }
    linebuf_reset_rec(&ctx->mb_left[0]);
    linebuf_reset_rec(&ctx->mb_left[1]);
    linebuf_reset_rec(&ctx->mb_dummy);
}

static void mb_header_begin(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    wait_reg_0300(ctx);
    if (!st->is_cabac) {
        AVC_WR(0x032f, 1u);
        return;
    }

    AVC_WR(0x0302, st->hdr_cnt);

    AvcMbRec *l = st->hdr_nb_l;
    AvcMbRec *t = st->hdr_nb_t;
    AvcMbRec *p = st->hdr_prev;
    uint32_t wl = l->info, wt = t->info, wp = p->info;

    AVC_WR(0x0304, wl & 1u);
    AVC_WR(0x0305, wt & 1u);

    AVC_WR(0x0306, (wl >> 8) & 1u);
    AVC_WR(0x0307, (wl >> 9) & 1u);
    AVC_WR(0x0308, (wl >> 2) & 0x3fu);
    AVC_WR(0x0309, (wl >> 10) & 0x3fu);
    AVC_WR(0x030a, (wl >> 24) & 3u);
    AVC_WR(0x030b, l->sub_mb_type);
    AVC_WR(0x030c, l->word2);

    AVC_WR(0x030d, (wt >> 8) & 1u);
    AVC_WR(0x030e, (wt >> 9) & 1u);
    AVC_WR(0x030f, (wt >> 2) & 0x3fu);
    AVC_WR(0x0310, (wt >> 10) & 0x3fu);
    AVC_WR(0x0311, (wt >> 24) & 3u);
    AVC_WR(0x0312, t->sub_mb_type);
    AVC_WR(0x0313, t->word2);

    AVC_WR(0x0314, (wp >> 8) & 1u);
    AVC_WR(0x0315, (wp >> 9) & 1u);
    AVC_WR(0x0316, (wp >> 2) & 0x3fu);
    AVC_WR(0x0317, (wp >> 10) & 0x3fu);
    AVC_WR(0x0318, (uint32_t)(((int32_t)(wp << 8)) >> 26));

    AvcMbRec *lc = st->hdr_left_src;
    for (int i = 0; i < 8; i++) AVC_WR(0x0326, lc->cabac_ctx[i]);
    for (int i = 0; i < 8; i++) AVC_WR(0x0326, t->cabac_ctx[i]);

    AVC_WR0(0x032f);
}

static void mb_residual_begin(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    if (!st->is_cabac) {
        wait_reg_033e(ctx);
        AVC_WR(0x0304, st->hdr_nb_l->info & 1u);
        AVC_WR(0x0305, st->hdr_nb_t->info & 1u);
        AVC_WR(0x0341, st->hdr_left_src->cabac_ctx[0]);
        AVC_WR(0x0342, st->hdr_nb_t->cabac_ctx[0]);
        uint32_t flags = cavlc_nb_class(st->hdr_nb_l->info) |
                         (cavlc_nb_class(st->hdr_nb_t->info) << 2);
        AVC_WR(0x0340, flags);
        AVC_WR0(0x034f);
    } else {
        wait_reg_0330(ctx);
        AVC_WR(0x0330, st->hdr_nb_l->cbf0);
        AVC_WR(0x0331, st->hdr_nb_l->cbf1);
        AVC_WR(0x0332, st->hdr_nb_t->cbf0);
        AVC_WR(0x0333, st->hdr_nb_t->cbf1);
        AVC_WR0(0x033f);
    }
}

static uint32_t mb_header_read(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    AvcMbRec *cur = st->hdr_cur;
    wait_reg_0301(ctx);
    uint32_t r302 = AVC_RD(0x0302);
    uint32_t skip = r302 & 1u;

    cur->info = (cur->info & 0xfffffcfcu) | (skip << 9);

    if (!skip) {
        st->intra_prev0 = AVC_RD(0x0307);
        st->intra_prev1 = AVC_RD(0x0308);
        uint32_t r303 = AVC_RD(0x0303);
        uint32_t r304 = AVC_RD(0x0304);
        uint32_t r305 = AVC_RD(0x0305);
        uint32_t r309 = AVC_RD(0x0309);
        uint32_t r30a = AVC_RD(0x030a);
        cur->word2 = AVC_RD(0x030b);
        cur->info = (cur->info & 0xfc030303u) |
                    ((r303 & 0x3fu) << 2) |
                    ((r304 & 0x3fu) << 10) |
                    ((r305 & 0x3fu) << 18) |
                    ((r309 & 3u) << 24);
        cur->sub_mb_type = (uint16_t)r30a;

        if (st->is_cabac) {
            AvcMbRec *lc = st->hdr_left_dst;
            lc->cabac_ctx[0]  = AVC_RD(0x0311);
            lc->cabac_ctx[1]  = AVC_RD(0x0313);
            lc->cabac_ctx[2]  = AVC_RD(0x0319);
            uint32_t v        = AVC_RD(0x031b);
            lc->cabac_ctx[3]  = v;
            cur->cabac_ctx[3] = v;
            cur->cabac_ctx[0] = AVC_RD(0x0316);
            cur->cabac_ctx[1] = AVC_RD(0x0317);
            cur->cabac_ctx[2] = AVC_RD(0x031a);

            lc->cabac_ctx[4]  = AVC_RD(0x0321);
            lc->cabac_ctx[5]  = AVC_RD(0x0323);
            lc->cabac_ctx[6]  = AVC_RD(0x0329);
            v                 = AVC_RD(0x032b);
            lc->cabac_ctx[7]  = v;
            cur->cabac_ctx[7] = v;
            cur->cabac_ctx[4] = AVC_RD(0x0326);
            cur->cabac_ctx[5] = AVC_RD(0x0327);
            cur->cabac_ctx[6] = AVC_RD(0x032a);
        }
    } else {
        clear_cabac_ctx(st->hdr_left_dst);
        clear_cabac_ctx(cur);
        cur->info &= 0xfc030303u;
        cur->word2 = 0;
        cur->sub_mb_type = 0;
    }

    (void)AVC_RD(0x032f); /* dequeue */
    return skip;
}

static void rotate_hdr_ptrs(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    uint32_t stride = st->ring_stride;
    uint32_t prev = st->ring_idx;
    uint32_t cur  = (prev + 1u == stride) ? 0u : (prev + 1u);
    uint32_t top  = (cur + 2u >= stride) ? (cur + 2u - stride) : (cur + 2u);
    st->ring_idx = cur;

    uint32_t x = st->hdr_x;
    st->hdr_prev     = &ctx->mb_ring[prev];
    st->hdr_nb_l     = (x == 0) ? &ctx->mb_dummy : st->hdr_prev;
    st->hdr_nb_t     = (st->hdr_y == 0) ? &ctx->mb_dummy : &ctx->mb_ring[top];
    st->hdr_left_src = (x == 0) ? &ctx->mb_dummy : &ctx->mb_left[x & 1u];
    st->hdr_left_dst = &ctx->mb_left[(x & 1u) ? 0 : 1];
    st->hdr_cur      = &ctx->mb_ring[cur];
}

static void rotate_recon_ptrs(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    uint32_t stride = st->ring_stride;
    uint32_t idx = st->ring_idx;
    uint32_t tl = (idx + 1u >= stride) ? (idx + 1u - stride) : (idx + 1u);
    uint32_t tr = (idx + 3u >= stride) ? (idx + 3u - stride) : (idx + 3u);
    uint32_t x = st->recon_x;
    uint32_t y = st->recon_y;

    st->rec_nb_tl    = (y == 0 || x == 0) ? &ctx->mb_dummy : &ctx->mb_ring[tl];
    st->rec_nb_tr    = (y == 0 || x == (uint32_t)st->mb_w - 1u) ? &ctx->mb_dummy : &ctx->mb_ring[tr];
    st->rec_left_dst = st->hdr_left_dst;
    st->rec_cur      = st->hdr_cur;
    st->rec_nb_l     = st->hdr_nb_l;
    st->rec_nb_t     = st->hdr_nb_t;
    st->rec_left_src = st->hdr_left_src;
}

static void write_mb_info_regs(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    wait_reg_0400(ctx);
    AvcMbRec *cur = st->rec_cur;

    int32_t qp = (int32_t)st->cur_qp + (((int32_t)(cur->info << 8)) >> 26);
    if (qp < 0) qp += 52;
    else if (qp >= 52) qp -= 52;
    st->cur_qp = (uint8_t)qp;
    cur->info = (cur->info & 0x03ffffffu) | ((uint32_t)qp << 26);

    uint32_t lw = st->rec_nb_l->info;
    uint32_t tw = st->rec_nb_t->info;
    uint32_t r433 = ((uint32_t)qp & 0x3fu) | ((lw >> 26) << 6) | ((tw >> 26) << 18);
    uint32_t r480 = ((lw >> 16) & 1u) | (((lw >> 17) & 1u) << 4) |
                    (((tw >> 16) & 1u) << 2) | (((tw >> 17) & 1u) << 6);

    AVC_WR(0x0433, r433);
    AVC_WR(0x0480, r480);
    AVC_WR(0x0430, (st->edge_flags & 0xffff0000u) | ((uint32_t)(st->recon_y & 0xffu) << 8) | (st->recon_x & 0xffu));
    AVC_WR(0x0432, (cur->info >> 10) & 0x3fu);
    AVC_WR0(0x0434); /* progressive */
}

static void write_chroma_pred(AvcSliceRunState *st, uint32_t avail_l, uint32_t avail_t)
{
    uint32_t mode = (st->rec_cur->info >> 24) & 3u;
    if (mode == 0u) {
        mode = (avail_l ? 0x30u : 0u) | (avail_t ? 0x0cu : 0u);
    }
    AVC_WR(0x0438, mode);
}

static uint32_t intra_nb_avail(AvcSliceRunState *st, const AvcMbRec *nb)
{
    if (nb->info & 0x100u) return 0u;
    return st->constrained_intra ? ((nb->info >> 16) & 1u) : 1u;
}

static void load_col_mv_scaled(const uint32_t *col_mv, uint32_t idx,
                               uint32_t is_lt, int32_t dsf,
                               uint32_t *out_l0, uint32_t *out_l1)
{
    uint32_t raw = col_mv[idx];
    int32_t y_sh = (int32_t)((raw & 0xffff3fffu) << 4);
    uint32_t l0 = 0, l1 = 0;
    if (y_sh != 0) {
        int32_t vy = y_sh >> 20;
        int32_t vx = ((int32_t)(raw << 18)) >> 18;
        l0 = (raw & 0xf0003fffu) | (((uint32_t)vy & 0xfffu) << 16);
        if (!is_lt) {
            int32_t sx = (dsf * vx + 128) >> 8;
            int32_t sy = (dsf * vy + 128) >> 8;
            l0 = ((uint32_t)sx & 0x3fffu) | (((uint32_t)sy & 0xfffu) << 16);
            l1 = ((uint32_t)(sx - vx) & 0x3fffu) | (((uint32_t)(sy - vy) & 0xfffu) << 16);
        }
    }
    *out_l0 = l0;
    *out_l1 = l1;
}

static void mb_mv_and_mc_setup(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    AvcMbRec *cur = st->rec_cur;
    uint32_t mb_type = (cur->info >> 2) & 0x3fu;
    uint32_t stype   = st->slice_type;
    uint32_t intra_thresh = (stype == AVC_SLICE_I) ? 0u : ((stype == AVC_SLICE_P) ? 5u : 23u);
    uint32_t is_intra = (mb_type >= intra_thresh) ? 1u : 0u;

    cur->info = (cur->info & 0xfffcffffu) | (is_intra << 16);
    uint16_t sub_type = cur->sub_mb_type;
    uint32_t r431 = 0;
    uint16_t intra_tbl_val = 0;

    if (cur->info & 0x200u) {
        /* Skipped MB */
        r431 = 1u;
    } else if (!is_intra) {
        uint8_t part = (stype == AVC_SLICE_P) ? k_p_part_tbl[mb_type] : k_b_part_tbl[mb_type];
        r431 = (uint32_t)part << 4;
    } else {
        uint32_t iidx = mb_type - intra_thresh;
        if (iidx > 25u) iidx = 0;
        intra_tbl_val = k_intra_mb_tbl[iidx];
        /* Low byte only (0x0431 = 0x02 for I_4x4/I_PCM, 0x06 for all I_16x16 modes) */
        r431 = (uint32_t)(intra_tbl_val & 0xffu) | 2u;
        if (iidx == 25u) {
            r431 |= 0x10000u; /* I_PCM */
            cur->info |= 0x20000u;
        }
    }

    /* Multi-slice boundary edge flags (matches me_t2img.img 0x8836c850..0x8836c8b8) */
    if (st->is_multi_slice) {
        if (st->rec_nb_l->info & 0x100u) {
            st->edge_flags |= 0x00400000u;
        } else {
            st->edge_flags &= ~0x00400000u;
        }
        if (st->rec_nb_t->info & 0x100u) {
            st->edge_flags    |= 0x00800000u;
            st->mv_edge_flags |= 0x00110000u;
        } else {
            st->edge_flags    &= ~0x00800000u;
            st->mv_edge_flags &= 0xffeeffffu;
        }
    }

    if (is_intra) {
        clear_mv_ctx(cur);
        clear_mv_ctx(st->rec_left_dst);
        if (ctx->has_col_buf && ctx->dpb[ctx->cur_slot].col_info) {
            uint32_t *ci = ctx->dpb[ctx->cur_slot].col_info + st->recon_cnt * 2u;
            ci[0] = 0;
            ci[1] = 0x00100000u; /* intra flag */
        }

        write_mb_info_regs(ctx, st);
        uint32_t av_l  = intra_nb_avail(st, st->rec_nb_l);
        uint32_t av_t  = intra_nb_avail(st, st->rec_nb_t);

        if ((intra_tbl_val & 0xffu) == 0u) {
            /* I_4x4 (or I_PCM) */
            uint32_t av_tr = intra_nb_avail(st, st->rec_nb_tr);
            wait_reg_0580(ctx);
            AVC_WR(0x0580, st->rec_left_src->intra_modes);
            AVC_WR(0x0581, st->rec_nb_t->intra_modes);
            AVC_WR(0x0582, st->intra_prev0);
            AVC_WR(0x0583, st->intra_prev1);
            AVC_WR(0x0584, (av_l << 9) | (av_tr << 6) | (av_t << 1) | av_l);
            AVC_WR0(0x0585);
            write_chroma_pred(st, av_l, av_t);
            wait_reg_0581(ctx);
            uint32_t r584 = AVC_RD(0x0584);
            uint32_t r585 = AVC_RD(0x0585);
            uint32_t r582 = AVC_RD(0x0582);
            uint32_t r583 = AVC_RD(0x0583);
            (void)AVC_RD(0x058f);
            AVC_WR(0x0436, r582);
            AVC_WR(0x0437, r583);
            st->rec_left_dst->intra_modes = (uint16_t)r584;
            cur->intra_modes              = (uint16_t)r585;
        } else {
            /* I_16x16 */
            uint32_t i16 = (intra_tbl_val >> 8) & 3u;
            st->rec_left_dst->intra_modes = 0x2222u;
            cur->intra_modes              = 0x2222u;
            if (i16 == 2u) {
                i16 = (0x2456u >> (((av_t & 5u) | (av_l << 1)) << 2)) & 0xfu;
            }
            AVC_WR(0x0436, i16);
            AVC_WR0(0x0437);
            write_chroma_pred(st, av_l, av_t);
        }

        wait_reg_0500(ctx);
        AVC_WR(0x054f, 1u);
        if (cur->info & 0x20000u) {
            st->rec_left_dst->intra_modes = 0x2222u;
            cur->intra_modes              = 0x2222u;
        }
        AVC_WR(0x0431, r431);
        return;
    }

    /* Inter MB path */
    st->rec_left_dst->intra_modes = 0x2222u;
    cur->intra_modes              = 0x2222u;
    wait_reg_0500(ctx);

    int is_dir = 0;
    if (stype == AVC_SLICE_B) {
        if (mb_type == 0u) is_dir = 1;
        else if (mb_type == 22u && (!(sub_type & 0xfu) || !(sub_type & 0xf0u) ||
                                    !(sub_type & 0xf00u) || !(sub_type & 0xf000u)))
            is_dir = 1;
    }

    uint32_t dir_mask = 0;
    uint16_t zero_mv_mask = 0;

    if (is_dir && st->col_info && st->col_mv) {
        uint32_t cidx = st->recon_cnt;
        if (!ctx->sh.direct_spatial_mv_pred_flag) {
            /* Temporal direct */
            const uint32_t *cp = st->col_info + cidx * 2u;
            for (uint32_t q = 0; q < 4u; q++) {
                if ((sub_type >> (q * 4u)) & 0xfu) continue;
                uint32_t l0_v[4] = {0,0,0,0}, l1_v[4] = {0,0,0,0};
                if ((cp[1] & 0x00100000u) == 0u) {
                    uint32_t ri = (cp[0] >> (q * 8u)) & 0x3fu;
                    uint32_t hw_r = (uint32_t)ctx->hw_ref_map[ri & 7u];
                    if (hw_r > 7u) hw_r = 0;
                    uint32_t rbits = ((hw_r & 1u) << 15) | ((hw_r & 0x1eu) << 27);
                    uint16_t dsf_w = ctx->dist_scale[hw_r];
                    uint32_t is_lt = dsf_w & 0x8000u;
                    int32_t  dsf   = ((int32_t)((uint32_t)dsf_w << 17)) >> 17;
                    if (ctx->sps.direct_8x8_inference_flag) {
                        uint32_t a0, a1;
                        load_col_mv_scaled(st->col_mv, cidx * 8u + k_col_blk_tbl[q], is_lt, dsf, &a0, &a1);
                        l0_v[0] = l0_v[1] = l0_v[2] = l0_v[3] = a0 | rbits;
                        l1_v[0] = l1_v[1] = l1_v[2] = l1_v[3] = a1;
                    } else {
                        for (uint32_t k = 0; k < 4u; k++) {
                            uint32_t a0, a1;
                            load_col_mv_scaled(st->col_mv, cidx * 16u + q * 4u + k, is_lt, dsf, &a0, &a1);
                            l0_v[k] = a0 | rbits;
                            l1_v[k] = a1;
                        }
                    }
                }
                for (uint32_t k = 0; k < 4u; k++) {
                    avc_wr_indexed(0x0524u + q * 4u + k, l0_v[k]);
                    avc_wr_indexed(0x0534u + q * 4u + k, l1_v[k]);
                }
                dir_mask |= (0x11u << q);
            }
        } else if (st->col_is_short_term) {
            /* Spatial direct zero-MV mask (matches me_t2img.img 0x8836d4c0..0x8836d504) */
            uint32_t m0 = st->col_info[cidx * 2u + 1u] & 0xffffu;
            if (ctx->sps.direct_8x8_inference_flag) {
                uint32_t v = (m0 & 0x33u) | ((m0 & 0xcc00u) >> 2);
                zero_mv_mask = (uint16_t)(v | (v << 2));
            } else {
                zero_mv_mask = (uint16_t)m0;
            }
        }
    }

    AVC_WR(0x0546, dir_mask);
    AVC_WR(0x0503, zero_mv_mask);
    AVC_WR0(0x0502);
    AVC_WR(0x0504, (mb_type & 0x1fu) | (((cur->info >> 9) & 1u) << 5));
    AVC_WR(0x0505, sub_type);
    AVC_WR(0x0506, st->mv_edge_flags);
    AVC_WR0(0x0507); /* progressive */

    /* Left neighbor MVs */
    AvcMbRec *lp  = st->rec_left_src;
    AvcMbRec *tp  = st->rec_nb_t;
    AvcMbRec *trp = st->rec_nb_tr;
    AvcMbRec *tlp = st->rec_nb_tl;
    for (int k = 0; k < 4; k++) {
        avc_wr_indexed(0x0508u + (uint32_t)k, lp->mv_l0[k]);
        avc_wr_indexed(0x0516u + (uint32_t)k, lp->mv_l1[k]);
        avc_wr_indexed(0x050cu + (uint32_t)k, 0x4000u);
        avc_wr_indexed(0x051au + (uint32_t)k, 0x4000u);
    }
    /* Top neighbor MVs */
    for (int k = 0; k < 4; k++) {
        avc_wr_indexed(0x0510u + (uint32_t)k, tp->mv_l0[k]);
        avc_wr_indexed(0x051eu + (uint32_t)k, tp->mv_l1[k]);
    }
    AVC_WR(0x0548, tp->ref_ctx);
    AVC_WR(0x0547, lp->ref_ctx);
    AVC_WR(0x0514, trp->mv_l0[0]);
    AVC_WR(0x0522, trp->mv_l1[0]);
    AVC_WR(0x0515, tlp->mv_l0[3]);
    AVC_WR(0x0523, tlp->mv_l1[3]);

    AVC_WR0(0x054f); /* trigger MV prediction */

    /* Overlap Bank 4 info regs with Bank 5 MV prediction */
    write_mb_info_regs(ctx, st);
    wait_reg_0502(ctx);

    uint32_t mv0[16], mv1[16];
    for (int k = 0; k < 16; k++) mv0[k] = avc_rd_indexed(0x0503u + (uint32_t)k);
    for (int k = 0; k < 4; k++) {
        uint32_t base = 0x0440u + (uint32_t)k * 0x10u;
        avc_wr_indexed(base + 2u, mv0[k * 4 + 0]);
        avc_wr_indexed(base + 4u, mv0[k * 4 + 1]);
        avc_wr_indexed(base + 6u, mv0[k * 4 + 2]);
        avc_wr_indexed(base + 8u, mv0[k * 4 + 3]);
    }
    AvcMbRec *lc = st->rec_left_dst;
    lc->mv_l0[0]  = mv0[5];  lc->mv_l0[1]  = mv0[7];
    lc->mv_l0[2]  = mv0[13]; lc->mv_l0[3]  = mv0[15];
    cur->mv_l0[0] = mv0[10]; cur->mv_l0[1] = mv0[11];
    cur->mv_l0[2] = mv0[14]; cur->mv_l0[3] = mv0[15];

    if (ctx->has_col_buf && stype == AVC_SLICE_P && ctx->dpb[ctx->cur_slot].col_mv) {
        uint32_t *dst = ctx->dpb[ctx->cur_slot].col_mv +
                        st->recon_cnt * (ctx->sps.direct_8x8_inference_flag ? 8u : 16u);
        if (!ctx->sps.direct_8x8_inference_flag) {
            for (int k = 0; k < 16; k++) dst[k] = mv0[k];
        } else {
            dst[0] = mv0[0];  dst[1] = mv0[2];  dst[2] = mv0[5];  dst[3] = mv0[7];
            dst[4] = mv0[8];  dst[5] = mv0[10]; dst[6] = mv0[13]; dst[7] = mv0[15];
        }
    }

    for (int k = 0; k < 16; k++) mv1[k] = avc_rd_indexed(0x0513u + (uint32_t)k);
    for (int k = 0; k < 4; k++) {
        uint32_t base = 0x0440u + (uint32_t)k * 0x10u;
        avc_wr_indexed(base + 3u, mv1[k * 4 + 0]);
        avc_wr_indexed(base + 5u, mv1[k * 4 + 1]);
        avc_wr_indexed(base + 7u, mv1[k * 4 + 2]);
        avc_wr_indexed(base + 9u, mv1[k * 4 + 3]);
    }
    lc->mv_l1[0]  = mv1[5];  lc->mv_l1[1]  = mv1[7];
    lc->mv_l1[2]  = mv1[13]; lc->mv_l1[3]  = mv1[15];
    cur->mv_l1[0] = mv1[10]; cur->mv_l1[1] = mv1[11];
    cur->mv_l1[2] = mv1[14]; cur->mv_l1[3] = mv1[15];

    AVC_WR(0x0482, AVC_RD(0x0523));
    uint8_t  dir_b = (uint8_t)AVC_RD(0x0529);
    uint32_t r528  = AVC_RD(0x0528);
    uint32_t r530  = AVC_RD(0x0530);
    uint32_t r531  = AVC_RD(0x0531);
    uint32_t r535  = AVC_RD(0x0535);
    uint32_t r536  = AVC_RD(0x0536);

    if (!is_dir) {
        r431 = (r431 & 0xffff00ffu) | ((r528 & 0xff00u));
    } else {
        if (!ctx->sh.direct_spatial_mv_pred_flag) {
            dir_b = (uint8_t)AVC_RD(0x052b);
            r528  = AVC_RD(0x052a);
        }
        r431 = (mb_type == 0u)
            ? ((r431 & 0xffff000fu) | (r528 & 0xfff0u))
            : ((r431 & 0xffff00ffu) | (r528 & 0xff00u));
    }
    AVC_WR(0x0440, r530);
    AVC_WR(0x0450, r531);
    AVC_WR(0x0441, dir_b);
    lc->ref_ctx  = AVC_RD(0x0532);
    cur->ref_ctx = AVC_RD(0x0533);

    if (ctx->has_col_buf && stype == AVC_SLICE_P && ctx->dpb[ctx->cur_slot].col_info) {
        uint32_t r534 = AVC_RD(0x0534);
        uint32_t r524 = AVC_RD(0x0524);
        uint16_t zm = (uint16_t)r524;
        if (ctx->sps.direct_8x8_inference_flag) {
            zm = (uint16_t)((r524 & 0x505u) | ((r524 & 0x505u) << 1) |
                            (r524 & 0xa0a0u) | ((r524 & 0xa0a0u) >> 1));
        }
        uint32_t *ci = ctx->dpb[ctx->cur_slot].col_info + st->recon_cnt * 2u;
        ci[0] = r534;
        ci[1] = (uint32_t)zm | ((uint32_t)(k_p_part_tbl[mb_type] & 3u) << 22) | ((r431 >> 8) << 24);
    }
    (void)AVC_RD(0x052f); /* dequeue MV predictor */

    /* Weighted prediction */
    const AvcPps *pps = &ctx->pps;
    const AvcSliceHdr *sh = &ctx->sh;
    if ((pps->weighted_bipred_idc == 1u && stype == AVC_SLICE_B) ||
        (pps->weighted_pred_flag == 1u  && stype == AVC_SLICE_P)) {
        uint32_t idx0[4] = { r535 & 0x1fu, (r535 >> 10) & 0x1fu, r536 & 0x1fu, (r536 >> 10) & 0x1fu };
        uint32_t idx1[4] = { (r535 >> 5) & 0x1fu, (r535 >> 15) & 0x1fu, (r536 >> 5) & 0x1fu, (r536 >> 15) & 0x1fu };
        AVC_WR(0x043f, 7u);
        for (int k = 0; k < 4; k++) {
            uint32_t base = 0x0440u + (uint32_t)k * 0x10u;
            avc_wr_indexed(base + 10u, (sh->w_luma_l1[idx1[k]] << 16) | sh->w_luma_l0[idx0[k]]);
            avc_wr_indexed(base + 11u, sh->w_chroma_l0[idx0[k]]);
            avc_wr_indexed(base + 12u, sh->w_chroma_l1[idx1[k]]);
        }
    } else {
        uint32_t w[4] = { 0x101u, 0x101u, 0x101u, 0x101u };
        AVC_WR(0x043f, 3u);
        if (pps->weighted_bipred_idc == 2u && stype == AVC_SLICE_B) {
            int b0 = ((dir_b & 3u) == 3u);
            int b1, b2, b3;
            if (k_b_is_16x8[mb_type]) {
                b1 = b0;
                b2 = ((dir_b & 0x0cu) == 0x0cu);
                b3 = b2;
            } else {
                b1 = ((dir_b & 0x0cu) == 0x0cu);
                b2 = ((dir_b & 0x30u) == 0x30u);
                b3 = ((dir_b & 0xc0u) == 0xc0u);
            }
            if (b0) w[0] = ctx->implicit_w[(r535 & 7u) | (((r535 >> 5) & 7u) << 3)];
            if (b1) w[1] = ctx->implicit_w[((r535 >> 10) & 7u) | (((r535 >> 15) & 7u) << 3)];
            if (b2) w[2] = ctx->implicit_w[(r536 & 7u) | (((r536 >> 5) & 7u) << 3)];
            if (b3) w[3] = ctx->implicit_w[((r536 >> 10) & 7u) | (((r536 >> 15) & 7u) << 3)];
        }
        for (int k = 0; k < 4; k++) {
            uint32_t base = 0x0440u + (uint32_t)k * 0x10u;
            avc_wr_indexed(base + 10u, w[k]);
            avc_wr_indexed(base + 11u, w[k]);
            avc_wr_indexed(base + 12u, w[k]);
        }
    }

    AVC_WR(0x0431, r431);
}

static int mb_issue_recon(OpenAvcCtx *ctx, AvcSliceRunState *st)
{
    AvcMbRec *cur = st->rec_cur;
    uint32_t cbf = ((st->rec_nb_l->cbf1 & 0xfu) << 16) |
                   ((st->rec_nb_t->cbf1 & 0xf0000000u) >> 4);

    wait_reg_0331(ctx);
    uint32_t r332 = AVC_RD(0x0332);
    uint32_t r333 = AVC_RD(0x0333);
    int      eos  = (int)AVC_RD(0x0336);
    if (AVC_RD(0x0337) != 0u) {
        avc_set_error(ctx, AVC_ERR_RESIDUAL_ERR);
    }
    uint32_t nz0 = AVC_RD(0x0338);
    uint32_t nz1 = AVC_RD(0x0339);
    (void)AVC_RD(0x033f); /* dequeue residual */

    cbf |= (r333 & 0xffffu);
    cur->cbf0 = r332;
    cur->cbf1 = r333;

    AVC_WR(0x0481, cbf);
    AVC_WR(0x04ff, 1u); /* start MB reconstruction */

    if (!st->is_cabac) {
        st->rec_left_dst->cabac_ctx[0] = nz0;
        cur->cabac_ctx[0]              = nz1;
    }
    return eos;
}

static void advance_recon_pos(AvcSliceRunState *st)
{
    uint32_t x = st->hdr_x;
    uint32_t y = st->hdr_y;
    st->recon_x = (uint16_t)x;
    st->recon_y = (uint16_t)y;

    uint32_t is_last_row = (y == (uint32_t)st->mb_h - 1u);
    uint32_t is_last_col = (x == (uint32_t)st->mb_w - 1u);

    if (st->is_multi_slice) {
        /* Matches me_t2img.img 0x8836bb24..0x8836bbb4 */
        uint32_t ef = st->edge_flags;
        uint32_t mf = st->mv_edge_flags;
        if (x == 0) {
            ef = (ef & 0xffeeffffu) | 0x00040000u;
            mf = (mf & 0xffeeffffu) | 0x00040000u;
            if (is_last_row) {
                ef |= 0x00220000u;
                mf |= 0x00220000u;
            }
        } else {
            ef &= ~0x00040000u;
            mf &= ~0x00040000u;
        }
        if (is_last_col) {
            ef |= 0x00080000u;
            mf |= 0x00080000u;
        } else {
            ef &= ~0x00080000u;
            mf &= ~0x00080000u;
        }
        st->edge_flags    = ef;
        st->mv_edge_flags = mf;
    } else {
        /* Matches me_t2img.img 0x8836bbb8..0x8836bc24 */
        uint32_t ef = st->edge_flags;
        if (x == 0) {
            ef = (ef & 0xff6effffu) | (is_last_row ? 0x00660000u : 0x00440000u);
        } else {
            ef &= 0xffbbffffu;
        }
        ef = is_last_col ? (ef | 0x00080000u) : (ef & ~0x00080000u);
        st->edge_flags    = ef;
        st->mv_edge_flags = ef;
    }
    st->recon_cnt++;
}

int avc_hw_decode_slice(OpenAvcCtx *ctx, int is_first_slice, int *pic_done)
{
    const AvcSps *sps = &ctx->sps;
    const AvcPps *pps = &ctx->pps;
    const AvcSliceHdr *sh = &ctx->sh;
    AvcSliceRunState *st = &ctx->slice_st;

    ctx->error = 0;

    if (is_first_slice) {
        avc_memzero(st, sizeof(*st));
        st->mb_w        = (uint16_t)sps->pic_width_in_mbs;
        st->mb_h        = (uint16_t)sps->pic_height_in_mbs;
        st->ring_stride = (uint16_t)(st->mb_w + 2u);
        st->total_mbs   = (uint16_t)(st->mb_w * st->mb_h);
        st->edge_flags  = 0x00150000u;
        if (st->mb_w == 1u) st->edge_flags |= 0x00080000u;
        if (st->mb_h == 1u) st->edge_flags |= 0x00220000u;
        linebuf_init_pic(ctx, st);
        avc_edram_program_dpb_regs(ctx, (uint32_t)ctx->cur_slot);
    }

    st->slice_type        = sh->slice_type;
    st->is_cabac          = pps->entropy_coding_mode_flag;
    st->constrained_intra = pps->constrained_intra_pred_flag;
    st->cur_qp            = (uint8_t)(26 + (int32_t)pps->pic_init_qp_minus26 + (int32_t)sh->slice_qp_delta);
    st->is_multi_slice    = is_first_slice ? 0u : 1u;
    st->edge_flags       |= 0x00c00000u;
    st->mv_edge_flags     = 0x00150000u;
    st->col_is_short_term = 0;
    st->col_mv            = NULL;
    st->col_info          = NULL;

    /* Colocated L1[0] picture for B-slices */
    if (st->slice_type == AVC_SLICE_B && ctx->ref_l1_cnt > 0 && ctx->ref_l1[0] >= 0) {
        AvcDpbSlot *col = &ctx->dpb[ctx->ref_l1[0]];
        st->col_is_short_term = (col->is_ref == 1) ? 1 : 0;
        st->col_mv   = col->col_mv;
        st->col_info = col->col_info;
    }

    /* Bank 4 slice registers */
    uint32_t r401 = ((uint32_t)sh->luma_log2_weight_denom << 4) |
                    ((uint32_t)sh->chroma_log2_weight_denom << 8) |
                    (((uint32_t)(uint8_t)pps->chroma_qp_index_offset & 0x1fu) << 16);
    if (pps->weighted_bipred_idc == 2u && st->slice_type == AVC_SLICE_B) {
        r401 = (r401 & 0xfffff00fu) | 0x01000550u;
    }

    wait_reg_0400(ctx);
    AVC_WR(0x0400, (uint32_t)st->mb_w | ((uint32_t)st->mb_h << 8));
    AVC_WR(0x0401, r401);
    AVC_WR(0x0402, (((uint32_t)(uint8_t)sh->slice_beta_offset_div2 & 0xfu) << 8) |
                   (((uint32_t)(uint8_t)sh->slice_alpha_c0_offset_div2 & 0xfu) << 3) |
                   (sh->disable_deblocking_filter_idc & 3u));

    /* Bank 5 MV predictor slice setup */
    wait_reg_0500(ctx);
    for (int i = 0; i < 8; i++) {
        AVC_WR(0x0550, ctx->hw_ref_codes[i]);
        AVC_WR(0x0551, ctx->hw_ref_codes[8 + i]);
    }
    AVC_WR(0x0501, st->slice_type);
    AVC_WR0(0x0500); /* progressive */

    /* Switch Bank 3 to CABAC (2) or CAVLC (3) slice data mode */
    avc_bs_set_mode(ctx, st->is_cabac ? AVC_BS_MODE_CABAC : AVC_BS_MODE_CAVLC);

    wait_reg_0300(ctx);
    AVC_WR0(0x0304);
    AVC_WR0(0x0305);
    AVC_WR(0x0300, (((uint32_t)sh->num_ref_idx_l1_active_minus1 & 0x1fu) << 5) |
                   ((uint32_t)sh->num_ref_idx_l0_active_minus1 & 0x1fu));
    AVC_WR(0x0301, (uint32_t)st->slice_type |
                   (((uint32_t)st->cur_qp & 0x7fu) << 8) |
                   (((uint32_t)sh->cabac_init_idc & 3u) << 16));
    AVC_WR0(0x0303); /* progressive */

    /* Reset Bank 4 quadrant registers to default weights */
    wait_reg_0400(ctx);
    AVC_WR(0x043f, 3u);
    for (uint32_t b = 0; b < 4u; b++) {
        uint32_t base = 0x0440u + b * 0x10u;
        for (uint32_t r = 0; r < 10u; r++) avc_wr_indexed(base + r, 0u);
        avc_wr_indexed(base + 10u, 0x101u);
        avc_wr_indexed(base + 11u, 0x101u);
        avc_wr_indexed(base + 12u, 0x101u);
    }

    if (ctx->error != 0) return -1;

    linebuf_reset_slice(ctx, st);
    uint16_t slice_start_mbs = st->recon_cnt;

    /* Pipelined MB loop */
    int eos = 0;
    mb_header_begin(ctx, st);
    do {
        mb_residual_begin(ctx, st);
        (void)mb_header_read(ctx, st);

        st->hdr_x++;
        if (st->hdr_x == st->mb_w) {
            st->hdr_x = 0;
            st->hdr_y++;
        }
        st->hdr_cnt++;
        rotate_hdr_ptrs(ctx, st);
        mb_header_begin(ctx, st);
        if (ctx->error != 0) break;

        mb_mv_and_mc_setup(ctx, st);
        eos = mb_issue_recon(ctx, st);
        advance_recon_pos(st);
        rotate_recon_ptrs(ctx, st);

        if (st->recon_cnt == st->total_mbs) {
            if (eos) break;
            avc_set_error(ctx, AVC_ERR_MB_COUNT_MISMATCH);
            break;
        }
    } while (!eos && ctx->error == 0);

    ctx->mbs_decoded += (uint32_t)(st->recon_cnt - slice_start_mbs);
    *pic_done = (st->recon_cnt == st->total_mbs) ? 1 : 0;

    /* Drain reconstruction pipeline via 0x0002 (matches me_t2img.img 0x883694ec) */
    {
        uint32_t target = st->recon_cnt;
        uint32_t prev = 0xffffffffu, stuck = 0;
        while (target > 0u) {
            uint32_t st2 = AVC_RD(0x0002);
            ctx->last_0002 = st2;
            if (st2 != prev) {
                stuck = 0;
                prev = st2;
            }
            uint32_t done = (st2 & 0xffu) + 1u + ((st2 >> 8) & 0xffu) * (uint32_t)st->mb_w;
            if (done == target || ++stuck >= AVC_POLL_LIMIT) break;
        }
        if (ctx->error == 0 && stuck >= AVC_POLL_LIMIT) {
            avc_set_error(ctx, AVC_ERR_DRAIN_TIMEOUT);
        }
    }

    return (ctx->error == 0) ? 0 : -1;
}
