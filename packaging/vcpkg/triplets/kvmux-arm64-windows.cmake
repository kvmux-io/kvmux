# SPDX-License-Identifier: Apache-2.0
# DLLs, built for release only.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_BUILD_TYPE release)
# For FreeRDP: a Windows login needs the old ciphers RC4 and MD4. With these, WinPR uses its own
# instead of OpenSSL's, which are in a module that a shipped program would have to find.
set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DWITH_INTERNAL_RC4=ON -DWITH_INTERNAL_MD4=ON)
