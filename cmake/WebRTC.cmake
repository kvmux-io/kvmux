# SPDX-License-Identifier: Apache-2.0
# Provides the imported target kvmux::webrtc and sets KVMUX_HAVE_WEBRTC, when libdatachannel is
# found. libdatachannel (MPL 2.0) is a small WebRTC library; kvmux uses it for one thing, the
# sound of KVMs that send it only that way (PiKVM's kvmd and what is built on it). It is
# optional: without it kvmux builds as before, and those KVMs have no sound.
#
# It must be a build with media transport (libSRTP), which is its default; its WebSocket part
# is not used. Linux and macOS: scripts/ci-build-libdatachannel.sh makes the one that ships; a
# system package works too. Windows: from a package manager (packaging/vcpkg has what vcpkg
# needs). It is found in the same places as FreeRDP: KVMUX_FREERDP_DIR, or CMAKE_PREFIX_PATH.
# On Windows the DLLs beside its own are copied beside the programs.

set(KVMUX_WEBRTC "AUTO" CACHE STRING "Sound from KVMs over WebRTC, which needs libdatachannel: AUTO (when it is found), ON or OFF")
set_property(CACHE KVMUX_WEBRTC PROPERTY STRINGS AUTO ON OFF)

set(KVMUX_HAVE_WEBRTC OFF)
set(KVMUX_WEBRTC_DLLS "")
if(NOT KVMUX_WEBRTC STREQUAL "OFF")
	find_package(LibDataChannel CONFIG QUIET)
	if(TARGET LibDataChannel::LibDataChannel)
		set(KVMUX_HAVE_WEBRTC ON)
		add_library(kvmux_webrtc INTERFACE)
		add_library(kvmux::webrtc ALIAS kvmux_webrtc)
		target_link_libraries(kvmux_webrtc INTERFACE LibDataChannel::LibDataChannel)
		if(WIN32)
			set_target_properties(LibDataChannel::LibDataChannel PROPERTIES
				MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release MAP_IMPORTED_CONFIG_MINSIZEREL Release)
			get_target_property(_kvmux_webrtc_dll LibDataChannel::LibDataChannel IMPORTED_LOCATION_RELEASE)
			if(_kvmux_webrtc_dll)
				get_filename_component(_kvmux_webrtc_bin "${_kvmux_webrtc_dll}" DIRECTORY)
				file(GLOB KVMUX_WEBRTC_DLLS "${_kvmux_webrtc_bin}/*.dll")
			endif()
		endif()
	elseif(KVMUX_WEBRTC STREQUAL "ON")
		message(FATAL_ERROR "kvmux: KVMUX_WEBRTC is ON, but libdatachannel (LibDataChannel) was not found")
	endif()
endif()
if(KVMUX_HAVE_WEBRTC)
	message(STATUS "kvmux: KVM sound over WebRTC: yes (libdatachannel ${LibDataChannel_VERSION})")
else()
	message(STATUS "kvmux: KVM sound over WebRTC: no (libdatachannel not found, or switched off)")
endif()
