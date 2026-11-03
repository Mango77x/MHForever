# Nintendo 3DS platform (docs/15-mh4u-plan.md). M0: reading the player's decrypted image; the runtime comes later.

add_library(mhf_3ds_tools STATIC tools/ctr_image.cpp)
target_include_directories(mhf_3ds_tools PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tools)
mhf_target_warnings(mhf_3ds_tools)

# Developer tool: identifies a copy and checks its executable (docs/15-mh4u-plan.md, M0). Prints no game content.
add_executable(mhf_3ds_info tools/info_main.cpp)
target_link_libraries(mhf_3ds_info PRIVATE mhf_3ds_tools)
mhf_target_warnings(mhf_3ds_info)

if(MHF_BUILD_TESTS)
    add_executable(test_ctr_image tests/test_ctr_image.cpp)
    target_include_directories(test_ctr_image PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_ctr_image PRIVATE mhf_3ds_tools)
    mhf_target_warnings(test_ctr_image)
    add_test(NAME ctr_image COMMAND test_ctr_image)
endif()
