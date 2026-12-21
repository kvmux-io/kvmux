# SPDX-License-Identifier: Apache-2.0
# Provides the imported target kvmux::zlib: zlib's decompressor, for the compressed encodings of
# VNC. zlib has its own permissive licence.
#
# macOS and Linux: the system's zlib. Windows has none, so the few files of zlib that
# decompress are downloaded at configure time and built into kvmux.

add_library(kvmux_zlib INTERFACE)
add_library(kvmux::zlib ALIAS kvmux_zlib)

if(WIN32)
	enable_language(C) # zlib is C; the rest of kvmux is not
	include(FetchContent)
	# SOURCE_SUBDIR names a folder that is not there: only the sources are wanted, not zlib's
	# own build, which makes a DLL, examples and install rules.
	FetchContent_Declare(kvmux_zlib_source
		URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
		URL_HASH SHA256=9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
		DOWNLOAD_EXTRACT_TIMESTAMP TRUE
		SOURCE_SUBDIR kvmux-does-not-build-this)
	FetchContent_MakeAvailable(kvmux_zlib_source)
	set(_kvmux_zlib ${kvmux_zlib_source_SOURCE_DIR})
	# For whoever uses it: these headers must come before any other zlib.h on the include path
	# (a package manager's, written for its DLL), or the functions are looked for in a DLL.
	set(KVMUX_ZLIB_INCLUDE ${_kvmux_zlib})
	add_library(kvmux_inflate STATIC
		${_kvmux_zlib}/inflate.c ${_kvmux_zlib}/inftrees.c ${_kvmux_zlib}/inffast.c
		${_kvmux_zlib}/adler32.c ${_kvmux_zlib}/crc32.c ${_kvmux_zlib}/zutil.c)
	target_include_directories(kvmux_inflate SYSTEM PUBLIC ${_kvmux_zlib})
	if(MSVC)
		target_compile_options(kvmux_inflate PRIVATE /W0)
	endif()
	target_link_libraries(kvmux_zlib INTERFACE kvmux_inflate)
else()
	find_package(ZLIB REQUIRED)
	target_link_libraries(kvmux_zlib INTERFACE ZLIB::ZLIB)
endif()
