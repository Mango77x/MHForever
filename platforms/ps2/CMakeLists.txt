# PlayStation 2 platform (docs/22-mhdos.md): PS2Recomp's runtime in a window of ours. x86-64 desktops only.
if(NOT MHF_WITH_SDL OR ANDROID)
    return()
endif()

add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/ps2recomp ${PROJECT_BINARY_DIR}/third_party/ps2recomp)

add_library(mhf_ps2 STATIC player.cpp play_menu.cpp screen.cpp)
target_include_directories(mhf_ps2 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mhf_ps2 PUBLIC ps2_runtime PRIVATE mhf_game_menu mhf_achievements)
mhf_target_warnings(mhf_ps2)
if(MSVC)
    target_compile_options(mhf_ps2 PRIVATE /external:W0 /external:I ${PROJECT_SOURCE_DIR}/third_party/ps2recomp)
    target_compile_definitions(mhf_ps2 PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(mhf_ps2 PRIVATE -mavx2 -mfma -mlzcnt)
endif()
