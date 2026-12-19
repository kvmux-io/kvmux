qt_add_executable(kvmux WIN32 MACOSX_BUNDLE
	main.cpp
	mainwindow.h mainwindow.cpp
	devicedialog.h devicedialog.cpp
	sessionwindow.h sessionwindow.cpp
	videoview.h videoview.cpp
	keygrab.h keygrab.cpp
	fullscreenbar.h fullscreenbar.cpp
)
target_link_libraries(kvmux PRIVATE kvmux_core Qt6::Widgets Qt6::Multimedia Qt6::MultimediaWidgets)
kvmux_deploy_runtime(kvmux)
