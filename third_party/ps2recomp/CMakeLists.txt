# The PlayStation 2 runtime (README.md): PS2Recomp's, on a host given by platforms/ps2.

# The console's processors work on four floats at once: how the runtime, and the game's code (games/mhdos), are compiled
# for that. On ARM (phones) third_party/sse2neon gives them the same operations.
add_library(ps2_processor INTERFACE)
if(MSVC)
    target_compile_options(ps2_processor INTERFACE /arch:AVX2)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(ps2_processor INTERFACE USE_SSE2NEON SSE2NEON_PRECISE_MINMAX=1)
    target_include_directories(ps2_processor SYSTEM INTERFACE ${PROJECT_SOURCE_DIR}/third_party/sse2neon)
elseif(ANDROID)
    target_compile_options(ps2_processor INTERFACE -msse4.2 -mpopcnt) # what every x86-64 Android has
else()
    target_compile_options(ps2_processor INTERFACE -mavx2 -mfma -mlzcnt)
endif()

set(PS2X_IOP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/iop)
file(GLOB_RECURSE ps2_iop_sources CONFIGURE_DEPENDS ${PS2X_IOP_DIR}/src/*.cpp)
add_library(ps2_iop STATIC ${ps2_iop_sources})
target_include_directories(ps2_iop PUBLIC ${PS2X_IOP_DIR}/include PRIVATE ${PS2X_IOP_DIR}/src)
target_link_libraries(ps2_iop PUBLIC ps2_processor)

set(PS2X_RUNTIME_DIR ${CMAKE_CURRENT_SOURCE_DIR}/runtime)
file(GLOB_RECURSE ps2_runtime_sources CONFIGURE_DEPENDS ${PS2X_RUNTIME_DIR}/src/*.cpp)
add_library(ps2_runtime STATIC ${ps2_runtime_sources})
target_include_directories(ps2_runtime PUBLIC ${PS2X_RUNTIME_DIR}/include ${PS2X_RUNTIME_DIR}/src/Kernel PRIVATE ${PS2X_RUNTIME_DIR}/src)
target_compile_definitions(ps2_runtime PUBLIC PS2_RUNTIME_LOGS=1 PS2X_ENABLE_IOP_RPC_TRACE=0 PS2X_HAS_FFMPEG=0)
find_package(Threads REQUIRED)
target_link_libraries(ps2_runtime PUBLIC ps2_iop Threads::Threads PRIVATE SDL3::SDL3-static) # SDL: OpenGL's headers only
if(WIN32)
    target_link_libraries(ps2_runtime PRIVATE winmm)
endif()

foreach(target ps2_iop ps2_runtime)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w /bigobj /fp:fast
                               $<$<CXX_COMPILER_ID:Clang>:/clang:-fno-finite-math-only>)
        target_compile_definitions(${target} PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -w -ffast-math -fno-finite-math-only)
    endif()
endforeach()
