# SPDX-License-Identifier: Apache-2.0
qt_add_executable(kvmux-cli main.cpp latency.h latency.cpp mcpcommands.h mcpcommands.cpp)
target_link_libraries(kvmux-cli PRIVATE kvmux_core)
kvmux_deploy_runtime(kvmux-cli)
