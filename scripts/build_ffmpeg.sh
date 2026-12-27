#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_ROOT="${BUILD_ROOT:-$ROOT_DIR/build}"
FFMPEG_REV="b1a4534186ca51b0457579fc05a5739eb2cc45cd"
FFMPEG_SHA256="ba1ecdb61b542ac3a1285c5cf3543b7f76d77c1f513070d6a4c7b3c977a77f18"
FFMPEG_URL="https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/${FFMPEG_REV}"

DOWNLOAD_DIR="$BUILD_ROOT/downloads"
ARCHIVE="$DOWNLOAD_DIR/ffmpeg-${FFMPEG_REV}.tar.gz"
SRC_DIR="$BUILD_ROOT/ffmpeg-source"
OBJ_DIR="$BUILD_ROOT/ffmpeg-audio"
PREFIX_DIR="$BUILD_ROOT/ffmpeg-install"
PATCH_ROOT="$ROOT_DIR/hp_decoder/ffmpeg_recipe"

if [[ -f "$PREFIX_DIR/lib/libavcodec.a" && -f "$OBJ_DIR/config.h" && -d "$SRC_DIR/libavcodec" ]]; then
  echo "[build_ffmpeg] Using existing FFmpeg install at $PREFIX_DIR"
  exit 0
fi

mkdir -p "$DOWNLOAD_DIR" "$OBJ_DIR" "$PREFIX_DIR"

if [[ ! -f "$ARCHIVE" ]]; then
  echo "[build_ffmpeg] Downloading FFmpeg ${FFMPEG_REV}..."
  curl -fL --retry 3 -o "$ARCHIVE" "$FFMPEG_URL"
fi

echo "${FFMPEG_SHA256}  ${ARCHIVE}" | sha256sum -c -

rm -rf "$SRC_DIR"
mkdir -p "$SRC_DIR"
tar -xzf "$ARCHIVE" --strip-components=1 -C "$SRC_DIR"

PATCHES=(
  "$PATCH_ROOT/ffmpeg/0001-psp-sampled-h264-profile.patch"
  "$PATCH_ROOT/ffmpeg-psp-tx-tables.patch"
  "$PATCH_ROOT/ffmpeg/0002-psp-cabac-movn.patch"
  "$PATCH_ROOT/ffmpeg/0003-psp-approximate-reconstruction.patch"
  "$PATCH_ROOT/ffmpeg/0004-psp-me-frame-pipeline.patch"
  "$PATCH_ROOT/ffmpeg/0005-psp-mov-prune-consumed-fragments.patch"
  "$PATCH_ROOT/ffmpeg/0007-psp-sc-cabac-and-cache-opt.patch"
  "$PATCH_ROOT/ffmpeg/0008-psp-mov-index-filter.patch"
)

for p in "${PATCHES[@]}"; do
  echo "[build_ffmpeg] Applying $(basename "$p")..."
  patch -d "$SRC_DIR" -p1 -N < "$p"
done

NPROC="$(nproc 2>/dev/null || echo 4)"
cd "$OBJ_DIR"
"$SRC_DIR/configure" \
  --prefix="$PREFIX_DIR" \
  --enable-cross-compile --target-os=none --arch=mips --cpu=allegrex \
  --cross-prefix=psp- --disable-asm --disable-autodetect \
  --disable-programs --disable-doc --disable-debug --disable-network \
  --disable-avdevice --disable-avfilter --disable-postproc \
  --disable-swscale --disable-swresample --disable-pthreads \
  --disable-everything --enable-decoder=h264,aac,mp3,mp2,ac3,vorbis,pcm_s16le,pcm_s16be \
  --enable-parser=h264 --enable-demuxer=mov,matroska,flv --enable-protocol=file \
  --extra-cflags="-O3 -G0 -Wno-error=incompatible-pointer-types -DPSP_CABAC_MOVN=1" \
  --extra-ldflags="-G0" --pkg-config=/usr/bin/false

make -j"$NPROC"
make install
echo "[build_ffmpeg] Done: $PREFIX_DIR"
