#include "vk_context.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

namespace mhf::psp::vk {

// ---------------------------------------------------------------- function loading

bool Api::load_global(PFN_vkGetInstanceProcAddr get) {
    vkGetInstanceProcAddr = get;
    if (get == nullptr) return false;
#define MHF_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(get(nullptr, #name));
    MHF_VK_GLOBAL(MHF_VK_LOAD)
#undef MHF_VK_LOAD
    return vkCreateInstance != nullptr && vkEnumerateInstanceExtensionProperties != nullptr;
}

bool Api::load_instance(VkInstance instance) {
    bool ok = true;
#define MHF_VK_LOAD(name)                                                                                              \
    name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(instance, #name));                                     \
    if (name == nullptr && std::strstr(#name, "KHR") == nullptr) {                                                     \
        std::fprintf(stderr, "[vulkan] missing %s\n", #name);                                                         \
        ok = false;                                                                                                    \
    }
    MHF_VK_INSTANCE(MHF_VK_LOAD)
#undef MHF_VK_LOAD
    return ok;
}

bool Api::load_device(VkDevice device) {
    bool ok = true;
#define MHF_VK_LOAD(name)                                                                                              \
    name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));                                         \
    if (name == nullptr && std::strstr(#name, "KHR") == nullptr) {                                                     \
        std::fprintf(stderr, "[vulkan] missing %s\n", #name);                                                         \
        ok = false;                                                                                                    \
    }
    MHF_VK_DEVICE(MHF_VK_LOAD)
#undef MHF_VK_LOAD
    return ok;
}

const char *result_name(VkResult result) {
    switch (result) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    default: return "VkResult";
    }
}

bool check(VkResult result, const char *what) {
    if (result >= 0) return true;
    std::fprintf(stderr, "[vulkan] %s failed: %s (%d)\n", what, result_name(result), static_cast<int>(result));
    return false;
}

// ---------------------------------------------------------------- context

std::unique_ptr<Context> Context::create(const WindowHooks &hooks) {
    std::unique_ptr<Context> c(new Context());
    if (!c->api.load_global(hooks.get_instance_proc_addr)) {
        std::fprintf(stderr, "[vulkan] no Vulkan loader\n");
        return nullptr;
    }
    if (!c->create_instance(hooks)) return nullptr;
    if (hooks.create_surface && !hooks.create_surface(c->instance, c->surface)) {
        std::fprintf(stderr, "[vulkan] the window has no Vulkan surface\n");
        return nullptr;
    }
    if (!c->pick_device() || !c->create_device()) return nullptr;
    return c;
}

Context::~Context() {
    if (device != nullptr) {
        api.vkDeviceWaitIdle(device);
        destroy_swapchain();
        api.vkDestroyDevice(device, nullptr);
    }
    if (surface != VK_NULL_HANDLE) api.vkDestroySurfaceKHR(instance, surface, nullptr);
    if (instance != nullptr) api.vkDestroyInstance(instance, nullptr);
}

bool Context::create_instance(const WindowHooks &hooks) {
    std::uint32_t version = VK_API_VERSION_1_0;
    if (api.vkEnumerateInstanceVersion != nullptr) api.vkEnumerateInstanceVersion(&version);
    if (version < VK_API_VERSION_1_1) {
        std::fprintf(stderr, "[vulkan] Vulkan 1.1 needed, the loader has %u.%u\n", VK_API_VERSION_MAJOR(version),
                     VK_API_VERSION_MINOR(version));
        return false;
    }
    std::vector<const char *> extensions;
    for (const auto &e : hooks.instance_extensions) extensions.push_back(e.c_str());
    std::vector<const char *> layers;
    // Debugging: MHF_VULKAN_VALIDATION=1 turns on the validation layer where it is installed.
    if (const char *v = std::getenv("MHF_VULKAN_VALIDATION"); v != nullptr && v[0] == '1') {
        std::uint32_t n = 0;
        api.vkEnumerateInstanceLayerProperties(&n, nullptr);
        std::vector<VkLayerProperties> all(n);
        api.vkEnumerateInstanceLayerProperties(&n, all.data());
        const bool found = std::any_of(all.begin(), all.end(), [](const VkLayerProperties &l) {
            return std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0;
        });
        if (found) layers.push_back("VK_LAYER_KHRONOS_validation");
        else std::fprintf(stderr, "[vulkan] MHF_VULKAN_VALIDATION: the validation layer is not installed\n");
    }
    auto app = vk::make<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.pApplicationName = "MHForever";
    app.pEngineName = "MHForever";
    app.apiVersion = VK_API_VERSION_1_1;
    auto info = vk::make<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    if (!check(api.vkCreateInstance(&info, nullptr, &instance), "vkCreateInstance")) return false;
    return api.load_instance(instance);
}

bool Context::pick_device() {
    std::uint32_t n = 0;
    api.vkEnumeratePhysicalDevices(instance, &n, nullptr);
    std::vector<VkPhysicalDevice> all(n);
    api.vkEnumeratePhysicalDevices(instance, &n, all.data());
    // Debugging: MHF_VULKAN_DEVICE=<index> picks a device by its place in the driver's list (none, and so OpenGL, when
    // that one is not there or cannot draw to the window).
    int forced = -1;
    if (const char *d = std::getenv("MHF_VULKAN_DEVICE")) forced = std::atoi(d);
    int best_score = -1;
    for (std::uint32_t i = 0; i < n; ++i) {
        VkPhysicalDeviceProperties p{};
        api.vkGetPhysicalDeviceProperties(all[i], &p);
        if (p.apiVersion < VK_API_VERSION_1_1) continue;
        std::uint32_t qn = 0;
        api.vkGetPhysicalDeviceQueueFamilyProperties(all[i], &qn, nullptr);
        std::vector<VkQueueFamilyProperties> families(qn);
        api.vkGetPhysicalDeviceQueueFamilyProperties(all[i], &qn, families.data());
        int family = -1;
        for (std::uint32_t q = 0; q < qn && family < 0; ++q) {
            if ((families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) continue;
            VkBool32 present = VK_TRUE;
            if (surface != VK_NULL_HANDLE) api.vkGetPhysicalDeviceSurfaceSupportKHR(all[i], q, surface, &present);
            if (present) family = static_cast<int>(q);
        }
        if (family < 0) continue;
        if (surface != VK_NULL_HANDLE && !has_device_extension(all[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        int score = 0;
        switch (p.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score = 4; break;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score = 3; break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score = 2; break;
        case VK_PHYSICAL_DEVICE_TYPE_CPU: score = 1; break;
        default: break;
        }
        if (forced >= 0) score = static_cast<int>(i) == forced ? 100 : 0;
        if (score > best_score) {
            best_score = score;
            gpu = all[i];
            properties = p;
            queue_family = static_cast<std::uint32_t>(family);
        }
    }
    if (gpu == nullptr || (forced >= 0 && best_score != 100)) {
        gpu = VK_NULL_HANDLE;
        std::fprintf(stderr, "[vulkan] no Vulkan 1.1 device that can draw%s%s\n",
                     surface != VK_NULL_HANDLE ? " to the window" : "", forced >= 0 ? " at MHF_VULKAN_DEVICE" : "");
        return false;
    }
    api.vkGetPhysicalDeviceFeatures(gpu, &features);
    api.vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    std::fprintf(stderr, "[vulkan] device: %s, Vulkan %u.%u.%u (the Vulkan renderer is experimental)\n", properties.deviceName,
                 VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
                 VK_API_VERSION_PATCH(properties.apiVersion));
    return true;
}

bool Context::has_device_extension(VkPhysicalDevice candidate, const char *name) const {
    std::uint32_t n = 0;
    api.vkEnumerateDeviceExtensionProperties(candidate, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> all(n);
    api.vkEnumerateDeviceExtensionProperties(candidate, nullptr, &n, all.data());
    return std::any_of(all.begin(), all.end(), [name](const VkExtensionProperties &e) { return std::strcmp(e.extensionName, name) == 0; });
}

bool Context::create_device() {
    const float priority = 1.0f;
    auto queue_info = vk::make<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    queue_info.queueFamilyIndex = queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    std::vector<const char *> extensions;
    if (surface != VK_NULL_HANDLE) extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    // Only what the renderer can use when it is there; it checks `features` before relying on any of it.
    VkPhysicalDeviceFeatures wanted{};
    wanted.logicOp = features.logicOp;
    wanted.depthClamp = features.depthClamp;
    wanted.dualSrcBlend = features.dualSrcBlend;
    wanted.samplerAnisotropy = features.samplerAnisotropy;
    wanted.independentBlend = features.independentBlend;
    features = wanted;
    auto info = vk::make<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue_info;
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.pEnabledFeatures = &wanted;
    if (!check(api.vkCreateDevice(gpu, &info, nullptr, &device), "vkCreateDevice")) return false;
    if (!api.load_device(device)) return false;
    api.vkGetDeviceQueue(device, queue_family, 0, &queue);
    return true;
}

std::uint32_t Context::memory_type(std::uint32_t type_bits, VkMemoryPropertyFlags wanted,
                                   VkMemoryPropertyFlags preferred) const {
    for (int pass = 0; pass < 2; ++pass) {
        const VkMemoryPropertyFlags need = pass == 0 ? (wanted | preferred) : wanted;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if ((type_bits & (1u << i)) != 0 && (memory.memoryTypes[i].propertyFlags & need) == need) return i;
        }
    }
    return UINT32_MAX;
}

bool Context::format_supports(VkFormat format, VkFormatFeatureFlags wanted, bool optimal) const {
    VkFormatProperties p{};
    api.vkGetPhysicalDeviceFormatProperties(gpu, format, &p);
    const VkFormatFeatureFlags have = optimal ? p.optimalTilingFeatures : p.linearTilingFeatures;
    return (have & wanted) == wanted;
}

// ---------------------------------------------------------------- swapchain

bool Context::create_swapchain(bool vsync, VkExtent2D wanted) {
    if (surface == VK_NULL_HANDLE) return false;
    VkSurfaceCapabilitiesKHR caps{};
    if (!check(api.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "surface capabilities")) return false;
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent = wanted.width != 0 ? wanted : VkExtent2D{960, 544};
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) return false; // minimized: try again later
    std::uint32_t n = 0;
    api.vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    api.vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &n, formats.data());
    if (formats.empty()) return false;
    // A plain 8-bit format: the PSP's colors are shown as they are, without an sRGB conversion.
    // Without one, the first format that is not sRGB (an sRGB one would show the picture too bright).
    VkSurfaceFormatKHR format = formats[0];
    for (const auto &f : formats) {
        if (f.format != VK_FORMAT_B8G8R8A8_SRGB && f.format != VK_FORMAT_R8G8B8A8_SRGB &&
            f.format != VK_FORMAT_A8B8G8R8_SRGB_PACK32) {
            format = f;
            break;
        }
    }
    for (const auto &f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            format = f;
            break;
        }
    }
    api.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    api.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &n, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        for (const VkPresentModeKHR want : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
            if (std::find(modes.begin(), modes.end(), want) != modes.end()) {
                mode = want;
                break;
            }
        }
    }
    // Debugging: MHF_VULKAN_PRESENT=mailbox, immediate or fifo picks the mode, where the driver has it (frame pacing differs
    // between them, by driver).
    if (const char *asked = std::getenv("MHF_VULKAN_PRESENT")) {
        const std::string_view name = asked;
        for (const auto &[known, value] : {std::pair{std::string_view{"mailbox"}, VK_PRESENT_MODE_MAILBOX_KHR},
                                           std::pair{std::string_view{"immediate"}, VK_PRESENT_MODE_IMMEDIATE_KHR},
                                           std::pair{std::string_view{"fifo"}, VK_PRESENT_MODE_FIFO_KHR}}) {
            if (name == known && std::find(modes.begin(), modes.end(), value) != modes.end()) mode = value;
        }
    }
    std::uint32_t count = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount != 0) count = std::min(count, caps.maxImageCount);
    auto info = vk::make<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    info.surface = surface;
    info.minImageCount = count;
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    // Copies out of it are for tests and debugging (vk::Presenter's captures), where the surface allows them.
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) != 0
                            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                            : caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (const VkCompositeAlphaFlagBitsKHR a :
         {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
          VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
        if ((caps.supportedCompositeAlpha & a) != 0) {
            info.compositeAlpha = a;
            break;
        }
    }
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = swapchain;
    VkSwapchainKHR created{};
    const VkResult r = api.vkCreateSwapchainKHR(device, &info, nullptr, &created);
    if (swapchain != VK_NULL_HANDLE) {
        api.vkDeviceWaitIdle(device);
        api.vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }
    if (!check(r, "vkCreateSwapchainKHR")) return false;
    swapchain = created;
    swapchain_format = format;
    swapchain_extent = extent;
    swapchain_usage = info.imageUsage;
    present_mode = mode;
    api.vkGetSwapchainImagesKHR(device, swapchain, &n, nullptr);
    swapchain_images.resize(n);
    api.vkGetSwapchainImagesKHR(device, swapchain, &n, swapchain_images.data());
    return true;
}

void Context::destroy_swapchain() {
    if (swapchain == VK_NULL_HANDLE) return;
    api.vkDeviceWaitIdle(device);
    api.vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
    swapchain_images.clear();
}

} // namespace mhf::psp::vk
