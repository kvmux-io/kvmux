# SPDX-License-Identifier: Apache-2.0
# Provides the imported target kvmux::freerdp and sets KVMUX_HAVE_RDP, when FreeRDP 3 is found.
# FreeRDP (Apache-2.0) is what the RDP driver is built on. It is optional: without it kvmux
# builds as before, with no "Windows Remote Desktop" device type.
#
# Linux and macOS: the system packages (freerdp3-dev; Homebrew's freerdp), or a build of one's
# own, as scripts/ci-build-freerdp.sh makes for the builds that ship.
# Windows: a FreeRDP 3 build from a package manager (packaging/vcpkg has what vcpkg needs) or
# from source.
# A build of one's own is found when the environment variable KVMUX_FREERDP_DIR, or
# CMAKE_PREFIX_PATH, names its folder: the one with bin/, lib/ and share/. On Windows the DLLs
# in its bin/ are copied beside the programs.

set(KVMUX_RDP "AUTO" CACHE STRING "The RDP driver, which needs FreeRDP 3: AUTO (when it is found), ON or OFF")
set_property(CACHE KVMUX_RDP PROPERTY STRINGS AUTO ON OFF)

set(KVMUX_HAVE_RDP OFF)
set(KVMUX_FREERDP_DLLS "")
if(NOT KVMUX_RDP STREQUAL "OFF")
	find_package(WinPR 3 CONFIG QUIET)
	find_package(FreeRDP 3 CONFIG QUIET)
	find_package(FreeRDP-Client 3 CONFIG QUIET)
	if(TARGET winpr AND TARGET freerdp AND TARGET freerdp-client)
		set(KVMUX_HAVE_RDP ON)
		add_library(kvmux_freerdp INTERFACE)
		add_library(kvmux::freerdp ALIAS kvmux_freerdp)
		target_link_libraries(kvmux_freerdp INTERFACE freerdp-client freerdp winpr)
		if(WIN32)
			# A package there has only release and debug builds: release for the others.
			set_target_properties(freerdp-client freerdp winpr PROPERTIES
				MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release MAP_IMPORTED_CONFIG_MINSIZEREL Release)
			# FreeRDP's own DLLs and the ones they need (OpenSSL, zlib...) lie together.
			get_target_property(_kvmux_freerdp_dll freerdp IMPORTED_LOCATION_RELEASE)
			if(_kvmux_freerdp_dll)
				get_filename_component(_kvmux_freerdp_bin "${_kvmux_freerdp_dll}" DIRECTORY)
				file(GLOB KVMUX_FREERDP_DLLS "${_kvmux_freerdp_bin}/*.dll")
			endif()
		endif()
	elseif(KVMUX_RDP STREQUAL "ON")
		message(FATAL_ERROR "kvmux: KVMUX_RDP is ON, but FreeRDP 3 (FreeRDP, FreeRDP-Client, WinPR) was not found")
	endif()
endif()
if(KVMUX_HAVE_RDP)
	message(STATUS "kvmux: RDP driver: yes (FreeRDP ${FreeRDP_VERSION})")
else()
	message(STATUS "kvmux: RDP driver: no (FreeRDP 3 not found, or switched off)")
endif()
