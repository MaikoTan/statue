cmake_minimum_required(VERSION 3.24)
project(statue VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM4 REQUIRED IMPORTED_TARGET gtkmm-4.0)
pkg_check_modules(GTK4_LAYER_SHELL REQUIRED IMPORTED_TARGET gtk4-layer-shell-0)
pkg_check_modules(LIBRSVG REQUIRED IMPORTED_TARGET librsvg-2.0)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(ATSPI REQUIRED IMPORTED_TARGET atspi-2)
find_package(nlohmann_json REQUIRED)

# 生成 KWin plasma-window-management Wayland 客户端协议代码
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
find_file(PLASMA_WINDOW_MGMT_XML
    NAMES plasma-window-management.xml
    PATH_SUFFIXES share/plasma-wayland-protocols
    REQUIRED
)
set(PLASMA_WM_HDR "${CMAKE_CURRENT_BINARY_DIR}/plasma-window-management-client-protocol.h")
set(PLASMA_WM_SRC "${CMAKE_CURRENT_BINARY_DIR}/plasma-window-management-protocol.c")
add_custom_command(
    OUTPUT "${PLASMA_WM_HDR}" "${PLASMA_WM_SRC}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${PLASMA_WINDOW_MGMT_XML}" "${PLASMA_WM_HDR}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${PLASMA_WINDOW_MGMT_XML}" "${PLASMA_WM_SRC}"
    DEPENDS "${PLASMA_WINDOW_MGMT_XML}"
    COMMENT "Generating plasma-window-management Wayland client protocol"
)

# 核心基础库（供主程序与单元测试共享）
add_library(statue_core STATIC
    ${PLASMA_WM_SRC}
    ${PLASMA_WM_HDR}
    src/app/daemon.cpp
    src/capture/kwin_screenshot2.cpp
    src/model/document.cpp
    src/overlay/annotation_toolbar.cpp
    src/overlay/editor.cpp
    src/overlay/element_gizmo.cpp
    src/overlay/layer_surface.cpp
    src/overlay/pin.cpp
    src/overlay/selection.cpp
    src/services/clipboard.cpp
    src/services/kwin_windows.cpp
    src/services/memory.cpp
    src/services/ocr.cpp
    src/services/snap.cpp
)
target_include_directories(statue_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_BINARY_DIR}
)
target_link_libraries(statue_core PUBLIC
    PkgConfig::GTKMM4
    PkgConfig::GTK4_LAYER_SHELL
    PkgConfig::LIBRSVG
    PkgConfig::WAYLAND_CLIENT
    PkgConfig::ATSPI
    nlohmann_json::nlohmann_json
)
target_compile_definitions(statue_core PRIVATE
    STATUE_INSTALL_ICON_DIR="${CMAKE_INSTALL_PREFIX}/share/statue/icons"
    STATUE_SOURCE_ICON_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/icons"
)
target_compile_definitions(statue_core PUBLIC
    STATUE_LOCALE_DIR="${CMAKE_INSTALL_PREFIX}/share/locale"
    STATUE_BUILD_LOCALE_DIR="${CMAKE_CURRENT_BINARY_DIR}/locale"
)
target_compile_options(statue_core PRIVATE -Wall -Wextra -Wpedantic)

# 主可执行程序
add_executable(statue
    src/main.cpp
)
target_link_libraries(statue PRIVATE statue_core)
target_compile_options(statue PRIVATE -Wall -Wextra -Wpedantic)

install(TARGETS statue RUNTIME DESTINATION bin)
install(DIRECTORY assets/icons/ DESTINATION share/statue/icons FILES_MATCHING PATTERN "*.svg")
install(FILES data/org.statue.App.desktop DESTINATION share/applications)
install(FILES data/org.statue.App.desktop DESTINATION share/kglobalaccel)

# 编译并安装 GNU gettext 多语言翻译 (.po -> .mo)
find_package(Gettext REQUIRED)
file(GLOB STATUE_PO_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/po/*.po")
set(STATUE_MO_FILES "")
foreach(_po_file IN LISTS STATUE_PO_FILES)
    get_filename_component(_lang "${_po_file}" NAME_WE)
    set(_mo_dir "${CMAKE_CURRENT_BINARY_DIR}/locale/${_lang}/LC_MESSAGES")
    set(_mo_file "${_mo_dir}/statue.mo")
    add_custom_command(
        OUTPUT "${_mo_file}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_mo_dir}"
        COMMAND "${GETTEXT_MSGFMT_EXECUTABLE}" -o "${_mo_file}" "${_po_file}"
        DEPENDS "${_po_file}"
        COMMENT "Compiling translation ${_lang}.po"
    )
    list(APPEND STATUE_MO_FILES "${_mo_file}")
    install(FILES "${_mo_file}" DESTINATION "share/locale/${_lang}/LC_MESSAGES")
endforeach()
add_custom_target(statue_translations ALL DEPENDS ${STATUE_MO_FILES})
add_dependencies(statue statue_translations)

# 单元测试
enable_testing()
find_package(Catch2 3 QUIET)
if(Catch2_FOUND)
    add_executable(statue_tests
        tests/test_commands.cpp
        tests/test_coords.cpp
        tests/test_geometry.cpp
        tests/test_memory.cpp
        tests/test_pixel_format.cpp
        tests/test_snap.cpp
    )
    target_link_libraries(statue_tests PRIVATE
        statue_core
        Catch2::Catch2WithMain
    )
    target_compile_options(statue_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME statue_tests COMMAND statue_tests)
endif()
