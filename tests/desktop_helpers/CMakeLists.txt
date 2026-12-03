cmake_minimum_required(VERSION 3.24)
project(notaker_desktop_helpers LANGUAGES C)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
pkg_get_variable(PROTOCOL_DIR wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
set(PROTOCOL_XML "${PROTOCOL_DIR}/stable/xdg-shell/xdg-shell.xml")
add_custom_command(OUTPUT xdg-shell-client-protocol.h COMMAND ${WAYLAND_SCANNER} client-header ${PROTOCOL_XML} xdg-shell-client-protocol.h DEPENDS ${PROTOCOL_XML})
add_custom_command(OUTPUT xdg-shell-protocol.c COMMAND ${WAYLAND_SCANNER} private-code ${PROTOCOL_XML} xdg-shell-protocol.c DEPENDS ${PROTOCOL_XML})
add_executable(notaker-transfer-source transfer_source.c xdg-shell-client-protocol.h xdg-shell-protocol.c)
target_include_directories(notaker-transfer-source PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(notaker-transfer-source PRIVATE PkgConfig::WAYLAND)

# MIT-licensed wlr protocol fixture, shipped with this test helper.
set(POINTER_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocol/wlr-virtual-pointer-unstable-v1.xml")
add_custom_command(OUTPUT wlr-virtual-pointer-unstable-v1-client-protocol.h
  COMMAND ${WAYLAND_SCANNER} client-header ${POINTER_XML} wlr-virtual-pointer-unstable-v1-client-protocol.h
  DEPENDS ${POINTER_XML})
add_custom_command(OUTPUT wlr-virtual-pointer-unstable-v1-protocol.c
  COMMAND ${WAYLAND_SCANNER} private-code ${POINTER_XML} wlr-virtual-pointer-unstable-v1-protocol.c
  DEPENDS ${POINTER_XML})
add_executable(notaker-pointer-client pointer_client.c
  wlr-virtual-pointer-unstable-v1-client-protocol.h wlr-virtual-pointer-unstable-v1-protocol.c)
target_include_directories(notaker-pointer-client PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(notaker-pointer-client PRIVATE PkgConfig::WAYLAND)
target_compile_features(notaker-pointer-client PRIVATE c_std_11)
target_compile_options(notaker-pointer-client PRIVATE -Wall -Wextra -Wpedantic)
