# Vulkan headers for the Vulkan renderer (platforms/psp/frontend/vk_*, issue #216): the Khronos headers SDL3 carries
# (Apache-2.0 or MIT), so every platform builds against the same ones and no Vulkan SDK is needed. Headers only: the
# renderer loads Vulkan at run time through SDL (SDL_Vulkan_GetVkGetInstanceProcAddr), so nothing links against a Vulkan
# library and a machine without Vulkan still runs OpenGL. Without them the renderer is left out.
# SDL3 is fetched in core/, another directory scope: its source directory is asked for here.
include(FetchContent)
FetchContent_GetProperties(SDL3)
set(_mhf_vulkan_include "${sdl3_SOURCE_DIR}/src/video/khronos")
if(NOT EXISTS "${_mhf_vulkan_include}/vulkan/vulkan.h")
    find_path(_mhf_vulkan_include_system vulkan/vulkan.h)
    set(_mhf_vulkan_include "${_mhf_vulkan_include_system}")
endif()
if(_mhf_vulkan_include AND EXISTS "${_mhf_vulkan_include}/vulkan/vulkan.h")
    add_library(mhf_vulkan_headers INTERFACE)
    target_include_directories(mhf_vulkan_headers SYSTEM INTERFACE "${_mhf_vulkan_include}")
    target_compile_definitions(mhf_vulkan_headers INTERFACE VK_NO_PROTOTYPES)
else()
    message(STATUS "mhf: no Vulkan headers: the Vulkan renderer is left out")
endif()
