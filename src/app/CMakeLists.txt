# SPDX-License-Identifier: Apache-2.0
qt_add_executable(kvmux WIN32 MACOSX_BUNDLE
	main.cpp
	mainwindow.h mainwindow.cpp
	devicedialog.h devicedialog.cpp
	portpicker.h portpicker.cpp
	mediadialog.h mediadialog.cpp
	actionsdialog.h actionsdialog.cpp
	certificateprompt.h certificateprompt.cpp
	sessionwindow.h sessionwindow.cpp
	videoview.h videoview.cpp
	controlbanner.h controlbanner.cpp
	theme.h theme.cpp
	devicedelegate.h devicedelegate.cpp
	videosurface.h videosurface.cpp
	gpuimport.h gpuimport.cpp
	keygrab.h keygrab.cpp
	fullscreenbar.h fullscreenbar.cpp
)
set_target_properties(kvmux PROPERTIES
	MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
	MACOSX_BUNDLE_GUI_IDENTIFIER io.kvmux.kvmux
	MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
	MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
target_link_libraries(kvmux PRIVATE kvmux_core Qt6::Widgets Qt6::GuiPrivate)
if(WIN32)
	target_sources(kvmux PRIVATE gpuimport_d3d11.cpp)
	target_link_libraries(kvmux PRIVATE d3d11 dxgi)
elseif(APPLE)
	target_sources(kvmux PRIVATE gpuimport_metal.mm)
	target_link_libraries(kvmux PRIVATE "-framework CoreVideo" "-framework Metal")
endif()
# The shaders, baked ahead: see shaders/README.md.
qt_add_resources(kvmux "shaders" PREFIX "/shaders" BASE shaders
	FILES shaders/picture.vert.qsb shaders/picture.frag.qsb)
qt_add_resources(kvmux "style" PREFIX "/style" BASE style FILES style/kvmux.qss style/arrow-down.png)
kvmux_deploy_runtime(kvmux)
