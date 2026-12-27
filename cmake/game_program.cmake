# mhf_add_game_program(<target> <sources>...): a game's program, the one the launcher starts.
#
# On Windows and Linux it is an executable. On Android it is the shared library lib<output name>.so that the app's
# SDL activity loads in its game process and starts through SDL_main (platforms/android/sdl_main.c), which calls the
# program's own main(). The library carries SDL's Java side itself: SDL's JNI_OnLoad registers every function SDL's
# Java classes call, so keeping JNI_OnLoad brings in the rest. The touch controls are one more SDL gamepad
# (platforms/android/touch_pad.cpp).
function(mhf_add_game_program target)
    if(ANDROID)
        add_library(${target} SHARED ${ARGN} ${PROJECT_SOURCE_DIR}/platforms/android/sdl_main.c
                                     ${PROJECT_SOURCE_DIR}/platforms/android/touch_pad.cpp)
        target_link_libraries(${target} PRIVATE mhf_core SDL3::SDL3-static android log)
        # Pages of 16 KB, which newer Android devices use. -Bsymbolic binds the library's symbols to itself, which
        # FFmpeg's arm64 assembly needs in a shared library (the CI job android links it the same way).
        target_link_options(${target} PRIVATE -Wl,--undefined=JNI_OnLoad -Wl,-z,max-page-size=16384 -Wl,-Bsymbolic
                                              -Wl,--no-undefined)
    else()
        add_executable(${target} ${ARGN})
    endif()
    if(CMAKE_CURRENT_SOURCE_DIR MATCHES "/games/") # not the 3DS runtime nor the tests made this way
        set_property(GLOBAL APPEND PROPERTY MHF_GAME_PROGRAMS ${target}) # the launcher puts them beside it
    endif()
endfunction()
