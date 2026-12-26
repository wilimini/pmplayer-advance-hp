#ifndef OPEN_PSP_AVC_INTERNAL_H
#define OPEN_PSP_AVC_INTERNAL_H

#include "open_avc.h"

/* Per-MB neighbor context record (22 u32 words = 88 bytes, matching HW context layout) */
typedef struct AvcMbRec {
    uint32_t info;          /* [0]  bit0:fld, 2-7:mb_type, 8:unavail, 9:skip, 10-15:cbp,
                                    16:is_intra, 17:is_pcm, 18-23:qp_delta, 24-25:chroma_mode, 26-31:qp */
    uint16_t sub_mb_type;   /* [1] lo16: packed sub_mb_type (4x4 bits) */
    uint16_t intra_modes;   /* [1] hi16: 4 edge intra4x4 modes (4x4 bits) */
    uint32_t word2;         /* [2]  MB header 0x030b */
    uint32_t ref_ctx;       /* [3]  MV predictor 0x0532/0x0533 -> 0x0547/0x0548 */
    uint32_t cbf0;          /* [4]  CABAC residual 0x0332 */
    uint32_t cbf1;          /* [5]  CABAC residual 0x0333 (lo16 = luma 4x4 flags) */
    uint32_t mv_l0[4];      /* [6..9]  L0 edge MVs */
    uint32_t mv_l1[4];      /* [10..13] L1 edge MVs */
    uint32_t cabac_ctx[8];  /* [14..21] CABAC edge ctx (0x0311..0x032b) / [14] = CAVLC nC */
} AvcMbRec;

typedef struct AvcSps {
    uint8_t  valid;
    uint8_t  profile_idc;
    uint8_t  constraint_flags;
    uint8_t  level_idc;
    uint8_t  sps_id;
    uint8_t  log2_max_frame_num_minus4;
    uint8_t  poc_type;
    uint8_t  log2_max_pic_order_cnt_lsb_minus4;
    uint8_t  delta_pic_order_always_zero_flag;
    int32_t  offset_for_non_ref_pic;
    int32_t  offset_for_top_to_bottom_field;
    uint8_t  num_ref_frames_in_poc_cycle;
    int32_t  offset_for_ref_frame[256];
    uint8_t  num_ref_frames;
    uint8_t  gaps_allowed;
    uint32_t pic_width_in_mbs;
    uint32_t pic_height_in_mbs;
    uint8_t  frame_mbs_only_flag;
    uint8_t  mbaff_flag;
    uint8_t  direct_8x8_inference_flag;
    uint8_t  crop_flag;
    uint32_t crop_left;
    uint32_t crop_right;
    uint32_t crop_top;
    uint32_t crop_bottom;
    uint8_t  vui_present;
} AvcSps;

typedef struct AvcPps {
    uint8_t  valid;
    uint8_t  pps_id;
    uint8_t  sps_id;
    uint8_t  entropy_coding_mode_flag; /* 0=CAVLC, 1=CABAC */
    uint8_t  pic_order_present_flag;
    uint8_t  num_ref_idx_l0_default_active_minus1;
    uint8_t  num_ref_idx_l1_default_active_minus1;
    uint8_t  weighted_pred_flag;
    uint8_t  weighted_bipred_idc;
    int8_t   pic_init_qp_minus26;
    int8_t   pic_init_qs_minus26;
    int8_t   chroma_qp_index_offset;
    uint8_t  deblocking_filter_control_present_flag;
    uint8_t  constrained_intra_pred_flag;
    uint8_t  redundant_pic_cnt_present_flag;
} AvcPps;

typedef struct AvcRplrCmd {
    uint8_t  idc;
    uint32_t val;
} AvcRplrCmd;

typedef struct AvcMmcoCmd {
    uint8_t  op;
    uint32_t arg1;
    uint32_t arg2;
} AvcMmcoCmd;

