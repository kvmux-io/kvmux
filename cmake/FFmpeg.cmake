# SPDX-License-Identifier: Apache-2.0
# Provides the imported target kvmux::ffmpeg (libavcodec, libavformat, libavutil, libswscale).
# Only LGPL builds of FFmpeg, linked dynamically. Neither decoding nor recording needs anything
# from the GPL parts.
#
# Windows: unless KVMUX_FFMPEG_DIR names an unpacked build (with include/, lib/, bin/),
# a prebuilt LGPL shared build is downloaded at configure time, for x64 or for ARM64.
# macOS and Linux: found with pkg-config, so the system packages, or a build of one's own
# that PKG_CONFIG_PATH names.
#
# The builds that ship use a small FFmpeg made by scripts/ci-build-ffmpeg.sh, on every system.

set(KVMUX_FFMPEG_DIR "" CACHE PATH "Unpacked FFmpeg build (include/, lib/, bin/); Windows only")
# The package for the processor this build is for: x64, or ARM64. One dated build, checked by
# its hash, so that every build of kvmux gets the same FFmpeg. To move to a newer one, take a
# month's last build (those are kept for about two years) and its hashes from the release page.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
	set(KVMUX_FFMPEG_WIN_ARCH winarm64)
	set(_kvmux_ffmpeg_hash 91171f33f07b04caa67289f8b84f95f67f33ced6a508def30188d635eb081a8e)
else()
	set(KVMUX_FFMPEG_WIN_ARCH win64)
	set(_kvmux_ffmpeg_hash 6a8af335105d39a89a4314b03d913e5e2d37a54301ba3c88e9d4a02b04fdced7)
endif()
set(KVMUX_FFMPEG_WIN_URL
	"https://github.com/BtbN/FFmpeg-Builds/releases/download/autobuild-2026-11-30-12-45/ffmpeg-n9.1-7-gb19b76de55-${KVMUX_FFMPEG_WIN_ARCH}-lgpl-shared-9.1.zip"
	CACHE STRING "Prebuilt LGPL shared FFmpeg for Windows")
set(KVMUX_FFMPEG_WIN_SHA256 ${_kvmux_ffmpeg_hash} CACHE STRING "SHA-256 of that file; empty: not checked")

add_library(kvmux_ffmpeg INTERFACE)
add_library(kvmux::ffmpeg ALIAS kvmux_ffmpeg)

if(WIN32)
	if(NOT KVMUX_FFMPEG_DIR)
		include(FetchContent)
		set(_kvmux_ffmpeg_check "")
		if(KVMUX_FFMPEG_WIN_SHA256)
			set(_kvmux_ffmpeg_check URL_HASH SHA256=${KVMUX_FFMPEG_WIN_SHA256})
		endif()
		FetchContent_Declare(kvmux_ffmpeg_prebuilt URL ${KVMUX_FFMPEG_WIN_URL} ${_kvmux_ffmpeg_check} DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
		FetchContent_MakeAvailable(kvmux_ffmpeg_prebuilt)
		set(KVMUX_FFMPEG_DIR ${kvmux_ffmpeg_prebuilt_SOURCE_DIR} CACHE PATH "" FORCE)
	endif()
	target_include_directories(kvmux_ffmpeg INTERFACE ${KVMUX_FFMPEG_DIR}/include)
	target_link_libraries(kvmux_ffmpeg INTERFACE
		${KVMUX_FFMPEG_DIR}/lib/avcodec.lib ${KVMUX_FFMPEG_DIR}/lib/avformat.lib ${KVMUX_FFMPEG_DIR}/lib/avutil.lib
		${KVMUX_FFMPEG_DIR}/lib/swscale.lib)
	file(GLOB KVMUX_FFMPEG_DLLS
		${KVMUX_FFMPEG_DIR}/bin/avcodec-*.dll ${KVMUX_FFMPEG_DIR}/bin/avformat-*.dll ${KVMUX_FFMPEG_DIR}/bin/avutil-*.dll
		${KVMUX_FFMPEG_DIR}/bin/swscale-*.dll ${KVMUX_FFMPEG_DIR}/bin/swresample-*.dll)
else()
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(KVMUX_FFMPEG_PC REQUIRED IMPORTED_TARGET libavcodec libavformat libavutil libswscale)
	target_link_libraries(kvmux_ffmpeg INTERFACE PkgConfig::KVMUX_FFMPEG_PC)
	set(KVMUX_FFMPEG_DLLS "")
endif()

# The compiler's own runtime DLLs (MSVC: vcruntime140.dll and the like). A Windows without them
# refuses to start the program, with no message, so they go beside it too. They are taken from
# the redistributable folder the Visual Studio command prompt names (VCToolsRedistDir).
set(KVMUX_RUNTIME_DLLS "")
if(MSVC AND DEFINED ENV{VCToolsRedistDir})
	if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
		set(_kvmux_crt_arch arm64)
	else()
		set(_kvmux_crt_arch x64)
	endif()
	file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" _kvmux_redist)
	file(GLOB KVMUX_RUNTIME_DLLS "${_kvmux_redist}/${_kvmux_crt_arch}/Microsoft.VC*.CRT/*.dll")
endif()
if(MSVC AND NOT KVMUX_RUNTIME_DLLS)
	message(STATUS "kvmux: the compiler's runtime DLLs were not found; the build runs only where they are installed")
endif()

# Makes a target's executable runnable from its build folder on Windows, also on a machine with
# nothing installed: copies the FFmpeg DLLs (and FreeRDP's, libdatachannel's and libssh's, when they are built in) and the
# compiler's runtime next to it, and lets
# windeployqt add the Qt DLLs and plugins. Nothing on other systems.
function(kvmux_deploy_runtime target)
	foreach(dll IN LISTS KVMUX_RUNTIME_DLLS)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different ${dll} $<TARGET_FILE_DIR:${target}>)
	endforeach()
	set(_kvmux_dlls ${KVMUX_FFMPEG_DLLS} ${KVMUX_FREERDP_DLLS} ${KVMUX_WEBRTC_DLLS} ${KVMUX_SSH_DLLS})
	list(REMOVE_DUPLICATES _kvmux_dlls)
	foreach(dll IN LISTS _kvmux_dlls)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different ${dll} $<TARGET_FILE_DIR:${target}>)
	endforeach()
	if(WIN32 AND TARGET Qt6::windeployqt)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND Qt6::windeployqt --no-translations --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler
				--no-opengl-sw --skip-plugin-types multimedia $<TARGET_FILE:${target}>
			VERBATIM)
	endif()
endfunction()
