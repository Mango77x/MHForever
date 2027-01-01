# Nintendo 3DS platform (docs/15-mh4u-plan.md). M0: reading the player's decrypted image. M1: the runtime that runs
# 3dsrecomp's code, up to the first request to a system service.

add_library(mhf_3ds_tools STATIC tools/ctr_image.cpp tools/code_patch.cpp tools/title_mods.cpp tools/romfs_layer.cpp)
target_include_directories(mhf_3ds_tools PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tools)
target_link_libraries(mhf_3ds_tools PRIVATE mhf_xxhash mhf_stb_image)
mhf_target_warnings(mhf_3ds_tools)

# Developer tool: identifies a copy and checks its executable (docs/15-mh4u-plan.md, M0). Prints no game content.
add_executable(mhf_3ds_info tools/info_main.cpp)
target_link_libraries(mhf_3ds_info PRIVATE mhf_3ds_tools)
mhf_target_warnings(mhf_3ds_info)

# Developer tool: the code of a game's update as its difference from the game's (scripts/package_release.py).
add_executable(mhf_code_patch tools/code_patch_main.cpp)
target_link_libraries(mhf_code_patch PRIVATE mhf_3ds_tools)
mhf_target_warnings(mhf_code_patch)

add_library(mhf_3ds_runtime STATIC
    runtime/guest_memory.cpp
    runtime/code_library.cpp
    runtime/process.cpp
    runtime/kernel.cpp
    runtime/services.cpp
    runtime/keyboard.cpp
    runtime/scheduler.cpp
    runtime/fs.cpp
    runtime/system.cpp
    runtime/gpu.cpp
    runtime/dsp.cpp
    runtime/dsp_voices.cpp
    runtime/interpreter.cpp
    runtime/interpreter_run.cpp
    runtime/y2r.cpp
    runtime/ir.cpp
    runtime/uds.cpp
    runtime/sampler.cpp
    gpu/pica.cpp
    gpu/pica_shader.cpp
    gpu/pica_raster.cpp
    gpu/pica_proctex.cpp
    gpu/pica_lighting.cpp
    gpu/work_thread.cpp
)
target_include_directories(mhf_3ds_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runtime ${CMAKE_CURRENT_SOURCE_DIR}/gpu)
target_link_libraries(mhf_3ds_runtime PUBLIC mhf_3ds_tools ${CMAKE_DL_LIBS} PRIVATE mhf_xxhash mhf_core)
if(WIN32)
    target_link_libraries(mhf_3ds_runtime PRIVATE dbghelp winmm)
endif()
mhf_target_warnings(mhf_3ds_runtime)

# Developer tool: runs a title's recompiled code (a library 3dsrecomp built) until the runtime cannot go further.
add_executable(mhf_3ds_run runtime/run_main.cpp)
target_link_libraries(mhf_3ds_run PRIVATE mhf_3ds_runtime)
mhf_target_warnings(mhf_3ds_run)

# The games' wikis (docs/17-wiki.md), read from the player's cartridge by `mhf_3ds_play --extract-wiki`.
add_library(mhf_mh4u_wiki STATIC
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/source.cpp
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/texture.cpp
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/initialiser.cpp
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/items.cpp
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/equipment.cpp
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/quests.cpp
    ${PROJECT_SOURCE_DIR}/games/mh4u/wiki/wiki.cpp
)
target_include_directories(mhf_mh4u_wiki PUBLIC ${PROJECT_SOURCE_DIR}/games)
mhf_target_warnings(mhf_mh4u_wiki)

