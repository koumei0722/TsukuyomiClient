cmake_minimum_required(VERSION 3.20)

project(Tsukuyomi
    VERSION 2.3.2
    LANGUAGES CXX)

if(NOT MSVC)
    message(FATAL_ERROR "")
endif()

enable_language(ASM_MASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

file(GLOB_RECURSE TSUKUYOMI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.asm")

add_library(Tsukuyomi SHARED ${TSUKUYOMI_SOURCES})

target_include_directories(Tsukuyomi PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_link_libraries(Tsukuyomi PRIVATE
    dwmapi
    comdlg32
    ole32

    dxgi
    pdh
    psapi

    winhttp
    bcrypt
    crypt32
    windowscodecs)

target_compile_options(Tsukuyomi PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->)

target_link_options(Tsukuyomi PRIVATE /MAP)

target_compile_definitions(Tsukuyomi PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    TSUKUYOMI_VERSION="${PROJECT_VERSION}")

set_target_properties(Tsukuyomi PROPERTIES
    OUTPUT_NAME "Tsukuyomi"
    PREFIX "")
