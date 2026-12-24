#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Builds the libssh that kvmux ships on macOS and Linux, for its SSH driver: the client side
# only, as a shared library. libssh has the LGPL 2.1. Its file transfer part (SFTP), which kvmux
# does not use, stays in: a system's FFmpeg may want it from whichever libssh is found first.
#
#   ci-build-libssh.sh PREFIX
#
# It needs OpenSSL, and takes the one scripts/ci-build-freerdp.sh built into the same PREFIX,
# so run that first.
#
# Windows gets the same from a package manager: see packaging/vcpkg.
set -euo pipefail
prefix=${1:?usage: ci-build-libssh.sh PREFIX}
version=0.12.2
sha256=49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f

check() { # check FILE SHA256
	if command -v sha256sum > /dev/null; then echo "$2  $1" | sha256sum -c -; else echo "$2  $1" | shasum -a 256 -c -; fi
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL "https://www.libssh.org/files/${version%.*}/libssh-$version.tar.xz" -o "$work/libssh.tar.xz"
check "$work/libssh.tar.xz" $sha256
tar -xf "$work/libssh.tar.xz" -C "$work"
if [ "$(uname -s)" = Darwin ]; then
	system=(-DCMAKE_INSTALL_NAME_DIR=@rpath)
else
	system=('-DCMAKE_INSTALL_RPATH=$ORIGIN') # it finds OpenSSL beside itself
fi
cmake -S "$work/libssh-$version" -B "$work/build" -G Ninja \
	-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
	-DBUILD_SHARED_LIBS=ON -DWITH_SERVER=OFF -DWITH_PCAP=OFF -DWITH_EXAMPLES=OFF \
	-DWITH_GSSAPI=OFF -DWITH_NACL=OFF -DWITH_ZLIB=OFF -DWITH_FIDO2=OFF -DUNIT_TESTING=OFF \
	-DCMAKE_REQUIRE_FIND_PACKAGE_OpenSSL=ON -DOPENSSL_ROOT_DIR="$prefix" \
	"${system[@]}"
cmake --build "$work/build"
cmake --install "$work/build"
