# Monster Hunter Dos module (docs/22-mhdos.md), on the PlayStation 2 platform.

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md): configure
# with -DMHF_MHDOS_GENERATED=<folder with PS2Recomp's output for one copy>.
set(MHF_MHDOS_GENERATED "" CACHE PATH "Folder with the recompiled code for Dos (developer-only)")
if(NOT MHF_MHDOS_GENERATED OR NOT TARGET mhf_ps2)
    return()
endif()

file(GLOB mhdos_generated_sources CONFIGURE_DEPENDS ${MHF_MHDOS_GENERATED}/*.cpp)
if(MSVC)
    # Debug info on this much code runs the compiler out of memory; this directory only.
    string(REGEX REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()
# Objects and not a library: the functions are found through a table, and a linker leaves out what nothing names.
add_library(mhdos_generated OBJECT ${mhdos_generated_sources})
target_include_directories(mhdos_generated PRIVATE ${MHF_MHDOS_GENERATED})
target_link_libraries(mhdos_generated PRIVATE ps2_runtime)
target_precompile_headers(mhdos_generated PRIVATE <ps2_runtime_macros.h> <ps2_runtime.h> <ps2_syscalls.h> <ps2_stubs.h>)
if(MSVC)
    target_compile_options(mhdos_generated PRIVATE /w /bigobj /O2 /Oi /Gy /Gw /GF /GS- /fp:fast
                           $<$<CXX_COMPILER_ID:Clang>:/clang:-fno-finite-math-only>) # clang-cl would approximate divisions
else()
    target_compile_options(mhdos_generated PRIVATE -w -O2 -ffast-math -fno-finite-math-only -fno-strict-aliasing)
endif()

mhf_add_game_program(mhdos host/main.cpp host/action_state.cpp host/controls.cpp host/online.cpp host/overrides.cpp host/widescreen.cpp)
set(MHF_MHDOS_PROGRAM_NAME "mhdos-jp" CACHE STRING "File name of the Dos program (one per release)")
set_target_properties(mhdos PROPERTIES OUTPUT_NAME ${MHF_MHDOS_PROGRAM_NAME})
target_link_libraries(mhdos PRIVATE mhdos_generated mhf_ps2)
mhf_psp_copy_fonts(mhdos)
if(MSVC)
    target_compile_options(mhdos PRIVATE /w /bigobj)
    target_compile_definitions(mhdos PRIVATE NOMINMAX)
else()
    target_compile_options(mhdos PRIVATE -w)
endif()
if(WIN32)
    target_sources(mhdos PRIVATE ${MHF_WINDOWS_ICON_RC})
endif()
