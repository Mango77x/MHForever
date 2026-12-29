# SDL3 (zlib license) for window, input and audio (docs/02-architecture.md §5). Built from source as a static library.
include(FetchContent)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
# SDL 3.4 stops the configuration on Linux when the packages of these two are missing. No release has had them.
set(SDL_X11_XSCRNSAVER OFF CACHE BOOL "" FORCE)
set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)
# The archive is fetched first with retries (cmake/download.cmake), as GitHub release downloads fail now and then.
include(${CMAKE_CURRENT_LIST_DIR}/download.cmake)
set(_sdl3_url https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz)
set(_sdl3_sha256 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
set(_sdl3_archive "${CMAKE_BINARY_DIR}/_deps/downloads/SDL3-3.4.22.tar.gz")
if(NOT FETCHCONTENT_SOURCE_DIR_SDL3 AND NOT FETCHCONTENT_FULLY_DISCONNECTED)
    mhf_download("${_sdl3_url}" "${_sdl3_archive}" "${_sdl3_sha256}" _sdl3_problem)
    if(_sdl3_problem)
        message(FATAL_ERROR "mhf: ${_sdl3_problem}")
    endif()
endif()
FetchContent_Declare(SDL3
    URL "${_sdl3_archive}"
    URL_HASH SHA256=${_sdl3_sha256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(SDL3)
# SDL has no C++ modules. Looking for them takes a clang-scan-deps of the compiler's own release, and CMake may find
# another one: Android's compiler with the system's does not work.
set_target_properties(SDL3-static PROPERTIES CXX_SCAN_FOR_MODULES OFF)

# SDL's assertions keep the name of their source file: without the folder it was built in, which says nothing to a player
# and names the user of the PC that built it.
if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    file(TO_NATIVE_PATH "${SDL3_SOURCE_DIR}/" _sdl3_folder)
    target_compile_options(SDL3-static PRIVATE "/d1trimfile:${_sdl3_folder}")
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(SDL3-static PRIVATE "-ffile-prefix-map=${SDL3_SOURCE_DIR}/=")
    if(WIN32) # Clang there: the compiler is given the files with the system's separators
        file(TO_NATIVE_PATH "${SDL3_SOURCE_DIR}/" _sdl3_folder)
        target_compile_options(SDL3-static PRIVATE "-ffile-prefix-map=${_sdl3_folder}=")
    endif()
endif()
