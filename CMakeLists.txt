cmake_minimum_required(VERSION 3.21)
project(crmnl-backup VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CRMNL_DIR "${CMAKE_SOURCE_DIR}/../crmnl" CACHE PATH "crmnl repo")
add_subdirectory(${CRMNL_DIR} ${CMAKE_BINARY_DIR}/crmnl EXCLUDE_FROM_ALL)

add_executable(crmnl-backup WIN32
    src/main.cpp
    src/engine.cpp
    src/config.cpp
    src/util.cpp)
target_compile_definitions(crmnl-backup PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(crmnl-backup PRIVATE /W4 /utf-8)
target_link_libraries(crmnl-backup PRIVATE crmnl_core crmnl_win d3d11 dxgi d3dcompiler dwmapi ole32 shell32 uuid)

# local/ is gitignored: its backup.cfg is copied next to the exe once, its other files on every build
add_custom_command(TARGET crmnl-backup POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DLOCAL=${CMAKE_SOURCE_DIR}/local -DDST=$<TARGET_FILE_DIR:crmnl-backup> -P ${CMAKE_SOURCE_DIR}/cmake/copy_once.cmake
)
