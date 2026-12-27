# PMPlayer Advance HP

A modernized fork of **PMPlayer Advance (2011)** by cooleyes for the Sony PlayStation Portable (PSP), upgraded with open-source Media Engine H.264 hardware decoding ([`open-psp-avc`](https://github.com/wilimini/open-psp-avc)) and **WiliMini's H.264 High Profile Media Engine decoder** (`mefp`), while preserving PPA's native playback UI and controls.

---

## Screenshots (Real PSP-3000 Hardware)

| Open-Source Full HW H.264 (`open-psp-avc`) | Native PPA OSD, Aspect Ratio & Zoom | High Profile 720×404 + External `.srt` + Dual Audio |
| :---: | :---: | :---: |
| ![open-psp-avc playback](docs/screenshots/open_avc_playback.png) | ![PPA OSD and zoom](docs/screenshots/ppa_zoom_osd.png) | ![High Profile subtitle and dual audio](docs/screenshots/hp_subtitle_dual_audio.png) |

---

## Highlights

- **Open-Source Full Hardware H.264 (Baseline & Main Profile)** via [`open-psp-avc`](https://github.com/wilimini/open-psp-avc):
  - Full AVC ASIC hardware decode on the Media Engine (CAVLC & CABAC, I/P/B slices, weighted prediction, in-loop deblocking) with zero Sony `me_t2img.img` dependency.
- **H.264 High Profile Playback** via WiliMini's hybrid ME pipeline (`mefp`):
  - SC entropy decoding + ME hardware motion compensation (`me_avc_mc`) + GE `YUV420P` rendering — plays modern High Profile MP4/MKV/FLV videos that stock PSP firmware rejects.
- **Resident ME Clock-RPC Support (`me_bridge_custom_core.prx`)**:
  - Keeps the lightweight kernel Custom Core resident on ME across playback sessions with zero EDRAM backup RAM, servicing Sony `scePowerSetClockFrequency()` IPC RPCs live both during playback and inside PPA Settings (`66 / 120 / 133 / 222 / 266 / 333 MHz`).
- **Full Native PMPlayer Advance Playback Experience (`ppa/mod/hp_play.cpp`)**:
  - Native top OSD bar (`draw_interface`), external `.srt` / `.ass` / `.ssa` / `.sub` subtitles (`gu_font` + color cycling), live multi-audio-track switching, volume boost (`0..6`), L/R/Stereo channel select, aspect ratios, 100–200% zoom, additive luminosity boost, 180° LCD flip, TV-Out interlace/progressive, seamless loop, `moviestat.dat` resume/settings persistence, and paused PNG screenshots (`ms0:/PICTURE/PPA/SNAPSHOT*.PNG`).
- **Modern PSPDEV (GCC 15) Build**:
  - Updated all original 2011 libraries (`libmp4info`, `libmkvinfo`, `libflv1info`, `libflv2mpeg4`, `opencore-amr`, `miniconv`, `i18n`) for modern `pspdev/pspdev`.

---

## Playback Controls

| Button | Action |
| :--- | :--- |
| `○` | Toggle native PPA top OSD bar (or save PNG screenshot when paused) |
| `□` | Pause / Resume |
| `△` | Exit playback and save resume position |
| `←` / `→` | Seek −10 s / +10 s |
| `×` + `←` / `→` | Seek −30 s / +30 s |
| `↑` / `↓` | Volume boost (`0..6`) |
| `L` / `R` | Luminosity boost − / + |
| `START` | Cycle aspect ratio |
| `×` + `↑` / `↓` | Zoom 100% – 200% |
| `SELECT` | Cycle audio track |
| `×` + `SELECT` | Cycle audio channel (Stereo / Left / Right) |
| `×` + `L` | Cycle external subtitle track / Off |
| `×` + `□` / `×` + `○` | Cycle subtitle font color / border color |
| `×` + `R` | Toggle seamless loop |
| `×` + `START` | Toggle 180° LCD flip |

---

## Installation

1. Download the release archive (`PPA_HP-*.zip`) or build from source.
2. Extract the `PPA_HP/` folder to `ms0:/PSP/GAME/PPA_HP/` (or `ef0:/PSP/GAME/PPA_HP/` on PSP Go).
3. Launch **PMPlayer Advance** from the PSP XMB (tested on PSP-3000 with 6.61 ARK-5).

---

## Build from Source

Requires [PSPDEV](https://pspdev.github.io/) (`psp-gcc`, `psp-g++`, `pspsdk`, `freetype`, `libpng`, `bzip2`) — or the official `pspdev/pspdev:latest` Docker image.

```sh
git clone --recursive https://github.com/wilimini/pmplayer-advance-hp.git
cd pmplayer-advance-hp

# 1. Download, verify, patch, and build pinned PSP FFmpeg into build/
bash scripts/build_ffmpeg.sh

# 2. Build all libraries, hp_decoder, me_bridge_custom_core.prx, and package EBOOT.PBP
make package \
  FFMPEG_PREFIX="$PWD/build/ffmpeg-install" \
  FFMPEG_SOURCE="$PWD/build/ffmpeg-source" \
  FFMPEG_BUILD="$PWD/build/ffmpeg-audio"
```

The ready-to-copy PSP package is written to `dist/PSP/GAME/PPA_HP/`.

---

## Credits & Licenses

- Original **PMPlayer Advance** (2006–2011) by cooleyes (`DavisDev/pmplayer-advance`), GPLv2.
- **[`open-psp-avc`](https://github.com/wilimini/open-psp-avc)** — Open-source PSP Media Engine H.264/AVC hardware decoder, MIT.
- **WiliMini** — Media Engine H.264 High Profile decoder (`mefp`) & `GeYuvRenderer`.
- **[`psp-media-engine-custom-core`](https://github.com/mcidclan/psp-media-engine-custom-core)** by mcidclan — Media Engine bootstrap & mapping, MIT.
