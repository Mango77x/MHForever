# Nintendo 3DS platform (docs/15-mh4u-plan.md). M0: reading the player's decrypted image. M1: the runtime that runs
# 3dsrecomp's code, up to the first request to a system service.

add_library(mhf_3ds_tools STATIC tools/ctr_image.cpp tools/code_patch.cpp)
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
    runtime/scheduler.cpp
    runtime/fs.cpp
    runtime/system.cpp
    runtime/gpu.cpp
    runtime/dsp.cpp
    runtime/dsp_voices.cpp
    runtime/interpreter.cpp
    runtime/y2r.cpp
    runtime/ir.cpp
    runtime/sampler.cpp
    gpu/pica.cpp
    gpu/pica_shader.cpp
    gpu/pica_raster.cpp
    gpu/pica_proctex.cpp
    gpu/pica_lighting.cpp
    gpu/work_thread.cpp
)
target_include_directories(mhf_3ds_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runtime ${CMAKE_CURRENT_SOURCE_DIR}/gpu)
target_link_libraries(mhf_3ds_runtime PUBLIC mhf_3ds_tools ${CMAKE_DL_LIBS} PRIVATE mhf_xxhash)
if(WIN32)
    target_link_libraries(mhf_3ds_runtime PRIVATE dbghelp winmm)
endif()
mhf_target_warnings(mhf_3ds_runtime)

# Developer tool: runs a title's recompiled code (a library 3dsrecomp built) until the runtime cannot go further.
add_executable(mhf_3ds_run runtime/run_main.cpp)
target_link_libraries(mhf_3ds_run PRIVATE mhf_3ds_runtime)
mhf_target_warnings(mhf_3ds_run)

# Developer tool: the same in a window, with both screens and a controller, the keyboard and the mouse.
if(MHF_WITH_SDL)
    add_executable(mhf_3ds_play runtime/play_main.cpp runtime/play_menu.cpp gpu/pica_gl.cpp gpu/texture_pack.cpp)
    target_include_directories(mhf_3ds_play PRIVATE gpu ${PROJECT_SOURCE_DIR}/games/mh4u)
    target_link_libraries(mhf_3ds_play PRIVATE mhf_3ds_runtime mhf_game_menu mhf_xxhash mhf_cityhash mhf_stb_image)
    mhf_target_warnings(mhf_3ds_play)
    if(WIN32)
        target_sources(mhf_3ds_play PRIVATE ${MHF_WINDOWS_ICON_RC})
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

    add_executable(test_ctr_runtime tests/test_ctr_runtime.cpp)
    target_include_directories(test_ctr_runtime PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_runtime PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_ctr_runtime)
    add_test(NAME ctr_runtime COMMAND test_ctr_runtime)

    add_executable(test_ctr_pica tests/test_ctr_pica.cpp)
    target_include_directories(test_ctr_pica PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_pica PRIVATE mhf_3ds_runtime)
    mhf_target_warnings(test_ctr_pica)
    add_test(NAME ctr_pica COMMAND test_ctr_pica)
endif()
