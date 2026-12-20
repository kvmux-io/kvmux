#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Builds the FFmpeg that kvmux ships on macOS: an LGPL build (no --enable-gpl, no --enable-nonfree)
# with only what kvmux uses, which is decoding H.264, H.265 and MJPEG, with VideoToolbox.
#
#   ci-build-ffmpeg-macos.sh PREFIX
#
# The libraries land in PREFIX/lib and their pkg-config files in PREFIX/lib/pkgconfig.
set -euo pipefail
prefix=${1:?usage: ci-build-ffmpeg-macos.sh PREFIX}
version=9.1
sha256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" -o "$work/ffmpeg.tar.xz"
echo "$sha256  $work/ffmpeg.tar.xz" | shasum -a 256 -c -
tar -xf "$work/ffmpeg.tar.xz" -C "$work"
cd "$work/ffmpeg-$version"
./configure --prefix="$prefix" \
	--enable-shared --disable-static --disable-programs --disable-doc \
	--disable-autodetect --disable-everything \
	--disable-avformat --disable-avdevice --disable-avfilter --disable-swresample \
	--enable-swscale \
	--enable-decoder=h264,hevc,mjpeg --enable-parser=h264,hevc,mjpeg \
	--enable-videotoolbox --enable-hwaccel=h264_videotoolbox,hevc_videotoolbox \
	--install-name-dir='@rpath'
make -j"$(sysctl -n hw.ncpu)"
make install
grep -h '^License' "$prefix"/lib/pkgconfig/libavcodec.pc 2>/dev/null || true
