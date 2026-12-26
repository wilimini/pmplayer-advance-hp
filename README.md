# PMPlayer Advance HP

A modernized fork of **PMPlayer Advance (2011)** by cooleyes, extended with **WiliMini's Media Engine H.264 High Profile decoder** (`me_bridge_custom_core.prx` + HW-MC + uncached 32-bit writeback + GE YUV420P rendering).

## What's New Over 2011 PMPlayer Advance

1. **Modern PSPDEV (GCC 15) build**: Fixed legacy `-fPIC` / `-mno-crt0`, `libpng 1.6`, `ScePspDateTime`, `-fno-common`, and `-lbz2` compatibility across all original PPA libraries and modules.
2. **WiliMini Media Engine H.264 High Profile decoder (`hp_decoder/`)**:
   - Integrates WiliMini's `decoder/` (`libpspvideo`, `me_frame_pipeline`, `mefp_recon`, `me_avc_mc`, `vfpu_dsp`, `audio_vfpu`) and `psp-media-engine-custom-core` kernel bridge (`me_bridge_custom_core.prx`).
   - Renders decoded `YUV420P` frames directly on PSP GE via `GeYuvRenderer` (`ppa/mod/hp_play.cpp`) with a minimal translucent playback OSD.
3. **Automatic High Profile detection & fallback (`ppa/player.cpp`)**:
   - Loads `me_bridge_custom_core.prx` at startup alongside `cooleyesBridge.prx`.
   - Probes MP4 / MKV / FLV video streams (`hp_file_needs_high_profile`) and automatically routes **H.264 High Profile** (`profile_idc >= 100`) to `hp_play()`.
   - Keeps PPA's original Sony `sceVideocodec` path for Baseline/Main streams, with automatic fallback to `hp_play()` if `sceVideocodec` rejects a file.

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
