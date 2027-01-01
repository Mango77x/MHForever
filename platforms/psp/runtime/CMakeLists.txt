# PSP runtime: kernel, scheduler and HLE modules for recompiled programs (docs/05-runtime-hle.md).

add_library(mhf_psp_runtime STATIC
    src/adhoc_link_aemu.cpp
    src/adhoc_sockets.cpp
    src/adhocctl.cpp
    src/code_mods.cpp
    src/direct_sockets.cpp
    src/fiber.cpp
    src/frame_dump.cpp
    src/hle_display.cpp
    src/host_network.cpp
    src/hunterverse.cpp
    src/hle_ge.cpp
    src/hle_io.cpp
    src/hle_media.cpp
    src/hle_mpeg.cpp
    src/hle_atrac.cpp
    src/media/atrac_decoder.cpp
    src/media/avc_decoder.cpp
    src/media/psmf_demuxer.cpp
    src/hle_utility.cpp
    src/key_pad.cpp
    src/hle_font.cpp
    src/hle_sas.cpp
    src/hle_savedata.cpp
    src/hle_misc.cpp
    src/hle_net.cpp
    src/hle_net_sockets.cpp
    src/hle_sysmem.cpp
    src/hle_system.cpp
    src/hle_thread.cpp
    src/interpreter.cpp
    src/interpreter_vfpu.cpp
    src/kernel.cpp
    src/profiler.cpp
    src/runtime.cpp
    src/sysmem.cpp
    ../gpu/ge.cpp
)
# What is PUBLIC here is in the command of every generated file: one folder more compiles every game again, for hours.
target_include_directories(mhf_psp_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/../gpu ${PROJECT_SOURCE_DIR}/core)
# scePauth (a game's own protected data) uses the PRX decrypter the installer uses.
if(NOT TARGET mhf_prx)
    add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/ppsspp_prx ${PROJECT_BINARY_DIR}/third_party/ppsspp_prx)
endif()
target_link_libraries(mhf_psp_runtime PUBLIC psprecomp_core mhf_psp_tools
    PRIVATE mhf_core mhf_stb_truetype mhf_save_crypto mhf_aemu_postoffice mhf_prx)
mhf_target_warnings(mhf_psp_runtime)
# fiber.cpp sets _XOPEN_SOURCE before its first header (Darwin's ucontext_t is only complete with it): the standard
# headers precompiled for the rest of the library would come first and leave the contexts too small.
set_source_files_properties(src/fiber.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# The movies: FFmpeg's H.264 decoder (cmake/ffmpeg.cmake).
mhf_use_ffmpeg(mhf_psp_runtime)
if(WIN32)
    target_link_libraries(mhf_psp_runtime PRIVATE winmm dbghelp) # timeBeginPeriod; the sampling profiler (profiler.cpp)
endif()

# mhf_psp_copy_fonts(<target>): puts the free fonts used by sceLibFont next to the executable, in fonts/, and the HD
# text drawn from them (assets/hd-text, a texture pack the GL frontend draws with or without the player's) in
# fonts/hd-text/. Programs of one folder share one copy: when each made its own, two at once could fail the build.
function(mhf_psp_copy_fonts target)
    string(MD5 folder "${CMAKE_CURRENT_BINARY_DIR}")
    set(fonts mhf_fonts_${folder})
    if(TARGET ${fonts})
        add_dependencies(${target} ${fonts})
        return()
    endif()
    add_custom_target(${fonts}
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${target}>/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/LiberationSans-Regular.ttf
                ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/LICENSE
                $<TARGET_FILE_DIR:${target}>/fonts/
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MHF_NOTO_SANS_JP}
                $<TARGET_FILE_DIR:${target}>/fonts/NotoSansJP-Regular.otf
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_SOURCE_DIR}/third_party/fonts/noto-sans-jp/LICENSE
                $<TARGET_FILE_DIR:${target}>/fonts/LICENSE-NotoSansJP
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${PROJECT_SOURCE_DIR}/assets/hd-text
                $<TARGET_FILE_DIR:${target}>/fonts/hd-text
        VERBATIM)
    add_dependencies(${target} ${fonts})
endfunction()

# mhf_add_recompiled_program(<name> ELF <path> [PARTS <n>] [MAIN <source>])
# Recompiles <path> at build time with mhf_recomp and links the output with the runtime into executable <name>.
# The generated sources live in the build tree only (never committed, CONTRIBUTING.md).
function(mhf_add_recompiled_program name)
    cmake_parse_arguments(ARG "" "ELF;PARTS;MAIN;DEPENDS" "" ${ARGN})
    if(NOT ARG_PARTS)
        set(ARG_PARTS 4)
    endif()
    if(NOT ARG_MAIN)
        set(ARG_MAIN ${PROJECT_SOURCE_DIR}/platforms/psp/runtime/host/homebrew_main.cpp)
    endif()
    set(out ${CMAKE_CURRENT_BINARY_DIR}/generated/${name})
    set(sources ${out}/${name}.hpp ${out}/${name}_table.cpp)
    math(EXPR last "${ARG_PARTS} - 1")
    foreach(i RANGE ${last})
        list(APPEND sources ${out}/${name}_part${i}.cpp)
    endforeach()
    add_custom_command(
        OUTPUT ${sources}
        COMMAND mhf_recomp --elf ${ARG_ELF} --out ${out} --name ${name} --parts ${ARG_PARTS}
        DEPENDS mhf_recomp ${ARG_ELF} ${ARG_DEPENDS}
        COMMENT "Recompiling ${name}"
        VERBATIM)
    add_executable(${name} ${ARG_MAIN} ${sources})
    target_include_directories(${name} PRIVATE ${out})
    target_compile_definitions(${name} PRIVATE MHF_PROGRAM=${name})
    target_link_libraries(${name} PRIVATE mhf_psp_runtime)
    if(TARGET mhf_psp_frontend)
        target_link_libraries(${name} PRIVATE mhf_psp_frontend)
    endif()
    mhf_psp_copy_fonts(${name})
    # Generated code: no warnings, keep optimization even in debug builds so large functions stay manageable.
    if(MSVC)
        set_source_files_properties(${sources} PROPERTIES COMPILE_OPTIONS "/w;/bigobj")
    else()
        set_source_files_properties(${sources} PROPERTIES COMPILE_OPTIONS "-w;-O1")
    endif()
endfunction()
