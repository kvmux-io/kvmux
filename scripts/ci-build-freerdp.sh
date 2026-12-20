#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Builds the FreeRDP that kvmux ships on macOS and Linux, for its RDP driver: the libraries only
# (WinPR, FreeRDP, the client library), with none of the optional parts that would bring in
# other libraries. FreeRDP has the Apache License 2.0.
#
#   ci-build-freerdp.sh PREFIX
#
# FreeRDP needs OpenSSL (also Apache 2.0), which is built first, into the same PREFIX: macOS has
# none, and Linux systems have different ones (OpenSSL 3 in some, 4 in newer ones), so a build
# that ships cannot count on the system's.
#
# A Windows login needs two old ciphers, RC4 and MD4, which OpenSSL keeps in a module of its
# own that a shipped program would have to find at run time. WinPR's built-in ones are used
# instead (WITH_INTERNAL_RC4, WITH_INTERNAL_MD4).
#
# Windows gets the same from a package manager: see packaging/vcpkg.
set -euo pipefail
prefix=${1:?usage: ci-build-freerdp.sh PREFIX}
version=3.35.0
sha256=573106e98d0a5cc74d7321ac0966bc0a73a5e02f2c0acca72a2de30fbe39acb8
openssl_version=3.5.10
openssl_sha256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03

check() { # check FILE SHA256
	if command -v sha256sum > /dev/null; then echo "$2  $1" | sha256sum -c -; else echo "$2  $1" | shasum -a 256 -c -; fi
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# OpenSSL first, into the same PREFIX. On Linux its settings and the certificate authorities
# stay the system's, in /etc/ssl.
curl -fsSL "https://github.com/openssl/openssl/releases/download/openssl-$openssl_version/openssl-$openssl_version.tar.gz" -o "$work/openssl.tar.gz"
check "$work/openssl.tar.gz" $openssl_sha256
tar -xf "$work/openssl.tar.gz" -C "$work"
if [ "$(uname -s)" = Darwin ]; then
	jobs=$(sysctl -n hw.ncpu)
	openssl_dir=$prefix/ssl
	system=(-DCMAKE_INSTALL_NAME_DIR=@rpath -DWITH_MACAUDIO=OFF)
else
	jobs=$(nproc)
	openssl_dir=/etc/ssl
	system=('-DCMAKE_INSTALL_RPATH=$ORIGIN') # the libraries find each other, and OpenSSL, beside themselves
fi
(
	cd "$work/openssl-$openssl_version"
	./Configure --prefix="$prefix" --libdir=lib --openssldir="$openssl_dir" shared no-module no-tests no-apps no-docs
	make -j"$jobs"
	make install_sw
)

curl -fsSL "https://github.com/FreeRDP/FreeRDP/releases/download/$version/freerdp-$version.tar.gz" -o "$work/freerdp.tar.gz"
check "$work/freerdp.tar.gz" $sha256
tar -xf "$work/freerdp.tar.gz" -C "$work"
cmake -S "$work/freerdp-$version" -B "$work/build" -G Ninja \
	-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
	-DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF \
	-DWITH_CLIENT_COMMON=ON -DWITH_CLIENT=OFF -DWITH_CLIENT_SDL=OFF -DWITH_X11=OFF -DWITH_WAYLAND=OFF \
	-DWITH_SERVER=OFF -DWITH_SHADOW=OFF -DWITH_PROXY=OFF -DWITH_SAMPLE=OFF -DWITH_PLATFORM_SERVER=OFF \
	-DWITH_WINPR_TOOLS=OFF -DWITH_MANPAGES=OFF \
	-DWITH_FFMPEG=OFF -DWITH_SWSCALE=OFF -DWITH_DSP_FFMPEG=OFF -DWITH_VIDEO_FFMPEG=OFF -DWITH_OPENH264=OFF \
	-DWITH_CAIRO=OFF -DWITH_JPEG=OFF -DWITH_OPUS=OFF \
	-DWITH_ALSA=OFF -DWITH_PULSE=OFF -DWITH_OSS=OFF -DWITH_SNDIO=OFF \
	-DWITH_CUPS=OFF -DWITH_FUSE=OFF -DWITH_KRB5=OFF -DWITH_PCSC=OFF -DWITH_SMARTCARD_PCSC=OFF -DWITH_PKCS11=OFF \
	-DWITH_LIBSYSTEMD=OFF -DWITH_AAD=OFF -DWITH_JSON_DISABLED=ON -DWITH_WEBVIEW=OFF \
	-DWITH_INTERNAL_RC4=ON -DWITH_INTERNAL_MD4=ON \
	-DWITH_UNICODE_BUILTIN=ON -DWITH_TIMEZONE_ICU=OFF -DCHANNEL_URBDRC=OFF -DUSE_UNWIND=OFF \
	-DOPENSSL_ROOT_DIR="$prefix" \
	"${system[@]}"
cmake --build "$work/build"
cmake --install "$work/build"
