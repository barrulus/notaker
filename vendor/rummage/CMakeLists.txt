# A deliberately selected MIT-licensed Rummage platform subset. See SOURCE.json.
find_package(PkgConfig REQUIRED)
pkg_check_modules(NT_WAYLAND REQUIRED IMPORTED_TARGET wayland-client wayland-egl wayland-cursor)
pkg_check_modules(NT_EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(NT_GLES REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(NT_XKB REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(NT_HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(NT_FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(NT_FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
pkg_check_modules(NT_FRIBIDI REQUIRED IMPORTED_TARGET fribidi)
pkg_check_modules(NT_SDBUS REQUIRED IMPORTED_TARGET sdbus-c++)
find_package(Threads REQUIRED)
pkg_get_variable(NT_PROTOCOLS wayland-protocols pkgdatadir)
pkg_get_variable(NT_SCANNER wayland-scanner wayland_scanner)
if(NOT NT_PROTOCOLS OR NOT NT_SCANNER)
    message(FATAL_ERROR "wayland-protocols and wayland-scanner are required")
endif()
set(NT_PROTOCOL_DIR ${CMAKE_CURRENT_BINARY_DIR}/protocols)
file(MAKE_DIRECTORY ${NT_PROTOCOL_DIR})
set(NT_PROTOCOL_SOURCES)
function(notaker_wayland_protocol relative)
    set(xml ${NT_PROTOCOLS}/${relative})
    get_filename_component(name ${xml} NAME_WE)
    set(header ${NT_PROTOCOL_DIR}/${name}-client-protocol.h)
    set(code ${NT_PROTOCOL_DIR}/${name}-protocol.c)
    add_custom_command(OUTPUT ${header}
        COMMAND ${NT_SCANNER} client-header ${xml} ${header}
        DEPENDS ${xml} VERBATIM)
    add_custom_command(OUTPUT ${code}
        COMMAND ${NT_SCANNER} private-code ${xml} ${code}
        DEPENDS ${xml} VERBATIM)
    set(NT_PROTOCOL_SOURCES ${NT_PROTOCOL_SOURCES} ${header} ${code} PARENT_SCOPE)
endfunction()
notaker_wayland_protocol(stable/xdg-shell/xdg-shell.xml)
notaker_wayland_protocol(unstable/text-input/text-input-unstable-v3.xml)
notaker_wayland_protocol(unstable/xdg-foreign/xdg-foreign-unstable-v2.xml)
notaker_wayland_protocol(staging/xdg-dialog/xdg-dialog-v1.xml)
notaker_wayland_protocol(unstable/xdg-decoration/xdg-decoration-unstable-v1.xml)
notaker_wayland_protocol(stable/viewporter/viewporter.xml)
notaker_wayland_protocol(staging/fractional-scale/fractional-scale-v1.xml)
notaker_wayland_protocol(staging/cursor-shape/cursor-shape-v1.xml)
notaker_wayland_protocol(staging/xdg-activation/xdg-activation-v1.xml)
notaker_wayland_protocol(stable/tablet/tablet-v2.xml)
notaker_wayland_protocol(stable/presentation-time/presentation-time.xml)
add_library(notaker_protocols STATIC ${NT_PROTOCOL_SOURCES})
target_include_directories(notaker_protocols SYSTEM PUBLIC ${NT_PROTOCOL_DIR})
target_link_libraries(notaker_protocols PUBLIC PkgConfig::NT_WAYLAND)

add_library(notaker_platform STATIC
    src/core/event_loop.cpp src/core/log.cpp
    src/platform/accessibility.cpp src/platform/bus_loop.cpp
    src/ui/activation.cpp src/ui/clipboard.cpp src/ui/display.cpp
    src/ui/egl_context.cpp src/ui/renderer.cpp src/ui/seat.cpp
    src/ui/text.cpp src/ui/text_field.cpp src/ui/texture.cpp
    src/ui/window.cpp src/ui/wl_ptr.cpp src/ui/xcursor.cpp
    src/ui/offscreen.cpp src/ui/motion.cpp src/ui/scrollbar.cpp src/ui/scroller.cpp)
target_compile_features(notaker_platform PUBLIC cxx_std_20)
target_include_directories(notaker_platform PUBLIC include)
target_link_libraries(notaker_platform
    PUBLIC notaker_protocols PkgConfig::NT_EGL PkgConfig::NT_GLES PkgConfig::NT_XKB
    PRIVATE PkgConfig::NT_HARFBUZZ PkgConfig::NT_FREETYPE PkgConfig::NT_FONTCONFIG PkgConfig::NT_FRIBIDI PkgConfig::NT_SDBUS Threads::Threads)

option(NOTAKER_PLATFORM_SMOKE "Build native platform validation executable" ON)
if(NOTAKER_PLATFORM_SMOKE)
    add_executable(notaker-platform-smoke ${CMAKE_CURRENT_SOURCE_DIR}/../../src/platform/tests/smoke.cpp)
    target_link_libraries(notaker-platform-smoke PRIVATE notaker_platform)
endif()
if(BUILD_TESTING)
    add_executable(notaker-platform-text-test ${CMAKE_CURRENT_SOURCE_DIR}/../../src/platform/tests/text.cpp)
    target_link_libraries(notaker-platform-text-test PRIVATE notaker_platform)
    add_test(NAME platform-text COMMAND notaker-platform-text-test)
endif()
