qt_add_executable(kvmux WIN32 MACOSX_BUNDLE
	main.cpp
	mainwindow.h mainwindow.cpp
	devicedialog.h devicedialog.cpp
	sessionwindow.h sessionwindow.cpp
	videoview.h videoview.cpp
	keygrab.h keygrab.cpp
	fullscreenbar.h fullscreenbar.cpp
)
set_target_properties(kvmux PROPERTIES
	MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
	MACOSX_BUNDLE_GUI_IDENTIFIER io.kvmux.kvmux
	MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
	MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
target_link_libraries(kvmux PRIVATE kvmux_core Qt6::Widgets Qt6::Multimedia Qt6::MultimediaWidgets)
kvmux_deploy_runtime(kvmux)
