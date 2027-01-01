# Nintendo Wii U platform: rpxrecomp.py writes a game's PowerPC code as C (recomp/), the runtime stands in for the console.
# The .wua archives a copy comes in, for the launcher too.
add_library(mhf_wiiu_tools STATIC runtime/wua_archive.cpp)
target_include_directories(mhf_wiiu_tools PUBLIC runtime)
target_include_directories(mhf_wiiu_tools SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/basisu/zstd)
target_link_libraries(mhf_wiiu_tools PRIVATE mhf_basisu)
mhf_target_warnings(mhf_wiiu_tools)

if(MHF_BUILD_TESTS)
    add_executable(test_mh3u_wiiu_action_state ${PROJECT_SOURCE_DIR}/games/mh3u_wiiu/tests/test_action_state.cpp)
    target_include_directories(test_mh3u_wiiu_action_state PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mh3u_wiiu_action_state PRIVATE mhf_core)
    mhf_target_warnings(test_mh3u_wiiu_action_state)
    add_test(NAME mh3u_wiiu_action_state COMMAND test_mh3u_wiiu_action_state)
    add_executable(test_mh3u_wiiu_hud_size ${PROJECT_SOURCE_DIR}/games/mh3u_wiiu/tests/test_hud_size.cpp)
    target_include_directories(test_mh3u_wiiu_hud_size PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    mhf_target_warnings(test_mh3u_wiiu_hud_size)
    add_test(NAME mh3u_wiiu_hud_size COMMAND test_mh3u_wiiu_hud_size)
    add_executable(test_mh3u_wiiu_between ${PROJECT_SOURCE_DIR}/games/mh3u_wiiu/tests/test_between.cpp)
    target_include_directories(test_mh3u_wiiu_between PRIVATE ${PROJECT_SOURCE_DIR}/tests/support runtime)
    mhf_target_warnings(test_mh3u_wiiu_between)
    add_test(NAME mh3u_wiiu_between COMMAND test_mh3u_wiiu_between)
endif()

# Not on macOS: its OpenGL stops at 4.1, and the runtime needs 4.5.
if(MHF_WITH_SDL AND NOT APPLE)
    mhf_add_game_program(mhf_wiiu_play
        runtime/play_main.cpp
        runtime/threads.cpp
        runtime/system.cpp
        runtime/files.cpp
        runtime/gx2.cpp
        runtime/gl_draw.cpp
        runtime/side_context.cpp
        runtime/latte_shader.cpp
        runtime/latte_tiles.cpp
        runtime/sound.cpp
        runtime/controls.cpp
        runtime/play_host.cpp
        runtime/play_menu.cpp
        runtime/movie.cpp
        runtime/profile.cpp
        ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/src/media/avc_decoder.cpp
        ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/src/fiber.cpp
        runtime/window.cpp)
    target_link_libraries(mhf_wiiu_play PRIVATE mhf_wiiu_tools mhf_game_menu mhf_stb_image mhf_xxhash SDL3::SDL3 ${CMAKE_DL_LIBS})
    target_include_directories(mhf_wiiu_play PRIVATE ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/src)
    mhf_use_ffmpeg(mhf_wiiu_play)
    if(ANDROID)
        target_link_libraries(mhf_wiiu_play PRIVATE EGL GLESv3) # the drawing's contexts are its own (side_context.cpp)
    endif()
    if(WIN32)
        target_sources(mhf_wiiu_play PRIVATE ${MHF_WINDOWS_RESOURCES})
    else()
        # The threads change hundreds of times in a picture, and the C library's switch asks the system each time.
        set_source_files_properties(${PROJECT_SOURCE_DIR}/platforms/psp/runtime/src/fiber.cpp PROPERTIES COMPILE_DEFINITIONS MHF_FIBER_ASM)
    endif()
    mhf_target_warnings(mhf_wiiu_play)
    # The in-game menu's fonts (play_menu.hpp) in fonts/ beside it, as the other games have them.
    add_custom_command(TARGET mhf_wiiu_play POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:mhf_wiiu_play>/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/LiberationSans-Regular.ttf
                ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/LICENSE
                $<TARGET_FILE_DIR:mhf_wiiu_play>/fonts/
        VERBATIM)
endif()
