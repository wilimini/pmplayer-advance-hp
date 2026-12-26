#ifndef OPEN_PSP_AVC_ASIC_H
#define OPEN_PSP_AVC_ASIC_H

#include <stdint.h>

/*
 * Allegrex ME AVC ASIC custom instructions:
 *   avc_rd reg  -> 0x68e20000 | reg  (reads reg into $v0)
 *   avc_wr reg  -> 0xb0e20000 | reg  (writes $v0 to reg)
 *   avc_wr0 reg -> 0xb0e00000 | reg  (writes $zero to reg)
 */
#ifdef __mips__
#define AVC_RD(reg) ({ \
    register uint32_t _v __asm__("$2"); \
    __asm__ volatile(".word %1" : "=r"(_v) : "i"(0x68e20000u | ((reg) & 0xffffu)) : "memory"); \
    _v; \
})

#define AVC_WR(reg, val) do { \
    register uint32_t _v __asm__("$2") = (uint32_t)(val); \
    __asm__ volatile(".word %1" :: "r"(_v), "i"(0xb0e20000u | ((reg) & 0xffffu)) : "memory"); \
} while (0)

#define AVC_WR0(reg) do { \
    __asm__ volatile(".word %0" :: "i"(0xb0e00000u | ((reg) & 0xffffu)) : "memory"); \
} while (0)
#else
/* Host-side compilation stubs for unit testing */
#define AVC_RD(reg)      ((void)(reg), 1u)
#define AVC_WR(reg, val) do { (void)(reg); (void)(val); } while (0)
#define AVC_WR0(reg)     do { (void)(reg); } while (0)
#endif

/* Dynamic-register helpers for indexed loops (uses compile-time switch) */
static inline uint32_t avc_rd_indexed(uint32_t reg) {
    switch (reg) {
    case 0x030c: return AVC_RD(0x030c); case 0x030d: return AVC_RD(0x030d);
    case 0x030e: return AVC_RD(0x030e); case 0x030f: return AVC_RD(0x030f);
    case 0x0310: return AVC_RD(0x0310); case 0x0311: return AVC_RD(0x0311);
    case 0x0312: return AVC_RD(0x0312); case 0x0313: return AVC_RD(0x0313);
    case 0x0314: return AVC_RD(0x0314); case 0x0315: return AVC_RD(0x0315);
    case 0x0316: return AVC_RD(0x0316); case 0x0317: return AVC_RD(0x0317);
    case 0x0318: return AVC_RD(0x0318); case 0x0319: return AVC_RD(0x0319);
    case 0x031a: return AVC_RD(0x031a); case 0x031b: return AVC_RD(0x031b);
    case 0x031c: return AVC_RD(0x031c); case 0x031d: return AVC_RD(0x031d);
    case 0x031e: return AVC_RD(0x031e); case 0x031f: return AVC_RD(0x031f);
    case 0x0320: return AVC_RD(0x0320); case 0x0321: return AVC_RD(0x0321);
    case 0x0322: return AVC_RD(0x0322); case 0x0323: return AVC_RD(0x0323);
    case 0x0324: return AVC_RD(0x0324); case 0x0325: return AVC_RD(0x0325);
    case 0x0326: return AVC_RD(0x0326); case 0x0327: return AVC_RD(0x0327);
    case 0x0328: return AVC_RD(0x0328); case 0x0329: return AVC_RD(0x0329);
    case 0x032a: return AVC_RD(0x032a); case 0x032b: return AVC_RD(0x032b);
    case 0x0503: return AVC_RD(0x0503); case 0x0504: return AVC_RD(0x0504);
    case 0x0505: return AVC_RD(0x0505); case 0x0506: return AVC_RD(0x0506);
    case 0x0507: return AVC_RD(0x0507); case 0x0508: return AVC_RD(0x0508);
    case 0x0509: return AVC_RD(0x0509); case 0x050a: return AVC_RD(0x050a);
    case 0x050b: return AVC_RD(0x050b); case 0x050c: return AVC_RD(0x050c);
    case 0x050d: return AVC_RD(0x050d); case 0x050e: return AVC_RD(0x050e);
    case 0x050f: return AVC_RD(0x050f); case 0x0510: return AVC_RD(0x0510);
    case 0x0511: return AVC_RD(0x0511); case 0x0512: return AVC_RD(0x0512);
    case 0x0513: return AVC_RD(0x0513); case 0x0514: return AVC_RD(0x0514);
    case 0x0515: return AVC_RD(0x0515); case 0x0516: return AVC_RD(0x0516);
    case 0x0517: return AVC_RD(0x0517); case 0x0518: return AVC_RD(0x0518);
    case 0x0519: return AVC_RD(0x0519); case 0x051a: return AVC_RD(0x051a);
    case 0x051b: return AVC_RD(0x051b); case 0x051c: return AVC_RD(0x051c);
    case 0x051d: return AVC_RD(0x051d); case 0x051e: return AVC_RD(0x051e);
    case 0x051f: return AVC_RD(0x051f); case 0x0520: return AVC_RD(0x0520);
    case 0x0521: return AVC_RD(0x0521); case 0x0522: return AVC_RD(0x0522);
    default: return 0;
    }
}

