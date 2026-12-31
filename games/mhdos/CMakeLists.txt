# Monster Hunter Dos module (docs/22-mhdos.md), on the PlayStation 2 platform.

# The wiki's reader (docs/30-wiki-mhdos.md).
add_library(mhf_mhdos_wiki STATIC wiki/wiki.cpp)
target_include_directories(mhf_mhdos_wiki PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/wiki)
target_link_libraries(mhf_mhdos_wiki PUBLIC mhf_psp_tools) # the disc image
mhf_target_warnings(mhf_mhdos_wiki)

if(MHF_BUILD_TESTS)
    add_executable(test_mhdos_wiki tests/test_wiki.cpp)
    target_include_directories(test_mhdos_wiki PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mhdos_wiki PRIVATE mhf_mhdos_wiki)
    mhf_target_warnings(test_mhdos_wiki)
    add_test(NAME mhdos_wiki COMMAND test_mhdos_wiki)
endif()

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md) with PS2Recomp:
# one program per copy (cmake/game_editions.cmake).
mhf_game_editions(mhdos DEFAULT_NAME mhdos-jp KNOWN mhdos/SLPM66280-EN=mhdos-en)
if(NOT TARGET mhf_ps2)
    return()
endif()
if(MSVC)
    # Debug info on this much code runs the compiler out of memory; this directory only.
    string(REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()
foreach(program folder name IN ZIP_LISTS edition_targets edition_folders edition_programs)
    if(EXISTS ${folder}/code.a) # compiled already, on another machine (docs/33-macos-release.md)
        add_library(${program}_generated INTERFACE)
        target_link_options(${program}_generated INTERFACE "LINKER:-force_load,${folder}/code.a") # whole, as below
    else()
        file(GLOB sources CONFIGURE_DEPENDS ${folder}/*.cpp)
        # Objects and not a library: the functions are found through a table, and a linker leaves out what nothing names.
        add_library(${program}_generated OBJECT ${sources})
        target_include_directories(${program}_generated PRIVATE ${folder})
        target_link_libraries(${program}_generated PRIVATE ps2_runtime)
        target_precompile_headers(${program}_generated PRIVATE <ps2_runtime_macros.h> <ps2_runtime.h> <ps2_syscalls.h> <ps2_stubs.h>)
        if(MSVC)
            target_compile_options(${program}_generated PRIVATE /w /bigobj /O2 /Oi /Gy /Gw /GF /GS- /fp:fast
                                   $<$<CXX_COMPILER_ID:Clang>:/clang:-fno-finite-math-only>) # clang-cl would approximate divisions
        else()
            target_compile_options(${program}_generated PRIVATE -w -O2 -g0 -ffast-math -fno-finite-math-only -fno-strict-aliasing)
        endif()
    endif()

    mhf_add_game_program(${program} host/main.cpp host/action_state.cpp host/controls.cpp host/online.cpp host/overrides.cpp host/widescreen.cpp)
    set_target_properties(${program} PROPERTIES OUTPUT_NAME ${name})
    target_link_libraries(${program} PRIVATE ${program}_generated mhf_ps2 mhf_mhdos_wiki mhf_texture_images)
    mhf_psp_copy_fonts(${program})
    if(MSVC)
        target_compile_options(${program} PRIVATE /w /bigobj)
        target_compile_definitions(${program} PRIVATE NOMINMAX)
    else()
        target_compile_options(${program} PRIVATE -w)
    endif()
    if(WIN32)
        target_sources(${program} PRIVATE ${MHF_WINDOWS_RESOURCES})
    endif()
endforeach()
