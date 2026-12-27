/*
 * open_avc_bridge.c - SC-side session manager for open-psp-avc on ME Custom Core
 */
#include "open_avc_bridge.h"

#include <pspkernel.h>
#include <psputils.h>
#include <malloc.h>
#include <string.h>
#include <wili_log.h>

#define OPEN_AVC_AU_MAX_BYTES (256u * 1024u)

/* ---- Minimal RBSP bit-reader for SPS capability probing ---- */
typedef struct {
    const uint8_t *buf;
    uint32_t       len;
    uint32_t       bit_pos;
} SwBs;

static uint32_t sw_bs_u(SwBs *b, uint32_t n)
{
    uint32_t v = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t byte_i = b->bit_pos >> 3;
        if (byte_i >= b->len) return 0;
        uint32_t bit = (b->buf[byte_i] >> (7u - (b->bit_pos & 7u))) & 1u;
        v = (v << 1) | bit;
        b->bit_pos++;
    }
    return v;
}

static uint32_t sw_bs_ue(SwBs *b)
{
    uint32_t zeros = 0;
    while (zeros < 31 && sw_bs_u(b, 1) == 0) zeros++;
    if (zeros == 0) return 0;
    return ((1u << zeros) - 1u) + sw_bs_u(b, zeros);
}

static int32_t sw_bs_se(SwBs *b)
{
    uint32_t u = sw_bs_ue(b);
    return (u & 1u) ? (int32_t)((u + 1u) >> 1) : -(int32_t)(u >> 1);
}

static uint32_t rbsp_from_ebsp(const uint8_t *src, uint32_t src_len,
                               uint8_t *dst, uint32_t dst_cap)
{
    uint32_t out = 0;
    int zeros = 0;
    for (uint32_t i = 0; i < src_len && out < dst_cap; i++) {
        uint8_t c = src[i];
        if (zeros == 2 && c == 0x03u) {
            zeros = 0;
            continue;
        }
        dst[out++] = c;
        zeros = (c == 0) ? (zeros + 1) : 0;
    }
    return out;
}

/* Parse key SPS fields (profile_idc, num_ref_frames, frame_mbs_only_flag) */
static int probe_sps_nal(const uint8_t *nal, uint32_t nal_len,
                         uint8_t *out_profile, uint8_t *out_refs, uint8_t *out_frame_only)
{
    if (!nal || nal_len < 5 || (nal[0] & 0x1fu) != 7u) return -1;
    uint8_t rbsp[128];
    uint32_t rlen = rbsp_from_ebsp(nal + 1, nal_len - 1, rbsp, sizeof(rbsp));
    if (rlen < 4) return -1;

    SwBs bs = { rbsp, rlen, 0 };
    uint32_t profile_idc = sw_bs_u(&bs, 8);
    (void)sw_bs_u(&bs, 8); /* constraint flags */
    (void)sw_bs_u(&bs, 8); /* level_idc */
    (void)sw_bs_ue(&bs);   /* sps_id */
    *out_profile = (uint8_t)profile_idc;
    if (profile_idc >= 100u) return 0; /* High Profile: not handled by open-psp-avc */

    (void)sw_bs_ue(&bs); /* log2_max_frame_num_minus4 */
    uint32_t poc_type = sw_bs_ue(&bs);
    if (poc_type == 0) {
        (void)sw_bs_ue(&bs);
    } else if (poc_type == 1) {
        (void)sw_bs_u(&bs, 1);
        (void)sw_bs_se(&bs);
        (void)sw_bs_se(&bs);
        uint32_t n = sw_bs_ue(&bs);
        for (uint32_t i = 0; i < n && i < 256; i++) (void)sw_bs_se(&bs);
    }
    uint32_t num_refs = sw_bs_ue(&bs);
    (void)sw_bs_u(&bs, 1); /* gaps */
    (void)sw_bs_ue(&bs);   /* width_m1 */
    (void)sw_bs_ue(&bs);   /* height_m1 */
    uint32_t frame_mbs_only = sw_bs_u(&bs, 1);

    *out_refs       = (uint8_t)num_refs;
    *out_frame_only = (uint8_t)frame_mbs_only;
    return 0;
}

