qt_add_executable(kvmux-cli main.cpp)
target_link_libraries(kvmux-cli PRIVATE kvmux_core)
kvmux_deploy_runtime(kvmux-cli)
