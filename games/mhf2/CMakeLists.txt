# Freedom 2 module (docs/18-mhf2-module.md): its own game program on the PSP platform, independent of the other games.

add_library(mhf_game_mhf2 INTERFACE)
target_link_libraries(mhf_game_mhf2 INTERFACE mhf_psp)

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md).
# Prepare it with games/mhf2/tools/prepare.py, then configure with -DMHF_MHF2_GENERATED=<that folder>.
set(MHF_MHF2_GENERATED "" CACHE PATH "Folder with mhf_recomp output for Freedom 2 (developer-only)")
if(MHF_MHF2_GENERATED)
    file(GLOB mhf2_generated_sources CONFIGURE_DEPENDS ${MHF_MHF2_GENERATED}/*.cpp)
    # The generated code is its own library, compiled only against the stable ABI headers, so that host-side changes
    # never force the long rebuild of the game code.
    if(MSVC)
        # Debug info (/Zi) and /O2 push the compiler out of heap on the largest generated files; this directory only.
        string(REGEX REPLACE "/Zi|/O2|/Ob[0-9]" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
        string(REGEX REPLACE "/Zi|/O2|/Ob[0-9]" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    endif()
    add_library(mhf2_generated STATIC ${mhf2_generated_sources})
    target_include_directories(mhf2_generated PRIVATE ${MHF_MHF2_GENERATED})
    target_link_libraries(mhf2_generated PRIVATE mhf_psp_runtime)
    if(MSVC)
        target_compile_options(mhf2_generated PRIVATE /w /bigobj /O1)
        # MSVC 14.50 stops with an internal error (C1001) optimizing these generated files (bytes decoded as code in a
        # monster's overlay): they are compiled unoptimized.
        set(MHF_MHF2_UNOPTIMIZED "mhf2_ovl_em01_part1.cpp" CACHE STRING "Generated files MSVC compiles without optimizing")
        foreach(src ${mhf2_generated_sources})
            file(SIZE ${src} src_size)
            get_filename_component(src_name ${src} NAME)
            if(src_size GREATER 5000000 OR src_name IN_LIST MHF_MHF2_UNOPTIMIZED)
                set_source_files_properties(${src} PROPERTIES COMPILE_OPTIONS /Od)
            endif()
        endforeach()
    else()
        target_compile_options(mhf2_generated PRIVATE -w -O1)
    endif()
    mhf_add_game_program(mhf2 host/main.cpp ../shared/hunter_state.cpp ../shared/analog_camera.cpp
        ../shared/enhancements.cpp ../shared/fast_start.cpp ../shared/gathering_logic.cpp ../shared/hold_to_gather.cpp
        ../shared/sharpness_gauge.cpp ../shared/sharpness_logic.cpp)
    set(MHF_MHF2_PROGRAM_NAME "mhf2" CACHE STRING "File name of the Freedom 2 program (one per region)")
    set_target_properties(mhf2 PROPERTIES OUTPUT_NAME ${MHF_MHF2_PROGRAM_NAME})
    target_include_directories(mhf2 PRIVATE ${MHF_MHF2_GENERATED})
    target_link_libraries(mhf2 PRIVATE mhf2_generated mhf_psp_runtime mhf_psp_tools mhf_core)
    mhf_psp_copy_fonts(mhf2)
    if(WIN32)
        target_sources(mhf2 PRIVATE ${MHF_WINDOWS_ICON_RC})
    endif()
    if(TARGET mhf_psp_frontend)
        target_link_libraries(mhf2 PRIVATE mhf_psp_frontend)
    endif()
    mhf_target_warnings(mhf2)
endif()