static int find_sps_in_extradata(const uint8_t *ed, int ed_len,
                                 const uint8_t **sps_ptr, uint32_t *sps_len)
{
    if (!ed || ed_len < 7) return -1;
    if (ed[0] == 1u) {
        /* AVCC */
        uint32_t num_sps = ed[5] & 0x1fu;
        if (num_sps == 0 || ed_len < 8) return -1;
        uint32_t len = ((uint32_t)ed[6] << 8) | ed[7];
        if (8u + len > (uint32_t)ed_len) return -1;
        *sps_ptr = ed + 8;
        *sps_len = len;
        return 0;
    }
    /* Annex-B */
    for (int i = 0; i + 4 < ed_len; i++) {
        int sc = 0;
        if (ed[i] == 0 && ed[i+1] == 0 && ed[i+2] == 1) sc = 3;
        else if (ed[i] == 0 && ed[i+1] == 0 && ed[i+2] == 0 && ed[i+3] == 1) sc = 4;
        if (sc && (ed[i + sc] & 0x1fu) == 7u) {
            int start = i + sc;
            int end = ed_len;
            for (int j = start + 1; j + 3 <= ed_len; j++) {
                if (ed[j] == 0 && ed[j+1] == 0 &&
                    (ed[j+2] == 1 || (j + 4 <= ed_len && ed[j+2] == 0 && ed[j+3] == 1))) {
                    end = j;
                    break;
                }
            }
            *sps_ptr = ed + start;
            *sps_len = (uint32_t)(end - start);
            return 0;
        }
    }
    return -1;
}

int open_avc_can_decode(const AVCodecParameters *par, int is_slim)
{
    if (!par || par->codec_id != AV_CODEC_ID_H264) return 0;
    if (par->width <= 0 || par->height <= 0) return 0;

    int max_w = is_slim ? 720 : 480;
    int max_h = is_slim ? 576 : 272;
    if (par->width > max_w || par->height > max_h) return 0;

    if (par->profile >= FF_PROFILE_H264_HIGH) return 0;

    const uint8_t *sps = NULL;
    uint32_t sps_len = 0;
    if (find_sps_in_extradata(par->extradata, par->extradata_size, &sps, &sps_len) < 0) {
        return 0;
    }

    uint8_t profile = 0, refs = 0, frame_only = 0;
    if (probe_sps_nal(sps, sps_len, &profile, &refs, &frame_only) < 0) {
        return 0;
    }
    if (profile >= 100u) return 0;        /* High Profile -> MEFP */
    if (!frame_only) return 0;            /* Interlaced -> MEFP */
    if (refs > OPEN_AVC_MAX_REF_FRAMES) return 0; /* > 3 refs -> MEFP */

    return 1;
}

/* Extract all SPS/PPS from AVCC or Annex-B extradata into Annex-B buffer */
static uint32_t extract_sps_pps_annexb(const uint8_t *ed, int ed_len,
                                       uint8_t *out, uint32_t cap, int *is_avcc, int *nal_len_size)
{
    *is_avcc = 0;
    *nal_len_size = 4;
    if (!ed || ed_len < 4) return 0;

    if (ed[0] == 1u && ed_len >= 7) {
        *is_avcc = 1;
        *nal_len_size = (ed[4] & 3) + 1;
        uint32_t pos = 5;
        uint32_t out_len = 0;

        /* SPS */
        uint32_t num_sps = ed[pos++] & 0x1fu;
        for (uint32_t i = 0; i < num_sps && pos + 2u <= (uint32_t)ed_len; i++) {
            uint32_t l = ((uint32_t)ed[pos] << 8) | ed[pos + 1];
            pos += 2;
            if (pos + l > (uint32_t)ed_len) break;
            if (out_len + 4u + l <= cap) {
                out[out_len++] = 0; out[out_len++] = 0; out[out_len++] = 0; out[out_len++] = 1;
                memcpy(out + out_len, ed + pos, l);
                out_len += l;
            }
            pos += l;
        }
        /* PPS */
        if (pos < (uint32_t)ed_len) {
            uint32_t num_pps = ed[pos++];
            for (uint32_t i = 0; i < num_pps && pos + 2u <= (uint32_t)ed_len; i++) {
                uint32_t l = ((uint32_t)ed[pos] << 8) | ed[pos + 1];
                pos += 2;
                if (pos + l > (uint32_t)ed_len) break;
                if (out_len + 4u + l <= cap) {
                    out[out_len++] = 0; out[out_len++] = 0; out[out_len++] = 0; out[out_len++] = 1;
                    memcpy(out + out_len, ed + pos, l);
                    out_len += l;
                }
                pos += l;
            }
        }
        return out_len;
    }

    /* Already Annex-B */
    uint32_t copy = ((uint32_t)ed_len <= cap) ? (uint32_t)ed_len : cap;
    memcpy(out, ed, copy);
    return copy;
}

