# SPDX-License-Identifier: Apache-2.0
qt_add_executable(kvmux WIN32 MACOSX_BUNDLE
	main.cpp
	mainwindow.h mainwindow.cpp
	editpage.h editpage.cpp
	devicepage.h devicepage.cpp
	passwordprompt.h passwordprompt.cpp
	clitool.h clitool.cpp
	certificateprompt.h certificateprompt.cpp
	sessionwindowbase.h
	sessionwindow.h sessionwindow.cpp
	terminalwindow.h terminalwindow.cpp
	terminalview.h terminalview.cpp
	videoview.h videoview.cpp
	audioplayer.h audioplayer.cpp
	controlbanner.h controlbanner.cpp
	theme.h theme.cpp
	brand.h brand.cpp
	devicedelegate.h devicedelegate.cpp
	videosurface.h videosurface.cpp
	gpuimport.h gpuimport.cpp
	keygrab.h keygrab.cpp
	fullscreenbar.h fullscreenbar.cpp
	devicelist.h devicelist.cpp
	aboutpage.h aboutpage.cpp
	noticebar.h noticebar.cpp
	portpage.h portpage.cpp
	sidepane.h sidepane.cpp
	mediapanel.h mediapanel.cpp
	streampanel.h streampanel.cpp
)
set_target_properties(kvmux PROPERTIES
	MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
	MACOSX_BUNDLE_GUI_IDENTIFIER io.kvmux.kvmux
	MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
	MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
target_link_libraries(kvmux PRIVATE kvmux_core Qt6::Widgets Qt6::GuiPrivate Qt6::Multimedia)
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
qt_add_resources(kvmux "style" PREFIX "/style" BASE style FILES style/kvmux.qss style/arrow-down.png style/arrow-up.png)

# kvmux's own pictures, from the branding folder. A file and its @2x twin get the same folder
# in the resources, which is where Qt looks for the dense one.
set(brand_files)
foreach(scale 1x 2x)
	file(GLOB found CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/branding/in-app/${scale}/*.png)
	foreach(file IN LISTS found)
		get_filename_component(name ${file} NAME)
		set_source_files_properties(${file} PROPERTIES QT_RESOURCE_ALIAS app/${name})
		list(APPEND brand_files ${file})
	endforeach()
	foreach(colour black white)
		foreach(state plain connected agent-control)
			file(GLOB found CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/branding/tray/${colour}/${state}/${scale}/*.png)
			foreach(file IN LISTS found)
				get_filename_component(name ${file} NAME)
				set_source_files_properties(${file} PROPERTIES QT_RESOURCE_ALIAS tray/${colour}/${state}/${name})
				list(APPEND brand_files ${file})
			endforeach()
		endforeach()
	endforeach()
endforeach()
# The wide picture with the tagline, for the About page.
set(tagline ${CMAKE_SOURCE_DIR}/branding/github/social-preview-1280x640.png)
set_source_files_properties(${tagline} PROPERTIES QT_RESOURCE_ALIAS about/many-machines.png)
list(APPEND brand_files ${tagline})
qt_add_resources(kvmux "brand" PREFIX "/brand" FILES ${brand_files})

# The licence texts of kvmux and of what it is built from (licenses/README.md): in the program,
# for its About page, and as files in every build.
file(GLOB license_files CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/licenses/*.txt)
set(own_license ${CMAKE_SOURCE_DIR}/LICENSE)
set(own_notice ${CMAKE_SOURCE_DIR}/NOTICE)
set_source_files_properties(${own_license} PROPERTIES QT_RESOURCE_ALIAS kvmux.txt)
set_source_files_properties(${own_notice} PROPERTIES QT_RESOURCE_ALIAS kvmux-NOTICE.txt)
qt_add_resources(kvmux "licenses" PREFIX "/licenses" BASE ${CMAKE_SOURCE_DIR}/licenses FILES ${license_files} ${own_license} ${own_notice})
set(license_package_files ${license_files} ${CMAKE_SOURCE_DIR}/licenses/README.md ${own_license} ${own_notice})

kvmux_windows_resources(kvmux "kvmux")
if(WIN32)
	# Beside the programs, where the installer and the build's archive take them from.
	add_custom_command(TARGET kvmux POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:kvmux>/licenses
		COMMAND ${CMAKE_COMMAND} -E copy_if_different ${license_package_files} $<TARGET_FILE_DIR:kvmux>/licenses
		VERBATIM)
elseif(APPLE)
	target_sources(kvmux PRIVATE ${license_package_files})
	set_source_files_properties(${license_package_files} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/licenses HEADER_FILE_ONLY TRUE)
endif()
if(APPLE)
	set(icns ${CMAKE_SOURCE_DIR}/branding/macos/kvmux.icns)
	target_sources(kvmux PRIVATE ${icns})
	set_source_files_properties(${icns} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
elseif(UNIX)
	# Where a desktop finds the program: its entry in the menus, and its icon in every size.
	include(GNUInstallDirs)
	install(TARGETS kvmux RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
	install(FILES ${CMAKE_SOURCE_DIR}/packaging/linux/io.kvmux.kvmux.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
	install(DIRECTORY ${CMAKE_SOURCE_DIR}/branding/linux/hicolor DESTINATION ${CMAKE_INSTALL_DATADIR}/icons)
	install(FILES ${license_package_files} DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/kvmux)
endif()
kvmux_deploy_runtime(kvmux)
