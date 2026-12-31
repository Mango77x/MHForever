cmake_minimum_required(VERSION 3.20)
project(MHForever VERSION 0.26.1 LANGUAGES C CXX)

# Windows executables carry the MHForever icon (a resource file, compiled by the platform resource compiler) and a manifest
# that makes the paths they are given UTF-8.
if(WIN32)
    enable_language(RC)
    set(MHF_WINDOWS_MANIFEST ${CMAKE_SOURCE_DIR}/assets/branding/MHForever.manifest)
    set(MHF_WINDOWS_RESOURCES ${CMAKE_SOURCE_DIR}/assets/branding/MHForever.rc ${MHF_WINDOWS_MANIFEST})
endif()

# Release programs must run on a clean Windows install: link the C/C++ runtime statically (no VC++ redistributable).
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MHF_BUILD_TESTS "Build tests" ON)
option(MHF_WITH_SDL "Build the SDL3 desktop host (window, input, audio)" ON)
option(MHF_VULKAN "Build the Vulkan renderer next to OpenGL (experimental, opt-in with --renderer vulkan; needs no Vulkan SDK)" ON)
# On Android the launcher is the library libmhforever.so, and the app (platforms/android) shows its UI.
option(MHF_BUILD_LAUNCHER "Build the launcher (needs Node.js to build its UI; WebKitGTK on Linux)" ON)
if(APPLE AND MHF_BUILD_LAUNCHER)
    enable_language(OBJCXX)
endif()
option(MHF_WARNINGS_AS_ERRORS "Treat warnings in our own code as errors" OFF)
option(MHF_PRECOMPILED_HEADERS "Read the standard library's headers once per library of ours, not once per file" ON)
option(MHF_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
set(MHF_GAMES "mhfu;mhf1;mhf2;mhp3;mhdos" CACHE STRING "Semicolon-separated list of game modules to build")

# Floating-point semantics must match across platforms (docs/04-recompiler.md §9).
if(MSVC)
    add_compile_options(/fp:precise /utf-8)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(/clang:-ffp-contract=off)
    endif()
else()
    add_compile_options(-ffp-contract=off -fno-fast-math)
endif()

# Android draws with OpenGL ES 3.0 (core/host/sdl_host.cpp, platforms/psp/frontend/gl_shaders.hpp).
if(ANDROID)
    add_compile_definitions(MHF_GLES)
endif()

if(MHF_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "MHF_SANITIZE needs GCC or Clang")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# Compiler warnings for our own targets (not applied to third_party).
function(mhf_target_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
        if(MHF_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
        if(MHF_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
    # The headers most of our files read, which took more than half of the time; not worth it for a couple of files.
    get_target_property(sources ${target} SOURCES)
    list(FILTER sources INCLUDE REGEX "\\.cpp$")
    list(LENGTH sources count)
    if(MHF_PRECOMPILED_HEADERS AND count GREATER 5)
        target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${PROJECT_SOURCE_DIR}/cmake/std_headers.hpp>")
    endif()
endfunction()

if(MHF_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(third_party/psprecomp)
add_subdirectory(third_party/stb)
add_subdirectory(third_party/dmc_unrar)
add_subdirectory(third_party/basisu)
add_subdirectory(third_party/xxhash)
add_subdirectory(third_party/cityhash)
add_subdirectory(third_party/smaa)
add_subdirectory(third_party/pokke_save_crypto)
add_subdirectory(third_party/rcheevos)
# FFmpeg decodes the movies (H.264 + ATRAC3/ATRAC3+) and the game's music; by default it is built with the project
# (cmake/ffmpeg.cmake, docs/02-architecture.md section 9).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ffmpeg.cmake)
# The Japanese font of sceLibFont, downloaded and checked (cmake/fonts.cmake).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/fonts.cmake)
# A game's program: an executable, or on Android the library the app loads (cmake/game_program.cmake).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/game_program.cmake)
# Which programs a build folder makes, and their recompiled code (cmake/game_editions.cmake).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/game_editions.cmake)
add_subdirectory(third_party/aemu_postoffice)
add_subdirectory(core)
add_subdirectory(platforms/psp)
add_subdirectory(platforms/3ds)
add_subdirectory(platforms/ps2)
add_subdirectory(platforms/wiiu)
foreach(game IN LISTS MHF_GAMES)
    add_subdirectory(games/${game})
endforeach()
if(MHF_BUILD_LAUNCHER)
    add_subdirectory(launcher)
endif()
if(MHF_BUILD_TESTS)
    add_subdirectory(homebrew)
    add_subdirectory(tests)
endif()
# After every target exists: on Windows, FFmpeg's DLLs go beside each executable that links them (the tests included).
mhf_ffmpeg_copy_dlls()