typedef struct AvcSliceHdr {
    uint32_t first_mb_in_slice;
    uint8_t  raw_slice_type;
    uint8_t  slice_type;        /* normalized: 0=P, 1=B, 2=I */
    uint8_t  pps_id;
    uint32_t frame_num;
    uint8_t  field_pic_flag;
    uint8_t  bottom_field_flag;
    uint32_t idr_pic_id;
    uint32_t pic_order_cnt_lsb;
    int32_t  delta_pic_order_cnt_bottom;
    int32_t  delta_pic_order_cnt[2];
    uint8_t  direct_spatial_mv_pred_flag;
    uint8_t  num_ref_idx_l0_active_minus1;
    uint8_t  num_ref_idx_l1_active_minus1;
    uint8_t  rplr_l0_flag;
    uint8_t  rplr_l1_flag;
    AvcRplrCmd rplr_l0[16];
    AvcRplrCmd rplr_l1[16];
    uint8_t  luma_log2_weight_denom;
    uint8_t  chroma_log2_weight_denom;
    uint32_t w_luma_l0[32];
    uint32_t w_luma_l1[32];
    uint32_t w_chroma_l0[32];
    uint32_t w_chroma_l1[32];
    uint8_t  no_output_of_prior_pics_flag;
    uint8_t  long_term_reference_flag;
    uint8_t  adaptive_ref_pic_marking_mode_flag;
    AvcMmcoCmd mmco[16];
    uint8_t  cabac_init_idc;
    int8_t   slice_qp_delta;
    uint8_t  disable_deblocking_filter_idc;
    int8_t   slice_alpha_c0_offset_div2;
    int8_t   slice_beta_offset_div2;
    uint8_t  nal_ref_idc;
    uint8_t  nal_unit_type;
} AvcSliceHdr;

typedef struct AvcDpbSlot {
    uint8_t  in_use;            /* slot holds a valid picture */
    uint8_t  is_ref;            /* used for reference (1=short-term, 2=long-term) */
    uint8_t  output_needed;     /* waiting to be output in POC order */
    uint8_t  slice_type;
    uint8_t  is_idr;
    uint8_t  slot_idx;          /* 0..OPEN_AVC_MAX_DPB_FRAMES-1 */
    uint32_t frame_num;
    int32_t  pic_num;
    int32_t  long_term_frame_idx;
    int32_t  poc;
    uint32_t gop_id;
    uint32_t decode_order;
    uint32_t width;
    uint32_t height;
    /* Colocated MV/MB info buffers (optional, for B-frames) */
    uint32_t *col_mv;
    uint32_t *col_info;
} AvcDpbSlot;

typedef struct AvcSliceRunState {
    uint16_t mb_w;
    uint16_t mb_h;
    uint16_t ring_stride;
    uint16_t total_mbs;
    uint16_t hdr_cnt;
    uint16_t recon_cnt;
    uint16_t hdr_x, hdr_y;
    uint16_t recon_x, recon_y;
    uint32_t ring_idx;
    uint32_t edge_flags;     /* 0x0430 bits 16..23 */
    uint32_t mv_edge_flags;  /* 0x0506 */
    uint32_t intra_prev0;    /* 0x0307 -> 0x0582 */
    uint32_t intra_prev1;    /* 0x0308 -> 0x0583 */
    uint8_t  cur_qp;
    uint8_t  slice_type;     /* 0=P, 1=B, 2=I */
    uint8_t  is_cabac;
    uint8_t  constrained_intra;
    uint8_t  col_is_short_term;
    uint8_t  is_multi_slice;
    uint32_t *col_mv;
    uint32_t *col_info;

    /* Header stage neighbor pointers */
    AvcMbRec *hdr_cur;
    AvcMbRec *hdr_nb_l;
    AvcMbRec *hdr_nb_t;
    AvcMbRec *hdr_prev;
    AvcMbRec *hdr_left_src;
    AvcMbRec *hdr_left_dst;

    /* Recon stage neighbor pointers */
    AvcMbRec *rec_cur;
    AvcMbRec *rec_nb_l;
    AvcMbRec *rec_nb_t;
    AvcMbRec *rec_nb_tr;
    AvcMbRec *rec_nb_tl;
    AvcMbRec *rec_left_src;
    AvcMbRec *rec_left_dst;
} AvcSliceRunState;

struct OpenAvcCtx {
    /* Configuration & EDRAM pool */
    uint32_t edram_mode;
    uint32_t bank_stride;
    uint32_t dma_window_phys;
    uint32_t max_refs;
    uint32_t num_dpb_frames;
    uint32_t y_base_units;
    uint32_t y_step_units;
    uint32_t c_base_units;
    uint32_t c_step_units;
    uint32_t y_field_bytes;

    /* Optional colocated MV buffer for B-frames */
    uint8_t *col_mv_buf;
    uint32_t col_mv_buf_size;
    uint32_t col_mv_stride;     /* bytes per frame for col_mv */
    uint32_t col_info_stride;   /* bytes per frame for col_info */
    uint8_t  has_col_buf;