static inline void avc_wr_indexed(uint32_t reg, uint32_t val) {
    switch (reg) {
    case 0x0440: AVC_WR(0x0440, val); break; case 0x0441: AVC_WR(0x0441, val); break;
    case 0x0442: AVC_WR(0x0442, val); break; case 0x0443: AVC_WR(0x0443, val); break;
    case 0x0444: AVC_WR(0x0444, val); break; case 0x0445: AVC_WR(0x0445, val); break;
    case 0x0446: AVC_WR(0x0446, val); break; case 0x0447: AVC_WR(0x0447, val); break;
    case 0x0448: AVC_WR(0x0448, val); break; case 0x0449: AVC_WR(0x0449, val); break;
    case 0x044a: AVC_WR(0x044a, val); break; case 0x044b: AVC_WR(0x044b, val); break;
    case 0x044c: AVC_WR(0x044c, val); break;
    case 0x0450: AVC_WR(0x0450, val); break; case 0x0451: AVC_WR(0x0451, val); break;
    case 0x0452: AVC_WR(0x0452, val); break; case 0x0453: AVC_WR(0x0453, val); break;
    case 0x0454: AVC_WR(0x0454, val); break; case 0x0455: AVC_WR(0x0455, val); break;
    case 0x0456: AVC_WR(0x0456, val); break; case 0x0457: AVC_WR(0x0457, val); break;
    case 0x0458: AVC_WR(0x0458, val); break; case 0x0459: AVC_WR(0x0459, val); break;
    case 0x045a: AVC_WR(0x045a, val); break; case 0x045b: AVC_WR(0x045b, val); break;
    case 0x045c: AVC_WR(0x045c, val); break;
    case 0x0460: AVC_WR(0x0460, val); break; case 0x0461: AVC_WR(0x0461, val); break;
    case 0x0462: AVC_WR(0x0462, val); break; case 0x0463: AVC_WR(0x0463, val); break;
    case 0x0464: AVC_WR(0x0464, val); break; case 0x0465: AVC_WR(0x0465, val); break;
    case 0x0466: AVC_WR(0x0466, val); break; case 0x0467: AVC_WR(0x0467, val); break;
    case 0x0468: AVC_WR(0x0468, val); break; case 0x0469: AVC_WR(0x0469, val); break;
    case 0x046a: AVC_WR(0x046a, val); break; case 0x046b: AVC_WR(0x046b, val); break;
    case 0x046c: AVC_WR(0x046c, val); break;
    case 0x0470: AVC_WR(0x0470, val); break; case 0x0471: AVC_WR(0x0471, val); break;
    case 0x0472: AVC_WR(0x0472, val); break; case 0x0473: AVC_WR(0x0473, val); break;
    case 0x0474: AVC_WR(0x0474, val); break; case 0x0475: AVC_WR(0x0475, val); break;
    case 0x0476: AVC_WR(0x0476, val); break; case 0x0477: AVC_WR(0x0477, val); break;
    case 0x0478: AVC_WR(0x0478, val); break; case 0x0479: AVC_WR(0x0479, val); break;
    case 0x047a: AVC_WR(0x047a, val); break; case 0x047b: AVC_WR(0x047b, val); break;
    case 0x047c: AVC_WR(0x047c, val); break;
    case 0x0508: AVC_WR(0x0508, val); break; case 0x0509: AVC_WR(0x0509, val); break;
    case 0x050a: AVC_WR(0x050a, val); break; case 0x050b: AVC_WR(0x050b, val); break;
    case 0x050c: AVC_WR(0x050c, val); break; case 0x050d: AVC_WR(0x050d, val); break;
    case 0x050e: AVC_WR(0x050e, val); break; case 0x050f: AVC_WR(0x050f, val); break;
    case 0x0510: AVC_WR(0x0510, val); break; case 0x0511: AVC_WR(0x0511, val); break;
    case 0x0512: AVC_WR(0x0512, val); break; case 0x0513: AVC_WR(0x0513, val); break;
    case 0x0516: AVC_WR(0x0516, val); break; case 0x0517: AVC_WR(0x0517, val); break;
    case 0x0518: AVC_WR(0x0518, val); break; case 0x0519: AVC_WR(0x0519, val); break;
    case 0x051a: AVC_WR(0x051a, val); break; case 0x051b: AVC_WR(0x051b, val); break;
    case 0x051c: AVC_WR(0x051c, val); break; case 0x051d: AVC_WR(0x051d, val); break;
    case 0x051e: AVC_WR(0x051e, val); break; case 0x051f: AVC_WR(0x051f, val); break;
    case 0x0520: AVC_WR(0x0520, val); break; case 0x0521: AVC_WR(0x0521, val); break;
    case 0x0524: AVC_WR(0x0524, val); break; case 0x0525: AVC_WR(0x0525, val); break;
    case 0x0526: AVC_WR(0x0526, val); break; case 0x0527: AVC_WR(0x0527, val); break;
    case 0x0528: AVC_WR(0x0528, val); break; case 0x0529: AVC_WR(0x0529, val); break;
    case 0x052a: AVC_WR(0x052a, val); break; case 0x052b: AVC_WR(0x052b, val); break;
    case 0x052c: AVC_WR(0x052c, val); break; case 0x052d: AVC_WR(0x052d, val); break;
    case 0x052e: AVC_WR(0x052e, val); break; case 0x052f: AVC_WR(0x052f, val); break;
    case 0x0530: AVC_WR(0x0530, val); break; case 0x0531: AVC_WR(0x0531, val); break;
    case 0x0532: AVC_WR(0x0532, val); break; case 0x0533: AVC_WR(0x0533, val); break;
    case 0x0534: AVC_WR(0x0534, val); break; case 0x0535: AVC_WR(0x0535, val); break;
    case 0x0536: AVC_WR(0x0536, val); break; case 0x0537: AVC_WR(0x0537, val); break;
    case 0x0538: AVC_WR(0x0538, val); break; case 0x0539: AVC_WR(0x0539, val); break;
    case 0x053a: AVC_WR(0x053a, val); break; case 0x053b: AVC_WR(0x053b, val); break;
    case 0x053c: AVC_WR(0x053c, val); break; case 0x053d: AVC_WR(0x053d, val); break;
    case 0x053e: AVC_WR(0x053e, val); break; case 0x053f: AVC_WR(0x053f, val); break;
    case 0x0540: AVC_WR(0x0540, val); break; case 0x0541: AVC_WR(0x0541, val); break;
    case 0x0542: AVC_WR(0x0542, val); break; case 0x0543: AVC_WR(0x0543, val); break;
    default: break;
    }
}