static int submit_avc_job(OpenAvcSession *s)
{
    sceKernelDcacheWritebackRange(s->avc_job, (sizeof(OpenAvcMeJob) + 63u) & ~63u);

    memset(s->me_job, 0, sizeof(MeJob));
    s->me_job->operation = 1u;
    s->me_job->output    = s->avc_job;

    int ret = meLabSubmit(s->me_job);
    if (ret < 0) return ret;
    ret = meLabWait();
    sceKernelDcacheInvalidateRange(s->avc_job, (sizeof(OpenAvcMeJob) + 63u) & ~63u);
    if (ret < 0) return ret;
    s->last_stats = s->avc_job->stats;
    return s->avc_job->ret;
}

static void pts_bag_push(OpenAvcSession *s, int64_t pts)
{
    if (s->pts_cnt < OPEN_AVC_PTS_CAP) {
        s->pts_bag[s->pts_cnt++] = pts;
    }
}

static int64_t pts_bag_pop_min(OpenAvcSession *s)
{
    if (s->pts_cnt == 0) return AV_NOPTS_VALUE;
    uint32_t best = 0;
    for (uint32_t i = 1; i < s->pts_cnt; i++) {
        if (s->pts_bag[best] == AV_NOPTS_VALUE ||
            (s->pts_bag[i] != AV_NOPTS_VALUE && s->pts_bag[i] < s->pts_bag[best])) {
            best = i;
        }
    }
    int64_t val = s->pts_bag[best];
    s->pts_bag[best] = s->pts_bag[--s->pts_cnt];
    return val;
}

static AVFrame *acquire_yuv_frame(OpenAvcSession *s)
{
    for (uint32_t attempt = 0; attempt < s->yuv_ring_cnt; attempt++) {
        uint32_t idx = (s->yuv_ring_idx + attempt) % s->yuv_ring_cnt;
        AVFrame *f = s->yuv_ring[idx];
        if (f && av_frame_is_writable(f)) {
            s->yuv_ring_idx = (idx + 1u) % s->yuv_ring_cnt;
            return f;
        }
    }
    /* Fallback: pick next slot */
    AVFrame *f = s->yuv_ring[s->yuv_ring_idx];
    s->yuv_ring_idx = (s->yuv_ring_idx + 1u) % s->yuv_ring_cnt;
    return f;
}

