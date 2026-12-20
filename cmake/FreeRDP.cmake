# Provides the imported target kvmux::freerdp and sets KVMUX_HAVE_RDP, when FreeRDP 3 is found.
# FreeRDP (Apache-2.0) is what the RDP driver is built on. It is optional: without it kvmux
# builds as before, with no "Windows Remote Desktop" device type.
#
# Linux and macOS: the system packages (freerdp3-dev; Homebrew's freerdp).
# Windows: a FreeRDP 3 build from a package manager or from source, with its folder in
# CMAKE_PREFIX_PATH. Its DLLs must be beside the programs or on the PATH to run them.

set(KVMUX_RDP "AUTO" CACHE STRING "The RDP driver, which needs FreeRDP 3: AUTO (when it is found), ON or OFF")
set_property(CACHE KVMUX_RDP PROPERTY STRINGS AUTO ON OFF)

set(KVMUX_HAVE_RDP OFF)
if(NOT KVMUX_RDP STREQUAL "OFF")
	find_package(WinPR 3 CONFIG QUIET)
	find_package(FreeRDP 3 CONFIG QUIET)
	find_package(FreeRDP-Client 3 CONFIG QUIET)
	if(TARGET winpr AND TARGET freerdp AND TARGET freerdp-client)
		set(KVMUX_HAVE_RDP ON)
		add_library(kvmux_freerdp INTERFACE)
		add_library(kvmux::freerdp ALIAS kvmux_freerdp)
		target_link_libraries(kvmux_freerdp INTERFACE freerdp-client freerdp winpr)
	elseif(KVMUX_RDP STREQUAL "ON")
		message(FATAL_ERROR "kvmux: KVMUX_RDP is ON, but FreeRDP 3 (FreeRDP, FreeRDP-Client, WinPR) was not found")
	endif()
endif()
if(KVMUX_HAVE_RDP)
	message(STATUS "kvmux: RDP driver: yes (FreeRDP ${FreeRDP_VERSION})")
else()
	message(STATUS "kvmux: RDP driver: no (FreeRDP 3 not found, or switched off)")
endif()
