# The game programs of a build folder. Each copy of a game (its region, or a patched version) has its own recompiled
# code, made on the developer's machine and never committed (CONTRIBUTING.md), and so a program of its own.
#
#   MHF_GENERATED_DIR=user_data/generated   every copy whose code is there, all in this one build folder: what the
#                                           programs share (runtime, renderer, menus) is compiled once. Releases use it.
#   MHF_<GAME>_GENERATED=<folder>           one copy, with MHF_<GAME>_PROGRAM_NAME for its program's name.
#
# With one copy of a game its target is the game's (mhfu); with several, each has its program's name (mhfu, mhfu-us...).
set(MHF_GENERATED_DIR "" CACHE PATH "Folder with the recompiled code of every game (developer-only): builds them all")

# mhf_game_editions(<game> DEFAULT_NAME <program> KNOWN <folder>=<program>...): sets edition_targets, edition_folders and
# edition_programs in the caller, three lists in the same order, empty without recompiled code.
function(mhf_game_editions game)
    cmake_parse_arguments(ARG "" "DEFAULT_NAME" "KNOWN" ${ARGN})
    string(TOUPPER ${game} upper)
    set(MHF_${upper}_GENERATED "" CACHE PATH "Folder with the recompiled code of one copy of ${game} (developer-only)")
    set(MHF_${upper}_PROGRAM_NAME "${ARG_DEFAULT_NAME}" CACHE STRING "File name of the ${game} program (one per copy)")
    set(targets "")
    set(folders "")
    set(programs "")
    if(MHF_${upper}_GENERATED)
        set(targets ${game})
        set(folders ${MHF_${upper}_GENERATED})
        set(programs ${MHF_${upper}_PROGRAM_NAME})
    elseif(MHF_GENERATED_DIR)
        foreach(known IN LISTS ARG_KNOWN)
            string(REPLACE "=" ";" known ${known})
            list(GET known 0 folder)
            list(GET known 1 program)
            if(IS_DIRECTORY ${MHF_GENERATED_DIR}/${folder})
                list(APPEND targets ${program})
                list(APPEND folders ${MHF_GENERATED_DIR}/${folder})
                list(APPEND programs ${program})
            else()
                message(STATUS "mhf: no recompiled code for ${program} (${MHF_GENERATED_DIR}/${folder})")
            endif()
        endforeach()
    endif()
    set(edition_targets ${targets} PARENT_SCOPE)
    set(edition_folders ${folders} PARENT_SCOPE)
    set(edition_programs ${programs} PARENT_SCOPE)
endfunction()

# mhf_add_psp_code(<target> <folder> [UNOPTIMIZED <file>...]): the recompiled code of a PSP game, as a library of its own
# compiled only against the stable ABI headers, so that host-side changes never force its long build.
# UNOPTIMIZED: files that stop MSVC with an internal error when it optimizes them; other compilers take them as the rest.
# A folder with code.a in place of the sources has them compiled already (docs/33-macos-release.md).
function(mhf_add_psp_code target folder)
    cmake_parse_arguments(ARG "" "" "UNOPTIMIZED" ${ARGN})
    if(EXISTS ${folder}/code.a)
        add_library(${target} STATIC IMPORTED GLOBAL)
        set_target_properties(${target} PROPERTIES IMPORTED_LOCATION ${folder}/code.a)
        return()
    endif()
    file(GLOB sources CONFIGURE_DEPENDS ${folder}/*.cpp)
    add_library(${target} STATIC ${sources})
    # Not by linking the runtime: its other folders and options would be in every file's command, and a change to them
    # would compile every game again.
    target_include_directories(${target} PRIVATE ${folder} ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/include
                                                 ${PROJECT_SOURCE_DIR}/third_party/psprecomp/include)
    # Most files are small: without this, reading the standard library's headers was half the time.
    target_precompile_headers(${target} PRIVATE <mhf/psp/generated.hpp> <mhf/psp/resume.hpp>)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${target} PRIVATE /w /bigobj /clang:-O1 /clang:-g0)
    elseif(MSVC)
        target_compile_options(${target} PRIVATE /w /bigobj /O1)
        # A few huge files (several MB) make MSVC's optimizer use tens of GB, or run out of heap: they are built without
        # it (still fast enough: the hot code lives in the other parts).
        foreach(source IN LISTS sources)
            file(SIZE ${source} size)
            get_filename_component(name ${source} NAME)
            if(size GREATER 5000000 OR name IN_LIST ARG_UNOPTIMIZED)
                set_source_files_properties(${source} PROPERTIES COMPILE_OPTIONS /Od)
            endif()
        endforeach()
    else()
        target_compile_options(${target} PRIVATE -w -O1 -g0)
    endif()
endfunction()