int open_avc_session_open(OpenAvcSession *s, const AVCodecParameters *par,
                          int is_slim, unsigned pacer_slots)
{
    memset(s, 0, sizeof(*s));
    s->disp_w  = (uint32_t)par->width;
    s->disp_h  = (uint32_t)par->height;
    s->coded_w = (s->disp_w + 15u) & ~15u;
    s->coded_h = (s->disp_h + 15u) & ~15u;

    s->sps_pps_len = extract_sps_pps_annexb(par->extradata, par->extradata_size,
                                            s->sps_pps, sizeof(s->sps_pps),
                                            &s->is_avcc, &s->nal_len_size);
    s->need_sps_pps = 1;

    uint32_t au_slot  = (OPEN_AVC_AU_MAX_BYTES + 1023u) & ~511u;
    uint32_t ctx_sz   = ((uint32_t)open_avc_ctx_size() + 63u) & ~63u;
    uint32_t mb_cnt   = (s->coded_w >> 4) * (s->coded_h >> 4);
    uint32_t col_sz   = (4u * mb_cnt * 72u + 63u) & ~63u;
    uint32_t total    = au_slot * 2u + ctx_sz + col_sz +
                        ((sizeof(OpenAvcMeJob) + 63u) & ~63u) +
                        ((sizeof(MeJob) + 63u) & ~63u) + 1024u;

    s->raw_mem = (uint8_t *)memalign(512, total);
    if (!s->raw_mem) {
        WLOG_E(WLC_MEM, "open_avc: alloc %u B failed", (unsigned)total);
        return AVERROR(ENOMEM);
    }
    memset(s->raw_mem, 0, total);

    uintptr_t p = ((uintptr_t)s->raw_mem + 511u) & ~(uintptr_t)511u;
    /* Guarantee au_buf never straddles a 4 MiB Stream DMA window boundary */
    if (((p ^ (p + au_slot - 1u)) & 0x0fc00000u) != 0u) {
        p = (p + 0x00400000u) & ~(uintptr_t)0x003fffffu;
    }
    s->au_buf   = (uint8_t *)p; p += au_slot;
    s->au_cap   = OPEN_AVC_AU_MAX_BYTES;
    s->ctx_mem  = (uint8_t *)p; p += ctx_sz;
    s->col_buf  = (uint8_t *)p; p += col_sz;
    s->col_size = col_sz;
    s->avc_job  = (OpenAvcMeJob *)p; p += (sizeof(OpenAvcMeJob) + 63u) & ~63u;
    s->me_job   = (MeJob *)p;

    /* Allocate YUV420P AVFrame ring for pacer + 2 headroom slots */
    uint32_t want = pacer_slots + 2u;
    if (want > OPEN_AVC_MAX_YUV_RING) want = OPEN_AVC_MAX_YUV_RING;
    if (s->coded_w > 480 && want > 6u) want = 6u;
    s->yuv_ring_cnt = want;

    for (uint32_t i = 0; i < s->yuv_ring_cnt; i++) {
        AVFrame *f = av_frame_alloc();
        if (!f) { open_avc_session_close(s); return AVERROR(ENOMEM); }
        f->format = AV_PIX_FMT_YUV420P;
        f->width  = (int)s->coded_w;
        f->height = (int)s->coded_h;
        if (av_frame_get_buffer(f, 64) < 0) {
            av_frame_free(&f);
            open_avc_session_close(s);
            return AVERROR(ENOMEM);
        }
        s->yuv_ring[i] = f;
    }

    /* Flush SC D-cache once so no dirty cache lines alias ME uncached writes */
    sceKernelDcacheWritebackInvalidateAll();

    int ret = meLabInit((uint32_t)(uintptr_t)open_avc_me_worker);
    if (ret < 0) {
        WLOG_E(WLC_PLAYER, "open_avc: meLabInit failed (%d)", ret);
        open_avc_session_close(s);
        return ret;
    }
    s->me_started = 1;

    memset(s->avc_job, 0, sizeof(OpenAvcMeJob));
    s->avc_job->cmd                 = OPEN_AVC_CMD_INIT;
    s->avc_job->ctx                 = (OpenAvcCtx *)(((uintptr_t)s->ctx_mem & 0x1fffffffu) | 0xa0000000u);
    s->avc_job->cfg.max_width       = s->coded_w;
    s->avc_job->cfg.max_height      = s->coded_h;
    s->avc_job->cfg.max_refs        = 3;
    s->avc_job->cfg.edram_mode      = is_slim ? OPEN_AVC_EDRAM_MODE5_4MB : OPEN_AVC_EDRAM_MODE0_2MB;
    s->avc_job->cfg.dma_window_phys = ((uint32_t)(uintptr_t)s->au_buf) & 0x0fc00000u;
    s->avc_job->cfg.col_mv_buf      = (void *)(((uintptr_t)s->col_buf & 0x1fffffffu) | 0xa0000000u);
    s->avc_job->cfg.col_mv_buf_size = s->col_size;

    ret = submit_avc_job(s);
    if (ret < 0) {
        WLOG_E(WLC_PLAYER, "open_avc: open_avc_init failed (%d)", ret);
        open_avc_session_close(s);
        return ret;
    }

    s->active = 1;
    WLOG_I(WLC_PLAYER, "open_avc: HW decoder active %ux%u (coded %ux%u, mode=%u, ring=%u)",
           (unsigned)s->disp_w, (unsigned)s->disp_h,
           (unsigned)s->coded_w, (unsigned)s->coded_h,
           (unsigned)s->avc_job->cfg.edram_mode, (unsigned)s->yuv_ring_cnt);
    return 0;
}

