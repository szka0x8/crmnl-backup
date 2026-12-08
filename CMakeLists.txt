cmake_minimum_required(VERSION 3.21)
project(crmnl-backup VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CRMNL_DIR "${CMAKE_SOURCE_DIR}/../crmnl" CACHE PATH "crmnl source, the prebuilt lib in third_party is used when it's missing")
set(CRMNL_PREBUILT "${CMAKE_SOURCE_DIR}/third_party/crmnl")

if(EXISTS "${CRMNL_DIR}/CMakeLists.txt")
    set(CRMNL_APP_ONLY ON CACHE BOOL "" FORCE)
    add_subdirectory(${CRMNL_DIR} ${CMAKE_BINARY_DIR}/crmnl EXCLUDE_FROM_ALL)
    include(FetchContent)
    FetchContent_GetProperties(imgui)
    set(CRMNL_FROM_SOURCE ON)
else()
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
        message(FATAL_ERROR "the prebuilt crmnl lib is release only, pick x64 Release")
    endif()
    add_library(crmnl_app STATIC IMPORTED)
    set_target_properties(crmnl_app PROPERTIES
        IMPORTED_LOCATION "${CRMNL_PREBUILT}/lib/crmnl_app.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${CRMNL_PREBUILT}/include"
        INTERFACE_LINK_LIBRARIES "d3d11;dxgi;d3dcompiler")
endif()

include(FetchContent)
FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 3.0.2
    SOURCE_SUBDIR none)
FetchContent_MakeAvailable(miniz)
file(WRITE ${CMAKE_BINARY_DIR}/miniz_gen/miniz_export.h "#pragma once\n#define MINIZ_EXPORT\n")
add_library(miniz STATIC
    ${miniz_SOURCE_DIR}/miniz.c
    ${miniz_SOURCE_DIR}/miniz_zip.c
    ${miniz_SOURCE_DIR}/miniz_tdef.c
    ${miniz_SOURCE_DIR}/miniz_tinfl.c)
target_include_directories(miniz PUBLIC ${miniz_SOURCE_DIR} ${CMAKE_BINARY_DIR}/miniz_gen)
target_compile_definitions(miniz PRIVATE _CRT_SECURE_NO_WARNINGS)

configure_file(res/app.rc.in ${CMAKE_BINARY_DIR}/app.rc @ONLY)

add_executable(crmnl-backup WIN32
    ${CMAKE_BINARY_DIR}/app.rc
    src/main.cpp
    src/engine.cpp
    src/config.cpp
    src/util.cpp
    src/zip.cpp)
target_compile_definitions(crmnl-backup PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(crmnl-backup PRIVATE /W4 /utf-8)
target_link_libraries(crmnl-backup PRIVATE crmnl_app miniz dwmapi ole32 shell32 uuid)
set_target_properties(crmnl-backup PROPERTIES LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"")

# local/ is gitignored: its backup.cfg is copied next to the exe once, its other files on every build
add_custom_command(TARGET crmnl-backup POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DLOCAL=${CMAKE_SOURCE_DIR}/local -DDST=$<TARGET_FILE_DIR:crmnl-backup> -P ${CMAKE_SOURCE_DIR}/cmake/copy_once.cmake
)

# release builds from source refresh the prebuilt lib and headers so the repo builds without crmnl
if(CRMNL_FROM_SOURCE AND CMAKE_BUILD_TYPE STREQUAL "Release")
    add_custom_command(TARGET crmnl-backup POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DLIB=$<TARGET_FILE:crmnl_app> -DCRMNL=${CRMNL_DIR} -DIMGUI=${imgui_SOURCE_DIR} -DOUT=${CRMNL_PREBUILT} -P ${CMAKE_SOURCE_DIR}/cmake/export_crmnl.cmake
    )
endif()