add_library(mhf_mh3u_wiki STATIC
    ${PROJECT_SOURCE_DIR}/games/mh3u/wiki/source.cpp
    ${PROJECT_SOURCE_DIR}/games/mh3u/wiki/icons.cpp
    ${PROJECT_SOURCE_DIR}/games/mh3u/wiki/items.cpp
    ${PROJECT_SOURCE_DIR}/games/mh3u/wiki/equipment.cpp
    ${PROJECT_SOURCE_DIR}/games/mh3u/wiki/quests.cpp
    ${PROJECT_SOURCE_DIR}/games/mh3u/wiki/wiki.cpp
)
target_link_libraries(mhf_mh3u_wiki PUBLIC mhf_mh4u_wiki)
mhf_target_warnings(mhf_mh3u_wiki)

# Developer tool: the same in a window, with both screens and a controller, the keyboard and the mouse.
if(MHF_WITH_SDL)
    mhf_add_game_program(mhf_3ds_play runtime/play_main.cpp runtime/play_menu.cpp runtime/wiki_extract.cpp gpu/pica_gl.cpp gpu/shader_builder.cpp gpu/texture_pack.cpp)
    target_include_directories(mhf_3ds_play PRIVATE gpu ${PROJECT_SOURCE_DIR}/games ${PROJECT_SOURCE_DIR}/games/mh4u)
    target_link_libraries(mhf_3ds_play PRIVATE mhf_3ds_runtime mhf_mh3u_wiki mhf_mh4u_wiki mhf_game_menu mhf_xxhash mhf_cityhash mhf_stb_image)
    mhf_target_warnings(mhf_3ds_play)
    if(ANDROID)
        target_link_libraries(mhf_3ds_play PRIVATE EGL GLESv3) # the thread that compiles shaders has a context of its own
    endif()
    if(WIN32)
        target_sources(mhf_3ds_play PRIVATE ${MHF_WINDOWS_RESOURCES})
    endif()
    # The in-game menu's fonts (play_menu.hpp) in fonts/ beside it, as the PSP games have them.
    add_custom_command(TARGET mhf_3ds_play POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:mhf_3ds_play>/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/LiberationSans-Regular.ttf
                ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/LICENSE
                $<TARGET_FILE_DIR:mhf_3ds_play>/fonts/
        VERBATIM)
endif()

