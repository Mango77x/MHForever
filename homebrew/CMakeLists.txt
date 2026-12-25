# Our own PSP test programs (docs/10-roadmap.md phase 1). They are built with the pspdev toolchain when it is
# available (PSPDEV environment variable or /opt/pspdev), recompiled with mhf_recomp and run natively as tests.

set(MHF_PSPDEV "$ENV{PSPDEV}" CACHE PATH "pspdev toolchain root")
if(NOT MHF_PSPDEV AND EXISTS /opt/pspdev/bin/psp-gcc)
    set(MHF_PSPDEV /opt/pspdev CACHE PATH "pspdev toolchain root" FORCE)
endif()
if(NOT MHF_PSPDEV OR NOT EXISTS ${MHF_PSPDEV}/bin/psp-gcc${CMAKE_EXECUTABLE_SUFFIX})
    message(STATUS "pspdev not found: homebrew tests disabled")
    return()
endif()
find_program(MHF_MAKE NAMES make gmake REQUIRED)

# mhf_add_homebrew(<name> EXPECT <regex>)
function(mhf_add_homebrew name)
    cmake_parse_arguments(ARG "" "EXPECT" "" ${ARGN})
    set(src ${CMAKE_CURRENT_SOURCE_DIR}/${name})
    set(work ${CMAKE_CURRENT_BINARY_DIR}/${name}_psp)
    file(GLOB inputs CONFIGURE_DEPENDS ${src}/*)
    add_custom_command(
        OUTPUT ${work}/${name}.elf
        COMMAND ${CMAKE_COMMAND} -E make_directory ${work}
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${src} ${work}
        COMMAND ${CMAKE_COMMAND} -E env PATH=${MHF_PSPDEV}/bin:$ENV{PATH} PSPDEV=${MHF_PSPDEV}
                PSPSDK=${MHF_PSPDEV}/psp/sdk ${MHF_MAKE} -C ${work} --no-print-directory
        DEPENDS ${inputs}
        COMMENT "Building homebrew ${name} with pspdev"
        VERBATIM)
    add_custom_target(${name}_elf DEPENDS ${work}/${name}.elf)
    mhf_add_recompiled_program(hb_${name} ELF ${work}/${name}.elf PARTS 2)
    add_dependencies(hb_${name} ${name}_elf)
    add_test(NAME homebrew_${name} COMMAND hb_${name} ${work}/${name}.elf --memstick ${work}/memstick)
    set_tests_properties(homebrew_${name} PROPERTIES PASS_REGULAR_EXPRESSION "${ARG_EXPECT}" TIMEOUT 60)
    # Same program run entirely by the fallback interpreter, so interpreter and recompiler stay in agreement.
    add_test(NAME homebrew_${name}_interpreted COMMAND hb_${name} ${work}/${name}.elf --memstick ${work}/memstick)
    set_tests_properties(homebrew_${name}_interpreted PROPERTIES PASS_REGULAR_EXPRESSION "${ARG_EXPECT}" TIMEOUT 60
                         ENVIRONMENT "MHF_INTERPRET_ONLY=1")
    # Both share the program's memory stick folder: never at the same time (ctest -j).
    set_tests_properties(homebrew_${name} homebrew_${name}_interpreted PROPERTIES RESOURCE_LOCK ${work}/memstick)
endfunction()

mhf_add_homebrew(hello EXPECT "hello from the PSP runtime\ncount 1\ncount 2\ncount 3")
mhf_add_homebrew(cputest EXPECT "cputest: [0-9]+ passed, 0 failed")
mhf_add_homebrew(threadtest EXPECT "threadtest: [0-9]+ passed, 0 failed")
mhf_add_homebrew(getest EXPECT "getest: [0-9]+ passed, 0 failed")
mhf_add_homebrew(vfputest EXPECT "vfputest: [0-9]+ passed, 0 failed")
mhf_add_homebrew(savetest EXPECT "savetest: [0-9]+ passed, 0 failed")
mhf_add_homebrew(fonttest EXPECT "fonttest: [0-9]+ passed, 0 failed")
mhf_add_homebrew(motiontest EXPECT "motiontest: done")

# The GE test once more through the OpenGL renderer (offscreen, results read back into VRAM), when a frontend exists.
if(TARGET mhf_psp_frontend)
    set(work ${CMAKE_CURRENT_BINARY_DIR}/getest_psp)
    add_test(NAME homebrew_getest_opengl COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window)
    set_tests_properties(homebrew_getest_opengl PROPERTIES PASS_REGULAR_EXPRESSION "getest: [0-9]+ passed, 0 failed"
                         TIMEOUT 60 LABELS opengl ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;MHF_GL_READBACK=1")
    # Without the read back: the pixels checked come from the copy of the picture shown and from block transfers.
    add_test(NAME homebrew_getest_opengl_screen COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window)
    set_tests_properties(homebrew_getest_opengl_screen PROPERTIES PASS_REGULAR_EXPRESSION "getest: [0-9]+ passed, 0 failed"
                         TIMEOUT 60 LABELS opengl ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen")
endif()

# The Vulkan renderer (issue #216; lavapipe in CI): the GE test through it, its targets read back into VRAM (skipped
# where there is no Vulkan), and three times where Vulkan cannot start, which must fall back to OpenGL: without a loader
# and with a loader that finds no driver (SDL makes no window for Vulkan), and with no such device (the window made for
# Vulkan is made again for OpenGL).
if(TARGET mhf_psp_frontend AND TARGET mhf_vulkan_headers)
    set(work ${CMAKE_CURRENT_BINARY_DIR}/getest_psp)
    add_test(NAME homebrew_getest_vulkan
             COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window --renderer vulkan)
    set_tests_properties(homebrew_getest_vulkan PROPERTIES PASS_REGULAR_EXPRESSION "getest: [0-9]+ passed, 0 failed"
                         SKIP_REGULAR_EXPRESSION "no Vulkan: using OpenGL" FAIL_REGULAR_EXPRESSION "Vulkan device was lost"
                         TIMEOUT 60 LABELS vulkan
                         ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;MHF_VK_READBACK=1;ASAN_OPTIONS=detect_leaks=0")
    # Without the read back, as a game runs: the pixels checked come from the copy of the picture shown and from block
    # transfers out of the render targets.
    add_test(NAME homebrew_getest_vulkan_screen
             COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window --renderer vulkan)
    set_tests_properties(homebrew_getest_vulkan_screen PROPERTIES PASS_REGULAR_EXPRESSION "getest: [0-9]+ passed, 0 failed"
                         SKIP_REGULAR_EXPRESSION "no Vulkan: using OpenGL" FAIL_REGULAR_EXPRESSION "Vulkan device was lost"
                         TIMEOUT 60 LABELS vulkan ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;ASAN_OPTIONS=detect_leaks=0")
    add_test(NAME homebrew_getest_vulkan_fallback
             COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window --renderer vulkan)
    set_tests_properties(homebrew_getest_vulkan_fallback PROPERTIES
                         PASS_REGULAR_EXPRESSION "no Vulkan: using OpenGL.*getest: [0-9]+ passed, 0 failed"
                         TIMEOUT 60 LABELS "vulkan;opengl"
                         ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;MHF_GL_READBACK=1;SDL_VULKAN_LIBRARY=mhf-no-such-vulkan-loader")
    add_test(NAME homebrew_getest_vulkan_no_driver
             COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window --renderer vulkan)
    set_tests_properties(homebrew_getest_vulkan_no_driver PROPERTIES
                         PASS_REGULAR_EXPRESSION "no Vulkan: using OpenGL.*getest: [0-9]+ passed, 0 failed"
                         TIMEOUT 60 LABELS "vulkan;opengl"
                         ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;MHF_GL_READBACK=1;VK_ICD_FILENAMES=mhf-no-such-driver.json;VK_DRIVER_FILES=mhf-no-such-driver.json")
    add_test(NAME homebrew_getest_vulkan_no_device
             COMMAND hb_getest ${work}/getest.elf --memstick ${work}/memstick --window --renderer vulkan)
    set_tests_properties(homebrew_getest_vulkan_no_device PROPERTIES
                         PASS_REGULAR_EXPRESSION "no Vulkan: using OpenGL.*getest: [0-9]+ passed, 0 failed"
                         TIMEOUT 60 LABELS "vulkan;opengl"
                         ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;MHF_GL_READBACK=1;MHF_VULKAN_DEVICE=99;ASAN_OPTIONS=detect_leaks=0")
endif()

# Frame interpolation (docs/05-runtime-hle.md): motiontest with it on, pictures checked for even motion.
if(TARGET mhf_psp_frontend)
    set(work ${CMAKE_CURRENT_BINARY_DIR}/motiontest_psp)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME homebrew_motiontest_interpolation
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/check_interpolation.py
                         $<TARGET_FILE:hb_motiontest> ${work}/motiontest.elf ${work}/memstick 60 90 120 180)
        set_tests_properties(homebrew_motiontest_interpolation PROPERTIES TIMEOUT 300 LABELS opengl)
    endif()
endif()
