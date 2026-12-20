# Provides the imported target kvmux::ffmpeg (libavcodec, libavutil, libswscale).
# Only LGPL builds of FFmpeg, linked dynamically. Decoding needs nothing from the GPL parts.
#
# Windows: unless KVMUX_FFMPEG_DIR names an unpacked build (with include/, lib/, bin/),
# a prebuilt LGPL shared build is downloaded at configure time, for x64 or for ARM64.
# macOS and Linux: the system packages, found with pkg-config.

set(KVMUX_FFMPEG_DIR "" CACHE PATH "Unpacked FFmpeg build (include/, lib/, bin/); Windows only")
# The package for the processor this build is for: x64, or ARM64.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
	set(KVMUX_FFMPEG_WIN_ARCH winarm64)
else()
	set(KVMUX_FFMPEG_WIN_ARCH win64)
endif()
set(KVMUX_FFMPEG_WIN_URL
	"https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n9.1-latest-${KVMUX_FFMPEG_WIN_ARCH}-lgpl-shared-9.1.zip"
	CACHE STRING "Prebuilt LGPL shared FFmpeg for Windows")

add_library(kvmux_ffmpeg INTERFACE)
add_library(kvmux::ffmpeg ALIAS kvmux_ffmpeg)

if(WIN32)
	if(NOT KVMUX_FFMPEG_DIR)
		include(FetchContent)
		FetchContent_Declare(kvmux_ffmpeg_prebuilt URL ${KVMUX_FFMPEG_WIN_URL} DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
		FetchContent_MakeAvailable(kvmux_ffmpeg_prebuilt)
		set(KVMUX_FFMPEG_DIR ${kvmux_ffmpeg_prebuilt_SOURCE_DIR} CACHE PATH "" FORCE)
	endif()
	target_include_directories(kvmux_ffmpeg INTERFACE ${KVMUX_FFMPEG_DIR}/include)
	target_link_libraries(kvmux_ffmpeg INTERFACE
		${KVMUX_FFMPEG_DIR}/lib/avcodec.lib ${KVMUX_FFMPEG_DIR}/lib/avutil.lib ${KVMUX_FFMPEG_DIR}/lib/swscale.lib)
	file(GLOB KVMUX_FFMPEG_DLLS
		${KVMUX_FFMPEG_DIR}/bin/avcodec-*.dll ${KVMUX_FFMPEG_DIR}/bin/avutil-*.dll
		${KVMUX_FFMPEG_DIR}/bin/swscale-*.dll ${KVMUX_FFMPEG_DIR}/bin/swresample-*.dll)
else()
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(KVMUX_FFMPEG_PC REQUIRED IMPORTED_TARGET libavcodec libavutil libswscale)
	target_link_libraries(kvmux_ffmpeg INTERFACE PkgConfig::KVMUX_FFMPEG_PC)
	set(KVMUX_FFMPEG_DLLS "")
endif()

# Makes a target's executable runnable from its build folder on Windows: copies the FFmpeg DLLs
# next to it, and lets windeployqt add the Qt DLLs and plugins. Nothing on other systems.
function(kvmux_deploy_runtime target)
	foreach(dll IN LISTS KVMUX_FFMPEG_DLLS)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different ${dll} $<TARGET_FILE_DIR:${target}>)
	endforeach()
	if(WIN32 AND TARGET Qt6::windeployqt)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND Qt6::windeployqt --no-translations --no-compiler-runtime --no-system-d3d-compiler
				--no-opengl-sw $<TARGET_FILE:${target}>
			VERBATIM)
	endif()
endfunction()
