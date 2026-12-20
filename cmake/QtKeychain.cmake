# SPDX-License-Identifier: Apache-2.0
# Provides the target kvmux::keychain: QtKeychain (BSD licence), which stores passwords in the
# system's own store: Windows Credential Manager, macOS Keychain, libsecret or KWallet on Linux.
# Built from source at a pinned commit, as a static library.
include(FetchContent)
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TRANSLATIONS OFF CACHE BOOL "" FORCE)
set(BUILD_TEST_APPLICATION OFF CACHE BOOL "" FORCE)
FetchContent_Declare(qtkeychain
	GIT_REPOSITORY https://github.com/frankosterfeld/qtkeychain.git
	GIT_TAG b44431bc204ae4f9cd8936082eafee1c9933636d # 0.18.0
	EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(qtkeychain)

add_library(kvmux_keychain INTERFACE)
add_library(kvmux::keychain ALIAS kvmux_keychain)
target_link_libraries(kvmux_keychain INTERFACE qt6keychain)
# Its headers sit in a subfolder of the source, and one is generated into the build folder.
target_include_directories(kvmux_keychain INTERFACE ${qtkeychain_SOURCE_DIR}/qtkeychain ${qtkeychain_BINARY_DIR}/qtkeychain)
target_compile_definitions(kvmux_keychain INTERFACE QKEYCHAIN_STATIC_DEFINE)
