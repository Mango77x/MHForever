# Portable 3rd module (docs/20-mhp3-module.md): its own game program on the PSP platform, independent of the other games.

add_library(mhf_game_mhp3 INTERFACE)
target_link_libraries(mhf_game_mhp3 INTERFACE mhf_psp)

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md).
# Prepare it with games/mhp3/tools/prepare.py, then configure with -DMHF_MHP3_GENERATED=<that folder>.
set(MHF_MHP3_GENERATED "" CACHE PATH "Folder with mhf_recomp output for Portable 3rd (developer-only)")
if(MHF_MHP3_GENERATED)
    file(GLOB mhp3_generated_sources CONFIGURE_DEPENDS ${MHF_MHP3_GENERATED}/*.cpp)
    # The generated code is its own library, compiled only against the stable ABI headers, so that host-side changes
    # never force the long rebuild of the game code.
    if(MSVC)
        # Debug info (/Zi) and /O2 push the compiler out of heap on the largest generated files; this directory only.
        string(REGEX REPLACE "/Zi|/O2|/Ob[0-9]" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
        string(REGEX REPLACE "/Zi|/O2|/Ob[0-9]" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    endif()
    add_library(mhp3_generated STATIC ${mhp3_generated_sources})
    target_include_directories(mhp3_generated PRIVATE ${MHF_MHP3_GENERATED})
    target_link_libraries(mhp3_generated PRIVATE mhf_psp_runtime)
    if(MSVC)
        target_compile_options(mhp3_generated PRIVATE /w /bigobj /O1)
        # Generated files MSVC stops with an internal error (C1001) on when it optimizes them (bytes decoded as code in an
        # overlay), as in Freedom 2: they are compiled unoptimized. None so far.
        set(MHF_MHP3_UNOPTIMIZED "" CACHE STRING "Generated files MSVC compiles without optimizing")
        foreach(src ${mhp3_generated_sources})
            file(SIZE ${src} src_size)
            get_filename_component(src_name ${src} NAME)
            if(src_size GREATER 5000000 OR src_name IN_LIST MHF_MHP3_UNOPTIMIZED)
                set_source_files_properties(${src} PROPERTIES COMPILE_OPTIONS /Od)
            endif()
        endforeach()
    else()
        target_compile_options(mhp3_generated PRIVATE -w -O1)
    endif()
    mhf_add_game_program(mhp3 host/main.cpp host/action_state.cpp host/enhancements.cpp ../shared/analog_camera.cpp
        ../shared/enhancements.cpp ../shared/fast_start.cpp ../shared/gathering_logic.cpp ../shared/hold_to_gather.cpp
        ../shared/sharpness_logic.cpp)
    set(MHF_MHP3_PROGRAM_NAME "mhp3-jp" CACHE STRING "File name of the Portable 3rd program (one per region)")
    set_target_properties(mhp3 PROPERTIES OUTPUT_NAME ${MHF_MHP3_PROGRAM_NAME})
    target_include_directories(mhp3 PRIVATE ${MHF_MHP3_GENERATED})
    target_link_libraries(mhp3 PRIVATE mhp3_generated mhf_psp_runtime mhf_psp_tools mhf_core mhf_psp_achievements)
    mhf_psp_copy_fonts(mhp3)
    if(WIN32)
        target_sources(mhp3 PRIVATE ${MHF_WINDOWS_ICON_RC})
    endif()
    if(TARGET mhf_psp_frontend)
        target_link_libraries(mhp3 PRIVATE mhf_psp_frontend)
    endif()
    mhf_target_warnings(mhp3)
endif()

if(MHF_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    add_executable(mhp3_test_region_data tests/region_data.cpp)
    target_link_libraries(mhp3_test_region_data PRIVATE mhf_psp_recomp)
    mhf_target_warnings(mhp3_test_region_data)
    file(GLOB p3_maps CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/regions/*/symbols.toml)
    foreach(region IN ITEMS ULJM05800 NPJB40001)
        set(prefix "")
        if(region STREQUAL "NPJB40001")
            set(prefix hd_)
        endif()
        set(p3_map ${CMAKE_CURRENT_SOURCE_DIR}/regions/${region}/symbols.toml)
        set(p3_data ${CMAKE_CURRENT_BINARY_DIR}/test_${region})
        add_custom_command(OUTPUT ${p3_data}/mhp3_region_data.hpp
            COMMAND mhp3_test_region_data ${p3_map} ${p3_data}
            DEPENDS mhp3_test_region_data ${p3_maps} VERBATIM)
        foreach(suite IN ITEMS damage filter)
            add_executable(test_mhp3_${prefix}${suite} tests/test_${suite}.cpp ${p3_data}/mhp3_region_data.hpp
                host/enhancements.cpp host/action_state.cpp ../shared/gathering_logic.cpp ../shared/sharpness_logic.cpp)
            target_include_directories(test_mhp3_${prefix}${suite} PRIVATE host ${p3_data}
                ${PROJECT_SOURCE_DIR}/platforms/psp/frontend ${PROJECT_SOURCE_DIR}/tests/support)
            target_compile_definitions(test_mhp3_${prefix}${suite} PRIVATE MHF_FONT_DIR="${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans")
            target_link_libraries(test_mhp3_${prefix}${suite} PRIVATE mhf_psp_runtime mhf_overlay)
            mhf_target_warnings(test_mhp3_${prefix}${suite})
            add_test(NAME mhp3_${prefix}${suite} COMMAND test_mhp3_${prefix}${suite})
        endforeach()
    endforeach()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME mhp3_damage_map COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_damage_map.py)
    endif()
endif()
