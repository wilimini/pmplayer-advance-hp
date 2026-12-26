#include "open_avc.h"
#include "avc_asic.h"
#include "avc_internal.h"

/*
 * Bank 2 Stream DMA & Bank 3 Bitstream / Bit-Reader driver.
 */

void avc_bs_set_window_and_mode(uint32_t window_phys, uint32_t edram_mode)
{
    AVC_WR(0x0112, edram_mode);
    AVC_WR(0x0111, (window_phys >> 22) << 16);
}

int avc_bs_dma_start(OpenAvcCtx *ctx, uint32_t au_phys, uint32_t au_size)
{
    /* Pad 12 zero bytes at the end of the AU (ME kseg1 uncached write) */
    volatile uint8_t *pad = (volatile uint8_t *)((au_phys + au_size) | 0xa0000000u);
    for (int i = 0; i < 12; i++) {
        pad[i] = 0;
    }

    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0200) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_DMA_READY);
        return -1;
    }

    uint32_t dma_addr = avc_encode_stream_dma_addr(au_phys);
    uint32_t len16 = (((au_size + 12u) >> 4) + 8u) & ~7u;

    AVC_WR(0x0200, dma_addr);
    AVC_WR(0x0201, len16);
    AVC_WR(0x0202, 1u);
    AVC_WR0(0x0203);
    return 0;
}

int avc_bs_set_mode(OpenAvcCtx *ctx, uint32_t mode)
{
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0350) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BS_MODE_READY);
        return -1;
    }
    AVC_WR(0x0350, mode);
    return 0;
}

uint32_t avc_bs_next_nal(OpenAvcCtx *ctx)
{
    if (avc_bs_set_mode(ctx, AVC_BS_MODE_STARTCODE) < 0) {
        return 0;
    }
    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0370) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_STARTCODE);
        return 0;
    }
    return AVC_RD(0x0371) & 0xffu;
}

void avc_bs_header_begin(OpenAvcCtx *ctx)
{
    ctx->bit_pos = 0;
    avc_bs_set_mode(ctx, AVC_BS_MODE_HEADER);
}

void avc_bs_header_end(void)
{
    AVC_WR0(0x0360);
}

uint32_t avc_bs_u(OpenAvcCtx *ctx, uint32_t n)
{
    if (n == 0 || ctx->error != 0) return 0;
    ctx->bit_pos += n;

    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0360) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BITREAD_READY);
        return 0;
    }
    AVC_WR(0x0360, n);

    i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0361) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BITREAD_DONE);
        return 0;
    }
    return AVC_RD(0x0362);
}

uint32_t avc_bs_ue(OpenAvcCtx *ctx)
{
    if (ctx->error != 0) return 0;

    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0360) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BITREAD_READY);
        return 0;
    }
    AVC_WR(0x0360, 0x3eu);

    i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0361) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BITREAD_DONE);
        return 0;
    }
    ctx->bit_pos += AVC_RD(0x0363);
    uint32_t val = AVC_RD(0x0362);
    if (AVC_RD(0x0364) != 0) {
        avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
        return 0;
    }
    return val;
}

int32_t avc_bs_se(OpenAvcCtx *ctx)
{
    if (ctx->error != 0) return 0;

    int i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0360) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BITREAD_READY);
        return 0;
    }
    AVC_WR(0x0360, 0x3fu);

    i = AVC_POLL_LIMIT;
    while (i-- > 0) {
        if (AVC_RD(0x0361) & 1u) break;
    }
    if (i < 0) {
        avc_set_error(ctx, AVC_ERR_BITREAD_DONE);
        return 0;
    }
    ctx->bit_pos += AVC_RD(0x0363);
    int32_t val = (int32_t)AVC_RD(0x0362);
    if (AVC_RD(0x0364) != 0) {
        avc_set_error(ctx, AVC_ERR_SYNTAX_ERR);
        return 0;
    }
    return val;
}
