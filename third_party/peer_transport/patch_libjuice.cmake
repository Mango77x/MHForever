# The pinned libjuice casts typed callbacks to incompatible function pointers. Apply once
# during FetchContent's patch step, including when reconfiguring an existing checkout.
find_package(Git REQUIRED)
set(patch "${CMAKE_CURRENT_LIST_DIR}/picohash-callbacks.patch")
execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${patch}"
    WORKING_DIRECTORY "${JUICE_DIR}" RESULT_VARIABLE applied ERROR_QUIET)
if(NOT applied EQUAL 0)
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${patch}"
        WORKING_DIRECTORY "${JUICE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endif()