static int build_annexb_au(OpenAvcSession *s, const AVPacket *pkt, uint32_t *out_len)
{
    uint32_t pos = 0;
    int has_vcl = 0;

    if ((s->need_sps_pps || (pkt->flags & AV_PKT_FLAG_KEY)) && s->sps_pps_len > 0) {
        if (s->sps_pps_len + 64u > s->au_cap) return -1;
        memcpy(s->au_buf, s->sps_pps, s->sps_pps_len);
        pos = s->sps_pps_len;
    }

    if (s->is_avcc) {
        const uint8_t *src = pkt->data;
        uint32_t rem = (uint32_t)pkt->size;
        uint32_t nls = (uint32_t)s->nal_len_size;
        while (rem >= nls) {
            uint32_t nlen = 0;
            for (uint32_t k = 0; k < nls; k++) nlen = (nlen << 8) | src[k];
            src += nls;
            rem -= nls;
            if (nlen == 0 || nlen > rem) break;
            uint8_t ntype = src[0] & 0x1fu;
            if (ntype == 1u || ntype == 5u) has_vcl = 1;
            /* Skip AUD (9) / filler (12) to save DMA bandwidth */
            if (ntype != 9u && ntype != 12u) {
                if (pos + 4u + nlen + 32u > s->au_cap) return -2;
                s->au_buf[pos++] = 0;
                s->au_buf[pos++] = 0;
                s->au_buf[pos++] = 0;
                s->au_buf[pos++] = 1;
                memcpy(s->au_buf + pos, src, nlen);
                pos += nlen;
            }
            src += nlen;
            rem -= nlen;
        }
    } else {
        if (pos + (uint32_t)pkt->size + 32u > s->au_cap) return -2;
        memcpy(s->au_buf + pos, pkt->data, (size_t)pkt->size);
        pos += (uint32_t)pkt->size;
        /* Quick scan for VCL NAL */
        for (uint32_t i = 0; i + 4u <= pos; i++) {
            if (s->au_buf[i] == 0 && s->au_buf[i+1] == 0) {
                uint32_t sc = (s->au_buf[i+2] == 1) ? 3u :
                              ((i + 4u < pos && s->au_buf[i+2] == 0 && s->au_buf[i+3] == 1) ? 4u : 0u);
                if (sc && i + sc < pos) {
                    uint8_t nt = s->au_buf[i + sc] & 0x1fu;
                    if (nt == 1u || nt == 5u) { has_vcl = 1; break; }
                }
            }
        }
    }

    if (!has_vcl) {
        *out_len = 0;
        return 0;
    }

    memset(s->au_buf + pos, 0, 32);
    *out_len = pos;
    s->need_sps_pps = 0;
    return 1;
}

static void finalize_output_frame(OpenAvcSession *s, AVFrame *dst, const OpenAvcFrame *f,
                                  AVFrame **out_frame, int64_t *out_pts)
{
    uint32_t cw = f->width;
    uint32_t ch = f->height;
    if (f->crop_left + f->crop_right < cw)  cw -= (f->crop_left + f->crop_right);
    if (f->crop_top  + f->crop_bottom < ch) ch -= (f->crop_top  + f->crop_bottom);
    dst->width  = (int)(cw ? cw : s->disp_w);
    dst->height = (int)(ch ? ch : s->disp_h);
    dst->best_effort_timestamp = pts_bag_pop_min(s);
    dst->pts = dst->best_effort_timestamp;
    *out_frame = dst;
    *out_pts   = dst->best_effort_timestamp;
}

