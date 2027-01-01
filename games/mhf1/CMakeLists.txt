# Freedom module (docs/16-mhf1-module.md): its own game program on the PSP platform, independent of the other games.

# The wiki's reader (docs/29-wiki-mhf1.md), with Freedom Unite's for what the two games share.
add_library(mhf_mhf1_wiki STATIC wiki/wiki.cpp ../mhfu/wiki/wiki_extract.cpp)
target_include_directories(mhf_mhf1_wiki PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/wiki)
target_link_libraries(mhf_mhf1_wiki PUBLIC mhf_psp_tools)
mhf_target_warnings(mhf_mhf1_wiki)

add_library(mhf_game_mhf1 INTERFACE)
target_link_libraries(mhf_game_mhf1 INTERFACE mhf_psp mhf_mhf1_wiki)

# The game itself, built from code recompiled on the developer's machine (never committed, CONTRIBUTING.md): one program
# per copy (cmake/game_editions.cmake). Prepare the code with games/mhf1/tools/prepare.py.
mhf_game_editions(mhf1 DEFAULT_NAME mhf1
    KNOWN mhf1/ULES00318=mhf1 mhf1/ULUS10084=mhf1-us mhf1/ULJM05066=mhf1-jp mhf1/ULES00318-FDX=mhf1-fdx
    mhf1/ULUS10084-FDX=mhf1-fdx-us mhf1/ULJM05066-FDX=mhf1-fdx-jp mhf1/ULJM05066-FDX-EN=mhf1-fdx-en)
if(MSVC)
    # Debug info on this much code runs the compiler out of memory; this directory only.
    string(REPLACE "/Zi" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()
foreach(program folder name IN ZIP_LISTS edition_targets edition_folders edition_programs)
    mhf_add_psp_code(${program}_generated ${folder})
    mhf_add_game_program(${program} host/main.cpp ../shared/hunter_state.cpp ../shared/analog_camera.cpp
        ../shared/enhancements.cpp ../shared/hall_chat.cpp ../shared/fast_start.cpp ../shared/gathering_logic.cpp ../shared/hold_to_gather.cpp
        ../shared/sharpness_gauge.cpp ../shared/sharpness_logic.cpp)
    set_target_properties(${program} PROPERTIES OUTPUT_NAME ${name})
    target_include_directories(${program} PRIVATE ${folder})
    target_link_libraries(${program} PRIVATE ${program}_generated mhf_mhf1_wiki mhf_psp_runtime mhf_psp_tools mhf_core mhf_psp_achievements)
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
    add_executable(test_mhf1_wiki tests/test_wiki.cpp)
    target_include_directories(test_mhf1_wiki PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mhf1_wiki PRIVATE mhf_mhf1_wiki)
    mhf_target_warnings(test_mhf1_wiki)
    add_test(NAME mhf1_wiki COMMAND test_mhf1_wiki)
    # The advanced controls' module shared with Freedom 2 and Freedom Unite, with this game's offsets.
    add_executable(test_mhf1_hunter_state ../shared/tests/test_hunter_state.cpp ../shared/hunter_state.cpp)
    target_include_directories(test_mhf1_hunter_state PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mhf1_hunter_state PRIVATE mhf_psp_runtime mhf_core)
    mhf_target_warnings(test_mhf1_hunter_state)
    add_test(NAME mhf1_hunter_state COMMAND test_mhf1_hunter_state)
endif()
