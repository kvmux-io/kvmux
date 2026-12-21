#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Builds the libdatachannel that kvmux ships on macOS and Linux: the WebRTC library behind the
# sound of KVMs that send it that way. Media transport only; its WebSocket part is left out.
# libdatachannel and libjuice have the MPL 2.0, libSRTP and usrsctp a BSD licence, plog the MIT
# licence; they are inside the one library this makes.
#
#   ci-build-libdatachannel.sh PREFIX
#
# It needs OpenSSL, and takes the one scripts/ci-build-freerdp.sh built into the same PREFIX,
# so run that first.
#
# The source comes from git, with the libraries it carries along. The commit is named here:
# git's own hashes then stand for every file of it, and of the libraries it names.
#
# Windows gets the same from a package manager: see packaging/vcpkg.
set -euo pipefail
prefix=${1:?usage: ci-build-libdatachannel.sh PREFIX}
version=0.25.0
commit=af4d275e6a61ba3da7ed83dec8d2edb63f51a2bc

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
git clone --quiet --depth 1 --branch "v$version" --recurse-submodules --shallow-submodules \
	https://github.com/paullouisageneau/libdatachannel.git "$work/src"
found=$(git -C "$work/src" rev-parse HEAD)
if [ "$found" != "$commit" ]; then
	echo "ci-build-libdatachannel.sh: v$version is $found, not $commit"; exit 1
fi
if [ "$(uname -s)" = Darwin ]; then
	system=(-DCMAKE_INSTALL_NAME_DIR=@rpath)
else
	system=('-DCMAKE_INSTALL_RPATH=$ORIGIN') # it finds OpenSSL beside itself
fi
cmake -S "$work/src" -B "$work/build" -G Ninja \
	-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
	-DNO_WEBSOCKET=ON -DNO_EXAMPLES=ON -DNO_TESTS=ON -DUSE_GNUTLS=OFF -DUSE_NICE=OFF \
	-DOPENSSL_ROOT_DIR="$prefix" \
	"${system[@]}"
cmake --build "$work/build"
cmake --install "$work/build"