    /* Parameter sets & current slice */
    AvcSps      sps;
    AvcPps      pps;
    AvcSliceHdr sh;

    /* POC state */
    int32_t  prev_poc_msb;
    uint32_t prev_poc_lsb;
    int32_t  prev_frame_num_offset;
    uint32_t prev_frame_num;
    uint32_t cur_gop_id;
    uint32_t decode_counter;

    /* DPB & Reference lists */
    AvcDpbSlot dpb[OPEN_AVC_MAX_DPB_FRAMES];
    int32_t    cur_slot;
    int32_t    ref_l0[16];      /* indices into dpb[], -1 if unused */
    int32_t    ref_l1[16];
    uint32_t   ref_l0_cnt;
    uint32_t   ref_l1_cnt;
    uint32_t   hw_ref_codes[16]; /* 8 words L0 + 8 words L1 -> 0x0550/0x0551 */
    int32_t    hw_ref_map[8];    /* hw_slot (0..7) -> L0 ref_idx */

    /* Implicit B-frame weight & dist_scale tables */
    uint16_t   implicit_w[64];   /* [l1*8 + l0] */
    uint16_t   dist_scale[8];    /* [l0] */

    /* MB line buffer ring, neighbor pointers & persistent slice state */
    AvcMbRec         mb_ring[OPEN_AVC_MAX_MB_W + 4];
    AvcMbRec         mb_dummy;
    AvcMbRec         mb_left[2];
    AvcSliceRunState slice_st;

    /* Runtime error & stats */
    uint32_t   error;
    uint32_t   bit_pos;
    uint32_t   mbs_decoded;
    uint32_t   frames_decoded;
    uint32_t   last_0002;

    /* Saved ME clock/controller registers for clean shutdown */
    uint32_t   saved_regs[12];
    uint8_t    regs_saved;
};

static inline void avc_set_error(OpenAvcCtx *ctx, uint32_t err)
{
    if (ctx->error == 0) {
        ctx->error = err;
    }
}

static inline void avc_memzero(void *dst, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    while (n--) *p++ = 0;
}

/* avc_edram.c */
int      avc_edram_configure(OpenAvcCtx *ctx, uint32_t max_w, uint32_t max_h,
                             uint32_t max_refs, uint32_t edram_mode);
uint32_t avc_edram_unit_to_uncached(const OpenAvcCtx *ctx, uint32_t units, uint32_t bank);
void     avc_edram_fill_frame_addrs(const OpenAvcCtx *ctx, uint32_t slot_idx, OpenAvcFrame *f);
void     avc_edram_program_dpb_regs(OpenAvcCtx *ctx, uint32_t out_slot_idx);

/* avc_bs.c */
void     avc_bs_set_window_and_mode(uint32_t window_phys, uint32_t edram_mode);
int      avc_bs_dma_start(OpenAvcCtx *ctx, uint32_t au_phys, uint32_t au_size);
int      avc_bs_set_mode(OpenAvcCtx *ctx, uint32_t mode);
uint32_t avc_bs_next_nal(OpenAvcCtx *ctx);
void     avc_bs_header_begin(OpenAvcCtx *ctx);
void     avc_bs_header_end(void);
uint32_t avc_bs_u(OpenAvcCtx *ctx, uint32_t n);
uint32_t avc_bs_ue(OpenAvcCtx *ctx);
int32_t  avc_bs_se(OpenAvcCtx *ctx);

/* avc_headers.c */
int      avc_parse_sps(OpenAvcCtx *ctx);
int      avc_parse_pps(OpenAvcCtx *ctx);
int      avc_parse_slice_header(OpenAvcCtx *ctx, uint32_t nal_header);
int      avc_parse_sei_skip(OpenAvcCtx *ctx);

/* avc_dpb.c */
void     avc_dpb_reset(OpenAvcCtx *ctx);
int      avc_dpb_begin_picture(OpenAvcCtx *ctx);
void     avc_dpb_build_ref_lists(OpenAvcCtx *ctx);
int      avc_dpb_finish_picture(OpenAvcCtx *ctx, OpenAvcFrame *out_frame);
int      avc_dpb_flush_one(OpenAvcCtx *ctx, OpenAvcFrame *out_frame);

/* avc_slice_hw.c */
int      avc_hw_decode_slice(OpenAvcCtx *ctx, int is_first_slice, int *pic_done);

#endif /* OPEN_PSP_AVC_INTERNAL_H */
