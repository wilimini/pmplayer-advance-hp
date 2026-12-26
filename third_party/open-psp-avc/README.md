# open-psp-avc

**Open-source PlayStation Portable (PSP) Media Engine (ME) H.264/AVC Hardware Decoder Firmware.**

`open-psp-avc` drives the PSP Allegrex Media Engine's dedicated AVC ASIC (`Banks 0x00xx..0x05xx`) directly from ME Custom Core, with **zero dependency on Sony's proprietary `me_t2img.img` / `meimg.img` firmware binaries** or `sceMpeg` / `sceVideocodec`.

## Architecture

| Module | Hardware Bank(s) | Responsibility |
| --- | --- | --- |
| `src/avc_asic.h` | `0x00xx`–`0x05xx` | Allegrex ME custom instructions (`0x68e2xxxx` / `0xb0e2xxxx`), register definitions, DMA address encoding |
| `src/avc_edram.c` | `0x01xx`, `0x0403..0x041a` | EDRAM DPB pool allocation (Slim Mode 5 4 MiB / Phat Mode 0 2 MiB) and 4-bank tiled-to-linear YUV420P detiling |
| `src/avc_bs.c` | `0x02xx`, `0x0350..0x0371` | Stream DMA, hardware NAL start-code search, and RBSP `u(n)`/`ue(v)`/`se(v)` bit reader |
| `src/avc_headers.c` | `0x0360..0x0364` | SPS, PPS, Slice Header, RPLR, Prediction Weight Table, and MMCO parsers |
| `src/avc_dpb.c` | Software DPB | POC derivation (types 0/1/2), Reference Picture Lists (L0/L1), RPLR, Sliding Window & MMCO, display-order output queue |
| `src/avc_slice_hw.c` | `0x03xx`, `0x04xx`, `0x05xx` | Pipelined hardware MB loop: CABAC & CAVLC MB headers/residuals, Intra4x4/16x16/I_PCM, MV prediction (incl. B-Direct), explicit/implicit weighted prediction, in-loop deblocking, and `0x0002` pipeline drain |
| `src/open_avc.c` | `0x00xx` + ME clocks | Top-level `open_avc_*` API, ME clock/power reset & clean register restore |

## Features

- **Zero libc / zero Sony firmware** on the ME core (`libopen_psp_avc.a` is ~49 KB)
- **Baseline & Main Profile** H.264/AVC: both **CAVLC** (`0x0350 = 3`) and **CABAC** (`0x0350 = 2`)
- **I, P, and B slices** with up to 3 active reference frames + 1 current frame (4 frames / 8 field slots in Slim Mode 5 EDRAM)
- **Coexists cleanly with High Profile software/hybrid ME decoders** on the same Custom Core without Sony `me_t2img.img` EDRAM overwrite conflicts

## Build

Requires a PSPDEV toolchain (`psp-gcc`, `psp-ar`, `psp-fixup-imports`, `psp-prxgen`):

```sh
make all
```

Outputs:
- `build/libopen_psp_avc.a` — standalone static firmware library
- `build/hw_verify.prx` — PSP-3000 hardware verification PRX

## Hardware Verification

Stage an Annex-B `.h264` bitstream and run `hw_verify.prx` on PSP-3000 via PSPLink, then compare `out.yuv` against FFmpeg reference output with `tests/compare_yuv.py`.
