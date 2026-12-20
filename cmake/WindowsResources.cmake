# SPDX-License-Identifier: Apache-2.0
# kvmux_windows_resources(<target> <description>): gives a Windows program kvmux's icon and the
# version details that Explorer and a signature's prompt show. Nothing on other systems.
function(kvmux_windows_resources target description)
	if(NOT WIN32)
		return()
	endif()
	set(KVMUX_RC_ICON "${CMAKE_SOURCE_DIR}/branding/windows/kvmux.ico")
	set(KVMUX_RC_DESCRIPTION "${description}")
	set(KVMUX_RC_FILE "${target}.exe")
	configure_file(${CMAKE_SOURCE_DIR}/cmake/kvmux.rc.in ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc @ONLY)
	target_sources(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc)
endfunction()