/* Error codes (matching hardware unit identifiers) */
enum {
    AVC_ERR_NONE             = 0,
    AVC_ERR_MB_HDR_READY     = 1,
    AVC_ERR_CABAC_RES_READY  = 2,
    AVC_ERR_MB_HDR_DONE      = 3,
    AVC_ERR_CABAC_RES_DONE   = 4,
    AVC_ERR_BS_MODE_READY    = 6,
    AVC_ERR_BITREAD_READY    = 7,
    AVC_ERR_BITREAD_DONE     = 8,
    AVC_ERR_STARTCODE        = 9,
    AVC_ERR_RECON_READY      = 10,
    AVC_ERR_INTRA_PRED_READY = 11,
    AVC_ERR_INTRA_PRED_DONE  = 12,
    AVC_ERR_DMA_READY        = 13,
    AVC_ERR_MVPRED_READY     = 14,
    AVC_ERR_MVPRED_DONE      = 16,
    AVC_ERR_DRAIN_TIMEOUT    = 17,
    AVC_ERR_RESIDUAL_ERR     = 18,
    AVC_ERR_SYNTAX_ERR       = 19,
    AVC_ERR_MB_COUNT_MISMATCH = 21,
    AVC_ERR_CAVLC_RES_READY  = 22
};

/* Bank 3 bitstream modes (0x0350) */
enum {
    AVC_BS_MODE_STARTCODE = 0,
    AVC_BS_MODE_HEADER    = 1,
    AVC_BS_MODE_CABAC     = 2,
    AVC_BS_MODE_CAVLC     = 3
};

/* Slice types (normalized 0=P, 1=B, 2=I) */
enum {
    AVC_SLICE_P = 0,
    AVC_SLICE_B = 1,
    AVC_SLICE_I = 2
};

#define AVC_POLL_LIMIT 0x4000

/*
 * Encode physical address for Bank 2 Stream DMA (0x0200).
 * 0x0111 selects the 4 MiB window ((phys >> 22) << 16).
 */
static inline uint32_t avc_encode_stream_dma_addr(uint32_t phys) {
    uint32_t q = phys >> 4;
    uint32_t r = ((q & 0x7fe0u) << 1) | (q & 0x3001fu) | ((q & 0x8000u) >> 10);
    if (phys > 0x3fffffu) {
        r |= 0x40000u;
    }
    return r;
}

#endif /* OPEN_PSP_AVC_ASIC_H */
