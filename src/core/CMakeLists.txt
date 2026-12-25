# SPDX-License-Identifier: Apache-2.0
# The headless core: devices, drivers, decoding. No widgets; the GUI, the CLI and (later) the MCP
# server are front ends on top of it.
qt_add_library(kvmux_core STATIC
	types.h
	device.h device.cpp
	driverregistry.h driverregistry.cpp
	videoframe.h videoframe.cpp
	videodecoder.h videodecoder.cpp
	videofeed.h videofeed.cpp
	audio.h audio.cpp
	recorder.h recorder.cpp
	session.h session.cpp
	sessionmanager.h sessionmanager.cpp
	mcp/mcpserver.h mcp/mcpserver.cpp
	mcp/mcphttp.h mcp/mcphttp.cpp
	cmdline.h cmdline.cpp
	keymap.h keymap.cpp
	devicestore.h devicestore.cpp
	actionrunner.h actionrunner.cpp
	secretstore.h secretstore.cpp
	tlstrust.h tlstrust.cpp
	rfb/rfbclient.h rfb/rfbclient.cpp
	rfb/rfbh264.h rfb/rfbh264.cpp
	terminal/terminal.h terminal/terminal.cpp
	rfb/applelogin.h rfb/applelogin.cpp
	drivers/glkvm/glkvmdevice.h drivers/glkvm/glkvmdevice.cpp
	drivers/proxmox/proxmoxdevice.h drivers/proxmox/proxmoxdevice.cpp
	drivers/vnc/vncdevice.h drivers/vnc/vncdevice.cpp
	drivers/ssh/sshconfig.h drivers/ssh/sshconfig.cpp
	drivers/spice/spicedevice.h drivers/spice/spicedevice.cpp
	spice/spiceclient.h spice/spiceclient.cpp
	spice/spiceimage.h spice/spiceimage.cpp
	spice/spiceticket.h spice/spiceticket.cpp
)
if(WIN32)
	target_sources(kvmux_core PRIVATE gpu/d3d11share.h gpu/d3d11share.cpp)
	target_link_libraries(kvmux_core PRIVATE d3d11 dxgi)
endif()
if(KVMUX_HAVE_RDP)
	target_sources(kvmux_core PRIVATE drivers/rdp/rdpdevice.h drivers/rdp/rdpdevice.cpp)
	target_compile_definitions(kvmux_core PRIVATE KVMUX_HAVE_RDP)
	target_link_libraries(kvmux_core PRIVATE kvmux::freerdp)
endif()
if(KVMUX_HAVE_SSH)
	target_sources(kvmux_core PRIVATE drivers/ssh/sshdevice.h drivers/ssh/sshdevice.cpp drivers/ssh/sshagent.h drivers/ssh/sshagent.cpp)
	if(WIN32)
		target_link_libraries(kvmux_core PRIVATE ws2_32)
	endif()
	target_compile_definitions(kvmux_core PRIVATE KVMUX_HAVE_SSH)
	target_link_libraries(kvmux_core PRIVATE kvmux::libssh)
endif()
if(KVMUX_HAVE_WEBRTC)
	target_sources(kvmux_core PRIVATE drivers/glkvm/janusaudio.h drivers/glkvm/janusaudio.cpp)
	target_compile_definitions(kvmux_core PRIVATE KVMUX_HAVE_WEBRTC)
	target_link_libraries(kvmux_core PRIVATE kvmux::webrtc)
endif()
target_include_directories(kvmux_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
if(KVMUX_ZLIB_INCLUDE)
	target_include_directories(kvmux_core BEFORE PRIVATE ${KVMUX_ZLIB_INCLUDE})
endif()
target_link_libraries(kvmux_core
	PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::WebSockets
	PRIVATE kvmux::ffmpeg kvmux::keychain kvmux::zlib kvmux::vterm)