int open_avc_session_decode(OpenAvcSession *s, const AVPacket *pkt,
                            AVFrame **out_frame, int64_t *out_pts)
{
    *out_frame = NULL;
    *out_pts   = AV_NOPTS_VALUE;
    if (!s->active || !pkt || !pkt->data || pkt->size <= 0) return 0;

    uint32_t au_len = 0;
    int has_vcl = build_annexb_au(s, pkt, &au_len);
    if (has_vcl < 0) return has_vcl;
    if (has_vcl == 0) return 0;

    sceKernelDcacheWritebackRange(s->au_buf, (au_len + 63u) & ~63u);

    AVFrame *dst = acquire_yuv_frame(s);
    int64_t pkt_pts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
    pts_bag_push(s, pkt_pts);

    s->avc_job->cmd       = OPEN_AVC_CMD_DECODE;
    s->avc_job->au_phys   = ((uint32_t)(uintptr_t)s->au_buf) & 0x0fffffffu;
    s->avc_job->au_size   = au_len;
    s->avc_job->dst_y     = dst->data[0];
    s->avc_job->dst_cb    = dst->data[1];
    s->avc_job->dst_cr    = dst->data[2];
    s->avc_job->stride_y  = (uint32_t)dst->linesize[0];
    s->avc_job->stride_cb = (uint32_t)dst->linesize[1];
    s->avc_job->stride_cr = (uint32_t)dst->linesize[2];
    s->avc_job->ret       = -99;

    int r = submit_avc_job(s);
    if (r < 0) {
        WLOG_E(WLC_PLAYER, "open_avc: decode failed ret=%d err=%u 0002=%04x",
               r, (unsigned)s->last_stats.last_error, (unsigned)s->last_stats.hw_status_0002);
        return r;
    }
    if (r > 0 && s->avc_job->frame.valid) {
        finalize_output_frame(s, dst, &s->avc_job->frame, out_frame, out_pts);
        return 1;
    }
    return 0;
}

int open_avc_session_flush(OpenAvcSession *s, AVFrame **out_frame, int64_t *out_pts)
{
    *out_frame = NULL;
    *out_pts   = AV_NOPTS_VALUE;
    if (!s->active) return 0;

    AVFrame *dst = acquire_yuv_frame(s);
    s->avc_job->cmd       = OPEN_AVC_CMD_FLUSH;
    s->avc_job->dst_y     = dst->data[0];
    s->avc_job->dst_cb    = dst->data[1];
    s->avc_job->dst_cr    = dst->data[2];
    s->avc_job->stride_y  = (uint32_t)dst->linesize[0];
    s->avc_job->stride_cb = (uint32_t)dst->linesize[1];
    s->avc_job->stride_cr = (uint32_t)dst->linesize[2];
    s->avc_job->ret       = 0;

    int r = submit_avc_job(s);
    if (r > 0 && s->avc_job->frame.valid) {
        finalize_output_frame(s, dst, &s->avc_job->frame, out_frame, out_pts);
        return 1;
    }
    return 0;
}

int open_avc_session_reset(OpenAvcSession *s)
{
    if (!s->active) return 0;
    s->pts_cnt      = 0;
    s->need_sps_pps = 1;
    s->avc_job->cmd = OPEN_AVC_CMD_RESET;
    return submit_avc_job(s);
}

int open_avc_session_close(OpenAvcSession *s)
{
    int shutdown_err = 0;
    if (s->active) {
        s->avc_job->cmd = OPEN_AVC_CMD_SHUTDOWN;
        (void)submit_avc_job(s);
        s->active = 0;
    }
    if (s->me_started) {
        shutdown_err = meLabShutdown();
        s->me_started = 0;
    }
    for (uint32_t i = 0; i < OPEN_AVC_MAX_YUV_RING; i++) {
        if (s->yuv_ring[i]) av_frame_free(&s->yuv_ring[i]);
    }
    if (s->raw_mem) {
        free(s->raw_mem);
        s->raw_mem = NULL;
    }
    return shutdown_err;
}
