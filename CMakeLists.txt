# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.24)
# The oldest macOS the programs run on, which is the oldest that Qt 6.12 runs on. Without it a
# build runs only on the macOS it was made on, or newer.
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "The oldest macOS to build for")
project(kvmux VERSION 0.1.0 LANGUAGES CXX)
if(APPLE)
	enable_language(OBJCXX) # the picture's path to Metal
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
if(UNIX AND NOT APPLE)
	# Installed programs look for libraries shipped with them in the lib folder beside bin.
	set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")
endif()

# Licence rule: only Qt modules that the open-source edition offers under the LGPL.
# Every module is named here, and nowhere else, so an addition is a visible change.
# Not allowed (GPL-only or commercial-only): HttpServer, Charts, DataVisualization,
# VirtualKeyboard, Mqtt, Coap, OpcUa, VncServer, Quick3D, and others. Check before adding.
set(KVMUX_QT_CORE_MODULES Core Gui Network WebSockets)
# GuiPrivate is Qt GUI's own drawing interface (QRhi), which the picture is drawn with: the same
# library and licence as Gui, with headers that can change between Qt versions.
# Multimedia plays the machines' sound, through its own sound output only: its FFmpeg plugin
# (pictures and files) is not used and not shipped.
set(KVMUX_QT_APP_MODULES Widgets GuiPrivate Multimedia)
find_package(Qt6 6.12 REQUIRED COMPONENTS ${KVMUX_QT_CORE_MODULES} ${KVMUX_QT_APP_MODULES})
qt_standard_project_setup()

include(cmake/FFmpeg.cmake)
include(cmake/QtKeychain.cmake)
include(cmake/FreeRDP.cmake)
include(cmake/WebRTC.cmake)
include(cmake/Libssh.cmake)
include(cmake/Zlib.cmake)
include(cmake/Vterm.cmake)
include(cmake/WindowsResources.cmake)

if(MSVC)
	add_compile_options(/W4 /permissive- /utf-8)
else()
	add_compile_options(-Wall -Wextra)
endif()

add_subdirectory(src/core)
add_subdirectory(src/cli)
add_subdirectory(src/app)

# Both deploy their runtime into the same folder after linking; one after the other, since two
# windeployqt runs at once collide.
add_dependencies(kvmux kvmux-cli)
