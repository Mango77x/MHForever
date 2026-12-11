# Dumps every program of the PSP renderer with test_gl_shaders, as desktop GLSL 3.30 and as OpenGL ES 3.00 (what Android
# compiles), and compiles and links each pair with glslangValidator -l.
foreach(var IN ITEMS TEST_GL_SHADERS GLSLANG WORK_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "missing required variable: ${var}")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
execute_process(COMMAND "${TEST_GL_SHADERS}" --dump "${WORK_DIR}" RESULT_VARIABLE dump_rc)
if(NOT dump_rc EQUAL 0)
    message(FATAL_ERROR "test_gl_shaders --dump failed with exit code ${dump_rc}")
endif()

file(GLOB vertex_stages RELATIVE "${WORK_DIR}" "${WORK_DIR}/*.vert")
list(LENGTH vertex_stages count)
if(count LESS 2)
    message(FATAL_ERROR "test_gl_shaders --dump wrote no shaders")
endif()
set(failed "")
foreach(vertex IN LISTS vertex_stages)
    string(REGEX REPLACE "\\.vert$" "" program "${vertex}")
    execute_process(
        COMMAND "${GLSLANG}" -l "${WORK_DIR}/${program}.vert" "${WORK_DIR}/${program}.frag"
        RESULT_VARIABLE glsl_rc
        OUTPUT_VARIABLE glsl_out
        ERROR_VARIABLE glsl_out)
    if(NOT glsl_rc EQUAL 0)
        message(STATUS "${program}:\n${glsl_out}")
        list(APPEND failed "${program}")
    endif()
endforeach()
if(failed)
    message(FATAL_ERROR "glslangValidator rejected: ${failed}")
endif()
message(STATUS "glslangValidator took all ${count} programs")
