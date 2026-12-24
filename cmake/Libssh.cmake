# SPDX-License-Identifier: Apache-2.0
# Provides the imported target kvmux::libssh and sets KVMUX_HAVE_SSH, when libssh is found.
# libssh (LGPL 2.1, linked as a shared library) is what the SSH driver is built on. It is
# optional: without it kvmux builds as before and has no SSH driver.
#
# Linux and macOS: the system packages (libssh-dev; Homebrew's libssh), or a build of one's
# own, as scripts/ci-build-libssh.sh makes for the builds that ship. Windows: from a package
# manager (packaging/vcpkg has what vcpkg needs). It is found in the same places as FreeRDP:
# KVMUX_FREERDP_DIR, or CMAKE_PREFIX_PATH. On Windows the DLLs beside its own are copied beside
# the programs.

set(KVMUX_SSH "AUTO" CACHE STRING "The SSH driver, which needs libssh: AUTO (when it is found), ON or OFF")
set_property(CACHE KVMUX_SSH PROPERTY STRINGS AUTO ON OFF)

set(KVMUX_HAVE_SSH OFF)
set(KVMUX_SSH_DLLS "")
if(NOT KVMUX_SSH STREQUAL "OFF")
	find_package(libssh CONFIG QUIET)
	if(TARGET ssh)
		set(KVMUX_HAVE_SSH ON)
		add_library(kvmux_libssh INTERFACE)
		add_library(kvmux::libssh ALIAS kvmux_libssh)
		target_link_libraries(kvmux_libssh INTERFACE ssh)
		if(WIN32)
			set_target_properties(ssh PROPERTIES
				MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release MAP_IMPORTED_CONFIG_MINSIZEREL Release)
			get_target_property(_kvmux_ssh_dll ssh IMPORTED_LOCATION_RELEASE)
			if(_kvmux_ssh_dll)
				get_filename_component(_kvmux_ssh_bin "${_kvmux_ssh_dll}" DIRECTORY)
				file(GLOB KVMUX_SSH_DLLS "${_kvmux_ssh_bin}/*.dll")
			endif()
		endif()
	elseif(KVMUX_SSH STREQUAL "ON")
		message(FATAL_ERROR "kvmux: KVMUX_SSH is ON, but libssh was not found")
	endif()
endif()
if(KVMUX_HAVE_SSH)
	message(STATUS "kvmux: SSH driver: yes (libssh ${libssh_VERSION})")
else()
	message(STATUS "kvmux: SSH driver: no (libssh not found, or switched off)")
endif()
