# SPDX-License-Identifier: Apache-2.0
# Provides the imported target kvmux::vterm: libvterm, which keeps the screen of a text console
# (what the escape sequences of a terminal mean). MIT licence. No system has it as a matter of
# course, so its few files are downloaded at configure time and built into kvmux, on every system.

enable_language(C) # libvterm is C; the rest of kvmux is not
include(FetchContent)
# SOURCE_SUBDIR names a folder that is not there: only the sources are wanted, not libvterm's
# own build, which is a Makefile for libtool.
FetchContent_Declare(kvmux_vterm_source
	URL https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz
	URL_HASH SHA256=09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
	SOURCE_SUBDIR kvmux-does-not-build-this)
FetchContent_MakeAvailable(kvmux_vterm_source)
set(_kvmux_vterm ${kvmux_vterm_source_SOURCE_DIR})
add_library(kvmux_vterm STATIC
	${_kvmux_vterm}/src/encoding.c ${_kvmux_vterm}/src/keyboard.c ${_kvmux_vterm}/src/mouse.c
	${_kvmux_vterm}/src/parser.c ${_kvmux_vterm}/src/pen.c ${_kvmux_vterm}/src/screen.c
	${_kvmux_vterm}/src/state.c ${_kvmux_vterm}/src/unicode.c ${_kvmux_vterm}/src/vterm.c)
set_target_properties(kvmux_vterm PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
target_include_directories(kvmux_vterm SYSTEM PUBLIC ${_kvmux_vterm}/include)
if(MSVC)
	target_compile_options(kvmux_vterm PRIVATE /W0)
	target_compile_definitions(kvmux_vterm PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
	target_compile_options(kvmux_vterm PRIVATE -w)
endif()
add_library(kvmux::vterm ALIAS kvmux_vterm)
