#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Builds the FFmpeg that kvmux ships: an LGPL build (no --enable-gpl, no --enable-nonfree) with
# only what kvmux uses. That is decoding H.264, H.265 and MJPEG, on the GPU where the system
# has a way: VideoToolbox on macOS, VA-API on Linux, Direct3D 11 and DXVA2 on Windows. And for
# recordings: writing Matroska and MP4 files, and compressing pictures with the system's own
# H.264 encoder (VideoToolbox, VA-API, Media Foundation), with MPEG-4 where that is missing,
# and with Ut Video for recordings that lose nothing. And sound: decoding Opus, which KVMs
# send (FFmpeg's decoder for it needs libswresample), and AAC or plain samples for recordings.
# None of it needs the GPL parts.
#
#   ci-build-ffmpeg.sh PREFIX [x64|arm64]
#
# macOS and Linux: the libraries land in PREFIX/lib, their pkg-config files in
# PREFIX/lib/pkgconfig. Linux needs nasm and the headers of libva and libdrm.
#
# Windows: run it in an MSYS2 shell that has make, diffutils, nasm and perl, started from a
# Visual Studio command prompt for the processor named (x64 when left out), so that cl is on
# the path. The DLLs land in PREFIX/bin and their import libraries in PREFIX/lib.
set -euo pipefail
prefix=${1:?usage: ci-build-ffmpeg.sh PREFIX [x64|arm64]}
arch=${2:-x64}
version=9.1
sha256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
# For the Windows ARM64 build: turns FFmpeg's assembly into what Microsoft's assembler reads.
gas_commit=ac1836309c2e77023c228b7184485597286289d3
gas_sha256=7124d70cdecba7c5612f9a71fbf3f28514dd9c2ca3022f58ad793f88bb925fcf

check() { # check FILE SHA256
	if command -v sha256sum > /dev/null; then echo "$2  $1" | sha256sum -c -; else echo "$2  $1" | shasum -a 256 -c -; fi
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" -o "$work/ffmpeg.tar.xz"
check "$work/ffmpeg.tar.xz" $sha256
tar -xf "$work/ffmpeg.tar.xz" -C "$work"

case "$(uname -s)" in
Darwin)
	jobs=$(sysctl -n hw.ncpu)
	system=(--enable-videotoolbox --enable-hwaccel=h264_videotoolbox,hevc_videotoolbox --enable-encoder=h264_videotoolbox
		--install-name-dir=@rpath)
	;;
Linux)
	jobs=$(nproc)
	system=(--enable-vaapi --enable-libdrm --enable-hwaccel=h264_vaapi,hevc_vaapi,mjpeg_vaapi --enable-encoder=h264_vaapi)
	;;
MSYS*|MINGW*)
	jobs=$(nproc)
	# MSYS2 has a program named link of its own; Microsoft's must come first.
	PATH="$(dirname "$(command -v cl)"):$PATH"
	system=(--toolchain=msvc --target-os=win32 --enable-d3d11va --enable-dxva2
		--enable-hwaccel=h264_d3d11va,h264_d3d11va2,hevc_d3d11va,hevc_d3d11va2,h264_dxva2,hevc_dxva2
		--enable-mediafoundation --enable-encoder=h264_mf)
	if [ "$arch" = arm64 ]; then
		mkdir "$work/tools"
		curl -fsSL "https://raw.githubusercontent.com/FFmpeg/gas-preprocessor/$gas_commit/gas-preprocessor.pl" -o "$work/tools/gas-preprocessor.pl"
		check "$work/tools/gas-preprocessor.pl" $gas_sha256
		chmod +x "$work/tools/gas-preprocessor.pl"
		PATH="$work/tools:$PATH"
		system+=(--arch=aarch64 --enable-cross-compile)
	else
		system+=(--arch=x86_64)
	fi
	;;
*)
	echo "ci-build-ffmpeg.sh: no rules for $(uname -s)"; exit 1
	;;
esac

cd "$work/ffmpeg-$version"
./configure --prefix="$prefix" \
	--enable-shared --disable-static --disable-programs --disable-doc \
	--disable-autodetect --disable-everything \
	--disable-avdevice --disable-avfilter \
	--enable-swscale --enable-swresample \
	--enable-decoder=h264,hevc,mjpeg,opus --enable-parser=h264,hevc,mjpeg \
	--enable-muxer=matroska,mp4 --enable-protocol=file --enable-encoder=mpeg4,utvideo,aac,pcm_s16le \
	"${system[@]}" || { tail -40 ffbuild/config.log; exit 1; }
make -j"$jobs"
make install
# Microsoft's toolchain leaves the import libraries beside the DLLs; kvmux's build looks in lib.
if [ -f "$prefix/bin/avcodec.lib" ]; then
	mkdir -p "$prefix/lib"
	mv "$prefix"/bin/*.lib "$prefix/lib/"
fi
grep -h '^License' ffbuild/config.mak config.h 2>/dev/null || grep -h 'FFMPEG_LICENSE' config.h || true
