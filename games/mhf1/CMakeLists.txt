# Freedom module (docs/16-mhf1-module.md): its own game program on the PSP platform, independent of the other games.

add_library(mhf_game_mhf1 INTERFACE)
target_link_libraries(mhf_game_mhf1 INTERFACE mhf_psp)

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
    target_link_libraries(${program} PRIVATE ${program}_generated mhf_psp_runtime mhf_psp_tools mhf_core mhf_psp_achievements)
    mhf_psp_copy_fonts(${program})
    if(WIN32)
        target_sources(${program} PRIVATE ${MHF_WINDOWS_ICON_RC})
    endif()
    if(TARGET mhf_psp_frontend)
        target_link_libraries(${program} PRIVATE mhf_psp_frontend)
    endif()
    mhf_target_warnings(${program})
endforeach()
