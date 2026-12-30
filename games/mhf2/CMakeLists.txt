# Freedom 2 module (docs/18-mhf2-module.md): its own game program on the PSP platform, independent of the other games.

# The wiki's reader (docs/28-wiki-mhf2.md): Freedom Unite's, with this game's record sizes.
add_library(mhf_mhf2_wiki STATIC wiki/wiki.cpp ../mhfu/wiki/wiki_extract.cpp)
target_include_directories(mhf_mhf2_wiki PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/wiki)
target_link_libraries(mhf_mhf2_wiki PUBLIC mhf_psp_tools)
mhf_target_warnings(mhf_mhf2_wiki)

add_library(mhf_game_mhf2 INTERFACE)
target_link_libraries(mhf_game_mhf2 INTERFACE mhf_psp mhf_mhf2_wiki)

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md): one program
# per copy (cmake/game_editions.cmake). Prepare the code with games/mhf2/tools/prepare.py.
mhf_game_editions(mhf2 DEFAULT_NAME mhf2
    KNOWN mhf2/ULES00851=mhf2 mhf2/ULUS10266=mhf2-us)
if(MSVC)
    # Debug info on this much code runs the compiler out of memory; this directory only.
    string(REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()
foreach(program folder name IN ZIP_LISTS edition_targets edition_folders edition_programs)
    mhf_add_psp_code(${program}_generated ${folder} UNOPTIMIZED mhf2_ovl_em01_part1.cpp)
    mhf_add_game_program(${program} host/main.cpp ../shared/hunter_state.cpp ../shared/analog_camera.cpp
        ../shared/enhancements.cpp ../shared/hall_chat.cpp ../shared/fast_start.cpp ../shared/gathering_logic.cpp ../shared/hold_to_gather.cpp
        ../shared/sharpness_gauge.cpp ../shared/sharpness_logic.cpp)
    set_target_properties(${program} PROPERTIES OUTPUT_NAME ${name})
    target_include_directories(${program} PRIVATE ${folder})
    target_link_libraries(${program} PRIVATE ${program}_generated mhf_mhf2_wiki mhf_psp_runtime mhf_psp_tools mhf_core)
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
    add_executable(test_mhf2_wiki tests/test_wiki.cpp)
    target_include_directories(test_mhf2_wiki PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mhf2_wiki PRIVATE mhf_mhf2_wiki)
    mhf_target_warnings(test_mhf2_wiki)
    add_test(NAME mhf2_wiki COMMAND test_mhf2_wiki)
endif()
