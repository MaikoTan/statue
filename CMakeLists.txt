cmake_minimum_required(VERSION 3.24)
project(statue VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM4 REQUIRED IMPORTED_TARGET gtkmm-4.0)
pkg_check_modules(GTK4_LAYER_SHELL REQUIRED IMPORTED_TARGET gtk4-layer-shell-0)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
find_package(nlohmann_json REQUIRED)

# 核心基础库（供主程序与单元测试共享）
add_library(statue_core STATIC
    src/app/daemon.cpp
    src/capture/kwin_screenshot2.cpp
    src/model/document.cpp
    src/overlay/editor.cpp
    src/overlay/layer_surface.cpp
    src/overlay/pin.cpp
    src/overlay/selection.cpp
    src/services/clipboard.cpp
    src/services/memory.cpp
    src/services/ocr.cpp
    src/services/snap.cpp
)
target_include_directories(statue_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(statue_core PUBLIC
    PkgConfig::GTKMM4
    PkgConfig::GTK4_LAYER_SHELL
    PkgConfig::WAYLAND_CLIENT
    nlohmann_json::nlohmann_json
)
target_compile_options(statue_core PRIVATE -Wall -Wextra -Wpedantic)

# 主可执行程序
add_executable(statue
    src/main.cpp
)
target_link_libraries(statue PRIVATE statue_core)
target_compile_options(statue PRIVATE -Wall -Wextra -Wpedantic)

install(TARGETS statue RUNTIME DESTINATION bin)
install(FILES data/org.statue.App.desktop DESTINATION share/applications)
install(FILES data/org.statue.App.desktop DESTINATION share/kglobalaccel)

# 单元测试
enable_testing()
find_package(Catch2 3 QUIET)
if(Catch2_FOUND)
    add_executable(statue_tests
        tests/test_commands.cpp
        tests/test_coords.cpp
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
