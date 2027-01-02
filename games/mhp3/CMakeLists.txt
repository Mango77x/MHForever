# Portable 3rd module (docs/20-mhp3-module.md): its own game program on the PSP platform, independent of the other games.

# The wiki's reader (docs/27-wiki-mhp3.md). It reads DATA.BIN, the texts and the quests' cipher as Freedom Unite's does.
add_library(mhf_mhp3_wiki STATIC wiki/wiki.cpp ../mhfu/wiki/wiki_extract.cpp)
target_include_directories(mhf_mhp3_wiki PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/wiki)
target_link_libraries(mhf_mhp3_wiki PUBLIC mhf_psp_tools)
mhf_target_warnings(mhf_mhp3_wiki)

add_library(mhf_game_mhp3 INTERFACE)
target_link_libraries(mhf_game_mhp3 INTERFACE mhf_psp mhf_mhp3_wiki)

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md): one program
# per copy (cmake/game_editions.cmake). Prepare the code with games/mhp3/tools/prepare.py.
mhf_game_editions(mhp3 DEFAULT_NAME mhp3-jp
    KNOWN mhp3/ULJM05800=mhp3-jp mhp3/NPJB40001=mhp3-hd)
if(MSVC)
    # Debug info on this much code runs the compiler out of memory; this directory only.
    string(REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()
foreach(program folder name IN ZIP_LISTS edition_targets edition_folders edition_programs)
    mhf_add_psp_code(${program}_generated ${folder})
    mhf_add_game_program(${program} host/main.cpp host/action_state.cpp host/enhancements.cpp ../shared/analog_camera.cpp
        ../shared/enhancements.cpp ../shared/hall_chat.cpp ../shared/fast_start.cpp ../shared/gathering_logic.cpp ../shared/hold_to_gather.cpp
        ../shared/sharpness_logic.cpp)
    set_target_properties(${program} PROPERTIES OUTPUT_NAME ${name})
    target_include_directories(${program} PRIVATE ${folder})
    target_link_libraries(${program} PRIVATE ${program}_generated mhf_mhp3_wiki mhf_psp_runtime mhf_psp_tools mhf_core mhf_psp_achievements)
    mhf_psp_copy_fonts(${program})
    if(WIN32)
        target_sources(${program} PRIVATE ${MHF_WINDOWS_RESOURCES})
    endif()
    if(TARGET mhf_psp_frontend)
        target_link_libraries(${program} PRIVATE mhf_psp_frontend)
    endif()
    mhf_target_warnings(${program})
endforeach()

if(MHF_BUILD_TESTS)
    add_executable(test_mhp3_wiki tests/test_wiki.cpp)
    target_include_directories(test_mhp3_wiki PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mhp3_wiki PRIVATE mhf_mhp3_wiki)
    mhf_target_warnings(test_mhp3_wiki)
    add_test(NAME mhp3_wiki COMMAND test_mhp3_wiki)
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
        foreach(suite IN ITEMS damage filter action_state)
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
