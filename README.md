# PMPlayer Advance HP

A modernized fork of **PMPlayer Advance (2011)** by cooleyes, extended with **WiliMini's Media Engine H.264 High Profile decoder** (`me_bridge_custom_core.prx` + HW-MC + uncached 32-bit writeback + GE YUV420P rendering).

## What's New Over 2011 PMPlayer Advance

1. **Modern PSPDEV (GCC 15) build**: Fixed legacy `-fPIC` / `-mno-crt0`, `libpng 1.6`, `ScePspDateTime`, `-fno-common`, and `-lbz2` compatibility across all original PPA libraries and modules.
2. **Unified Open Media Engine H.264 Backend (`hp_decoder/`)**:
   - **Baseline / Main Profile H.264**: Decoded with full hardware AVC acceleration on the Media Engine via `open-psp-avc`.
   - **High Profile H.264**: Decoded via WiliMini's hybrid Media Engine pipeline (`me_frame_pipeline` + `mefp_recon` + `me_avc_mc` hardware motion compensation + GE `YUV420P` rendering).
   - **Resident ME Clock-RPC Support (`me_bridge_custom_core.prx`)**: Keeps the lightweight kernel Custom Core resident on the Media Engine across playback sessions with zero EDRAM backup RAM, servicing Sony `scePowerSetClockFrequency()` IPC RPCs (`cmd 0x007`, `0x187`, `0x186`, `0x183`/`0x184`) live both during playback and in PPA menus/Settings.
3. **Full Native PMPlayer Advance Playback UX (`ppa/mod/hp_play.cpp`)**:
   - Retains original PPA keybindings (`pad.png`), native top OSD bar (`draw_interface`), external `.srt`/`.ass`/`.ssa`/`.sub` subtitles (`gu_font` + font/border color cycling), live multi-audio-track switching (`SELECT`), volume boost (`0..6`), L/R/Stereo channel select (`×+SELECT`), aspect ratios (`START`), 100–200% zoom (`×+↑/↓`), luminosity boost (`L/R`), 180° LCD flip (`×+START`), TV-Out interlace/progressive, seamless loop (`×+R`), `moviestat.dat` resume/settings persistence, and paused PNG screenshots (`○` -> `ms0:/PICTURE/PPA/SNAPSHOT*.PNG`).

## Build

Requires PSPDEV (`psp-gcc`, `psp-g++`, `pspsdk`, `freetype`, `libpng`, `bzip2`) and WiliMini's patched PSP FFmpeg build (recipe & patches included in `hp_decoder/ffmpeg_recipe/`).

```sh
make \
  FFMPEG_PREFIX=/path/to/ffmpeg-install \
  FFMPEG_SOURCE=/path/to/ffmpeg-source \
  FFMPEG_BUILD=/path/to/ffmpeg-build
```

The staged PSP package is written to `dist/PSP/GAME/PPA_HP/`.

## Credits & Licenses

- Original **PMPlayer Advance** (2006–2011) by cooleyes (`DavisDev/pmplayer-advance`), GPLv2.
- **WiliMini** Media Engine H.264 High Profile decoder & `GeYuvRenderer`.
- **psp-media-engine-custom-core** (Media Engine bootstrap/mapping).