if(MHF_BUILD_TESTS)
    add_executable(test_ctr_image tests/test_ctr_image.cpp)
    target_include_directories(test_ctr_image PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_image PRIVATE mhf_3ds_tools)
    mhf_target_warnings(test_ctr_image)
    add_test(NAME ctr_image COMMAND test_ctr_image)

    add_executable(test_code_patch tests/test_code_patch.cpp)
    target_include_directories(test_code_patch PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_code_patch PRIVATE mhf_3ds_tools mhf_stb_image)
    mhf_target_warnings(test_code_patch)
    add_test(NAME ctr_code_patch COMMAND test_code_patch)

    # Both cartridge readers use synthetic files laid out as the games' own.
    foreach(game mh3u mh4u)
        foreach(test wiki wiki_items wiki_equipment wiki_quests)
            add_executable(test_${game}_${test} ${PROJECT_SOURCE_DIR}/games/${game}/tests/test_${test}.cpp)
            target_include_directories(test_${game}_${test} PRIVATE ${PROJECT_SOURCE_DIR}/tests/support ${PROJECT_SOURCE_DIR}/games/${game}/wiki)
            target_link_libraries(test_${game}_${test} PRIVATE mhf_${game}_wiki)
            mhf_target_warnings(test_${game}_${test})
            add_test(NAME ${game}_${test} COMMAND test_${game}_${test})
        endforeach()
    endforeach()
    add_executable(test_mh3u_wiki_icons ${PROJECT_SOURCE_DIR}/games/mh3u/tests/test_wiki_icons.cpp)
    target_include_directories(test_mh3u_wiki_icons PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mh3u_wiki_icons PRIVATE mhf_mh3u_wiki)
    mhf_target_warnings(test_mh3u_wiki_icons)
    add_test(NAME mh3u_wiki_icons COMMAND test_mh3u_wiki_icons)

    add_executable(test_ctr_runtime tests/test_ctr_runtime.cpp)
    target_include_directories(test_ctr_runtime PRIVATE ${PROJECT_SOURCE_DIR}/tests/support ${PROJECT_SOURCE_DIR}/games)
    target_link_libraries(test_ctr_runtime PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_ctr_runtime)
    add_test(NAME ctr_runtime COMMAND test_ctr_runtime)

    # The pictures between two of 3 Ultimate's.
    add_executable(test_ctr_between tests/test_between.cpp)
    target_include_directories(test_ctr_between PRIVATE gpu ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_between PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_ctr_between)
    add_test(NAME ctr_between COMMAND test_ctr_between)

    # The quest HUD at a smaller size, in 4 Ultimate and 3 Ultimate.
    add_executable(test_mh4u_hud_size ${PROJECT_SOURCE_DIR}/games/mh4u/tests/test_hud_size.cpp)
    target_include_directories(test_mh4u_hud_size PRIVATE gpu ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mh4u_hud_size PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_mh4u_hud_size)
    add_test(NAME mh4u_hud_size COMMAND test_mh4u_hud_size)
    add_executable(test_mh4u_analog_camera ${PROJECT_SOURCE_DIR}/games/mh4u/tests/test_analog_camera.cpp)
    target_include_directories(test_mh4u_analog_camera PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mh4u_analog_camera PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_mh4u_analog_camera)
    add_test(NAME mh4u_analog_camera COMMAND test_mh4u_analog_camera)
    add_executable(test_mh4u_circle_pad_pro ${PROJECT_SOURCE_DIR}/games/mh4u/tests/test_circle_pad_pro.cpp)
    target_include_directories(test_mh4u_circle_pad_pro PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mh4u_circle_pad_pro PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_mh4u_circle_pad_pro)
    add_test(NAME mh4u_circle_pad_pro COMMAND test_mh4u_circle_pad_pro)

    add_executable(test_ctr_pica tests/test_ctr_pica.cpp)
    target_include_directories(test_ctr_pica PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_pica PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_ctr_pica)
    add_test(NAME ctr_pica COMMAND test_ctr_pica)

    add_executable(test_ctr_shader tests/test_ctr_shader.cpp)
    target_include_directories(test_ctr_shader PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_shader PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_ctr_shader)
    add_test(NAME ctr_shader COMMAND test_ctr_shader)

    add_executable(test_ctr_gl_shaders tests/test_ctr_gl_shaders.cpp)
    target_include_directories(test_ctr_gl_shaders PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    mhf_target_warnings(test_ctr_gl_shaders)
    add_test(NAME ctr_gl_shaders COMMAND test_ctr_gl_shaders)
    find_program(MHF_GLSLANG_VALIDATOR NAMES glslangValidator)
    if(MHF_GLSLANG_VALIDATOR)
        add_test(NAME ctr_gl_shaders_glslang
                 COMMAND ${CMAKE_COMMAND}
                     -DTEST_GL_SHADERS=$<TARGET_FILE:test_ctr_gl_shaders>
                     -DGLSLANG=${MHF_GLSLANG_VALIDATOR}
                     -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/gl_shaders_glslang_check
                     -P ${PROJECT_SOURCE_DIR}/platforms/psp/tests/check_gl_shaders_glslang.cmake)
    endif()

    # The same over the vectors ARM uses, on whatever this is built on.
    if(NOT MSVC)
        add_executable(test_ctr_shader_portable tests/test_ctr_shader.cpp gpu/pica_shader.cpp)
        target_compile_definitions(test_ctr_shader_portable PRIVATE MHF_VECTOR4_PORTABLE)
        target_include_directories(test_ctr_shader_portable PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
        target_link_libraries(test_ctr_shader_portable PRIVATE mhf_3ds_runtime mhf_xxhash)
        mhf_target_warnings(test_ctr_shader_portable)
        add_test(NAME ctr_shader_portable COMMAND test_ctr_shader_portable)
    endif()
endif()
