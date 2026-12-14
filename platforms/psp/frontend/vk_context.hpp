#pragma once

// The Vulkan device of the Vulkan renderer, and the swapchain of the window it shows its pictures in (issue #216).
//
// Made from what the host gives (host::VulkanWindow): its vkGetInstanceProcAddr and a function making the window's
// surface. Without a window (tests) there is no surface and no swapchain. Vulkan 1.1 and VK_KHR_swapchain are the
// baseline (lavapipe, the Steam Deck, older GPUs, Android later).

#include "vk_api.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mhf::psp::vk {

struct WindowHooks {
    PFN_vkGetInstanceProcAddr get_instance_proc_addr{};
    std::vector<std::string> instance_extensions; // what create_surface needs (none without a window)
    std::function<bool(VkInstance, VkSurfaceKHR &)> create_surface; // empty: draw off screen
    // The window's drawing area in pixels, for surfaces that leave the swapchain's size to the caller (Wayland).
    std::function<void(int &, int &)> pixel_size;
};

class Context {
public:
    // Returns nullptr (after logging why) when no usable device is there.
    [[nodiscard]] static std::unique_ptr<Context> create(const WindowHooks &hooks);
    ~Context();
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;

    Api api;
    VkInstance instance{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice gpu{};
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkDevice device{};
    VkQueue queue{};
    std::uint32_t queue_family{};

    // A memory type among `type_bits` with `wanted`; falls back to one without `preferred` extras. UINT32_MAX if none.
    [[nodiscard]] std::uint32_t memory_type(std::uint32_t type_bits, VkMemoryPropertyFlags wanted,
                                            VkMemoryPropertyFlags preferred = 0) const;
    [[nodiscard]] bool format_supports(VkFormat format, VkFormatFeatureFlags features, bool optimal = true) const;

    // ---- swapchain (only with a surface)
    // (Re)creates it for the surface's current size. `vsync`: FIFO; otherwise the emulated vblank paces and the
    // swapchain must not wait (MAILBOX, else IMMEDIATE, else FIFO when the driver offers nothing else).
    bool create_swapchain(bool vsync, VkExtent2D wanted = {});
    void destroy_swapchain();
    VkSwapchainKHR swapchain{};
    VkSurfaceFormatKHR swapchain_format{};
    VkExtent2D swapchain_extent{};
    VkImageUsageFlags swapchain_usage{};
    VkPresentModeKHR present_mode{};
    std::vector<VkImage> swapchain_images;

private:
    Context() = default;
    bool create_instance(const WindowHooks &hooks);
    bool pick_device();
    bool create_device();
    [[nodiscard]] bool has_device_extension(VkPhysicalDevice candidate, const char *name) const;
};

// Logs "[vulkan] <what> failed: <result>" and returns false when `result` is an error.
bool check(VkResult result, const char *what);

} // namespace mhf::psp::vk
