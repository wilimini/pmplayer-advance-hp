#ifndef OPEN_PSP_AVC_H
#define OPEN_PSP_AVC_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * open-psp-avc: Open-Source PSP Media Engine (ME) H.264/AVC Hardware Decoder
 *
 * Drives the PSP Allegrex ME AVC ASIC (Banks 0x00xx..0x05xx) directly from
 * ME Custom Core with zero Sony me_t2img.img / meimg.img dependency.
 *
 * Supported profiles/features:
 *   - H.264 Baseline & Main Profile (CAVLC and CABAC)
 *   - I, P, and B slices (progressive frames, up to 720x576 / 480x272)
 *   - Hardware Stream DMA, NAL search, Bitstream Reader, MB Header, Residual,
 *     Intra4x4/16x16/Chroma/IPC, MV Prediction (incl. Direct), Weighted Pred,
 *     IDCT/IQ, In-Loop Deblocking, and EDRAM Mode 5 (4 MiB Slim) / Mode 0 (2 MiB)
 */

#define OPEN_AVC_MAX_WIDTH       720
#define OPEN_AVC_MAX_HEIGHT      576
#define OPEN_AVC_MAX_MB_W        (OPEN_AVC_MAX_WIDTH / 16)
#define OPEN_AVC_MAX_MB_H        (OPEN_AVC_MAX_HEIGHT / 16)
#define OPEN_AVC_MAX_DPB_FRAMES  4   /* 4 frames = 8 field slots (Slim Mode 5) */
#define OPEN_AVC_MAX_REF_FRAMES  3   /* Up to 3 active ref frames + 1 current */

typedef enum OpenAvcEdramMode {
    OPEN_AVC_EDRAM_MODE0_2MB = 0, /* PSP-1000 / 2 MiB EDRAM (bank stride 0x80000) */
    OPEN_AVC_EDRAM_MODE5_4MB = 5  /* PSP-2000/3000/Go 4 MiB EDRAM (bank stride 0x200000) */
} OpenAvcEdramMode;

typedef struct OpenAvcConfig {
    uint32_t max_width;        /* Max coded width (multiple of 16, e.g. 480) */
    uint32_t max_height;       /* Max coded height (multiple of 16, e.g. 272) */
    uint32_t max_refs;         /* Max reference frames (1..3, default 3) */
    uint32_t edram_mode;       /* OpenAvcEdramMode (5 for Slim, 0 for Phat) */
    uint32_t dma_window_phys;  /* 4 MiB-aligned physical address of AU buffer window */
    void    *col_mv_buf;       /* Optional Main-RAM buffer for B-frame colocated MVs (NULL if no B-frames) */
    uint32_t col_mv_buf_size;  /* Size of col_mv_buf in bytes */
} OpenAvcConfig;

typedef struct OpenAvcFrame {
    uint32_t width;            /* Coded width (pixels, multiple of 16) */
    uint32_t height;           /* Coded height (pixels, multiple of 16) */
    uint32_t crop_left;
    uint32_t crop_right;
    uint32_t crop_top;
    uint32_t crop_bottom;
    int32_t  poc;
    uint32_t frame_num;
    uint8_t  slice_type;       /* 0=P, 1=B, 2=I */
    uint8_t  is_idr;
    uint8_t  slot_idx;         /* DPB frame slot index (0..OPEN_AVC_MAX_DPB_FRAMES-1) */
    uint8_t  valid;
    /* EDRAM physical addresses (in ME uncached space 0x40000000 | addr) */
    uint32_t y_even_top;
    uint32_t y_even_bot;
    uint32_t y_odd_top;
    uint32_t y_odd_bot;
    uint32_t c_even_top;
    uint32_t c_even_bot;
    uint32_t c_odd_top;
    uint32_t c_odd_bot;
} OpenAvcFrame;

typedef struct OpenAvcStats {
    uint32_t last_error;
    uint32_t mbs_decoded;
    uint32_t frames_decoded;
    uint32_t hw_status_0002;
} OpenAvcStats;

/* Opaque decoder context (allocate in ME-accessible RAM, 64-byte aligned) */
typedef struct OpenAvcCtx OpenAvcCtx;

/* Returns required byte size of OpenAvcCtx */
size_t open_avc_ctx_size(void);

/*
 * Initialize ME AVC hardware clocks, reset ASIC, and configure EDRAM DPB pool.
 * Must be called on the ME core.
 * Returns 0 on success, < 0 on error.
 */
int open_avc_init(OpenAvcCtx *ctx, const OpenAvcConfig *cfg);

/*
 * Decode one Annex-B Access Unit (start-code delimited NALs: SPS/PPS/SEI/Slice).
 *
 * au_phys: 512-byte aligned physical address of the AU buffer (within the 4 MiB
 *          window specified in cfg->dma_window_phys, with >= 16 bytes of
 *          writable padding after au_size, and D-cache already written back).
 * au_size: Byte length of the Annex-B AU.
 * out_frame: Filled with the next display-order frame if one is ready
 *            (out_frame->valid = 1). If reordering delays output, valid = 0.
 *
 * Returns:
 *   >= 0 : Number of output frames ready (0 or 1)
 *   < 0  : Error code (see open_avc_get_stats()->last_error)
 */
int open_avc_decode_au(OpenAvcCtx *ctx, uint32_t au_phys, uint32_t au_size,
                       OpenAvcFrame *out_frame);

/*
 * Flush one remaining reordered frame from the DPB output queue.
 * Call repeatedly until it returns 0.
 */
int open_avc_flush(OpenAvcCtx *ctx, OpenAvcFrame *out_frame);

/*
 * Detile a decoded EDRAM frame into linear YUV420P planes (Y, U, V).
 * dst_y  must be >= width * height bytes.
 * dst_cb must be >= (width/2) * (height/2) bytes.
 * dst_cr must be >= (width/2) * (height/2) bytes.
 * Must be called on the ME core (reads ME EDRAM directly).
 */
void open_avc_detile_yuv420p(const OpenAvcFrame *frame,
                             uint8_t *dst_y, uint32_t stride_y,
                             uint8_t *dst_cb, uint32_t stride_cb,
                             uint8_t *dst_cr, uint32_t stride_cr);

/* Get last hardware error & counters */
void open_avc_get_stats(const OpenAvcCtx *ctx, OpenAvcStats *stats);

/* Soft-reset the AVC ASIC */
void open_avc_hw_reset(void);

/* Shutdown AVC ASIC and restore saved ME clock/bus registers */
void open_avc_shutdown(OpenAvcCtx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* OPEN_PSP_AVC_H */
