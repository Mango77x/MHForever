# Nintendo Wii U platform: rpxrecomp.py writes a game's PowerPC code as C (recomp/), the runtime stands in for the console.
if(MHF_WITH_SDL)
    add_executable(mhf_wiiu_play
        runtime/play_main.cpp
        runtime/archive.cpp
        runtime/threads.cpp
        runtime/system.cpp
        runtime/files.cpp
        runtime/gx2.cpp
        runtime/gl_draw.cpp
        runtime/latte_shader.cpp
        runtime/latte_tiles.cpp
        runtime/sound.cpp
        runtime/controls.cpp
        runtime/movie.cpp
        runtime/profile.cpp
        ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/src/media/avc_decoder.cpp
        runtime/window.cpp)
    target_link_libraries(mhf_wiiu_play PRIVATE mhf_basisu mhf_stb_image mhf_xxhash SDL3::SDL3 ${CMAKE_DL_LIBS})
    target_include_directories(mhf_wiiu_play SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/basisu/zstd)
    target_include_directories(mhf_wiiu_play PRIVATE ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/src)
    mhf_use_ffmpeg(mhf_wiiu_play)
    if(WIN32)
        target_link_libraries(mhf_wiiu_play PRIVATE opengl32)
    endif()
    mhf_target_warnings(mhf_wiiu_play)
endif()
