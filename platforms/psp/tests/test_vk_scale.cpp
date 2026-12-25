// The Vulkan renderer when the internal resolution changes while playing: what was drawn stays, a resolution there is no
// memory for is not taken, and the picture never stops. Also a framebuffer copy that reaches past its source. Made-up
// draws, no game data; image memory is limited by standing in for vkAllocateMemory. The pictures shown are read from the
// folder MHF_VK_DUMP names, which is also the argument. Exits with 77 (CTest SKIP_RETURN_CODE) without a usable device.
#include "ge.hpp"
#include "gl_backend.hpp"
#include "vk_backend.hpp"

#include "check.hpp"
#include "host/sdl_host.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace mhf::psp;

namespace {

constexpr VkDeviceSize kNoLimit = ~VkDeviceSize{0};
VkDeviceSize largest = kNoLimit, budget = kNoLimit, used = 0; // for images: one allocation, all of them, now
bool for_image = false;                                       // what the next allocation is for
std::map<VkDeviceMemory, VkDeviceSize> sizes;
PFN_vkGetImageMemoryRequirements image_requirements;
PFN_vkGetBufferMemoryRequirements buffer_requirements;
PFN_vkAllocateMemory allocate_memory;
PFN_vkFreeMemory free_memory;

VKAPI_ATTR void VKAPI_CALL on_image(VkDevice d, VkImage i, VkMemoryRequirements *r) {
    for_image = true;
    image_requirements(d, i, r);
}
VKAPI_ATTR void VKAPI_CALL on_buffer(VkDevice d, VkBuffer b, VkMemoryRequirements *r) {
    for_image = false;
    buffer_requirements(d, b, r);
}
VKAPI_ATTR VkResult VKAPI_CALL on_allocate(VkDevice d, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *c, VkDeviceMemory *m) {
    if (for_image && (info->allocationSize > largest || used + info->allocationSize > budget)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const VkResult r = allocate_memory(d, info, c, m);
    if (r == VK_SUCCESS && for_image) {
        sizes[*m] = info->allocationSize;
        used += info->allocationSize;
    }
    return r;
}
VKAPI_ATTR void VKAPI_CALL on_free(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *c) {
    if (const auto it = sizes.find(m); it != sizes.end()) {
        used -= it->second;
        sizes.erase(it);
    }
    free_memory(d, m, c);
}

constexpr std::uint32_t kSecond = 0x88000u; // the other framebuffer
std::filesystem::path folder;

struct Rig {
    psprecomp::GuestMemory memory{32u * 1024u * 1024u};
    LiveSettings live;
    std::unique_ptr<gpu::Backend> backend;
    gpu::Ge ge{memory};
    unsigned long shown = 0;

    Rig(vk::Context &context, int scale) {
        std::filesystem::remove_all(folder);
        std::filesystem::create_directories(folder);
        backend = make_vulkan_backend(context, nullptr, scale, memory, TextureFilter::Auto, nullptr, &live);
        ge.set_backend(backend.get());
    }
    void run(std::vector<std::uint32_t> list) {
        list.push_back(0x0C000000u); // end
        std::memcpy(memory.raw_pointer(0x08100000u, static_cast<std::uint32_t>(list.size() * 4)), list.data(), list.size() * 4);
        ge.run(0x08100000u, 0, {});
    }
    void show(std::uint32_t framebuffer) {
        backend->flush();
        backend->present(0x04000000u + framebuffer, 512, 3);
        ++shown;
    }
    // One picture: a green square, 40 wide, at x, rows 100 to 139, with `background` a red one behind it.
    void flip(int x, bool background = true, std::uint32_t framebuffer = 0) {
        std::vector<std::uint8_t> v;
        const auto vertex = [&](std::uint32_t colour, int px, int py) {
            const std::int16_t p[3] = {static_cast<std::int16_t>(px), static_cast<std::int16_t>(py), 0};
            const std::size_t at = v.size();
            v.resize(at + 12);
            std::memcpy(&v[at], &colour, 4);
            std::memcpy(&v[at + 4], p, 6);
        };
        if (background) vertex(0xFF0000FFu, 0, 0), vertex(0xFF0000FFu, 480, 272);
        vertex(0xFF00FF00u, x, 100), vertex(0xFF00FF00u, x + 40, 140);
        std::memcpy(memory.raw_pointer(0x08200000u, static_cast<std::uint32_t>(v.size())), v.data(), v.size());
        const auto cmd = [](std::uint32_t c, std::uint32_t value) { return c << 24u | value; };
        run({cmd(0x9C, framebuffer), cmd(0x9D, 512), cmd(0xD2, 3), cmd(0xD4, 0), cmd(0xD5, 479u | 271u << 10u), cmd(0x1E, 0),
             cmd(0x21, 0), cmd(0x22, 0), cmd(0x23, 0), cmd(0x12, 1u << 23u | 7u << 2u | 2u << 7u), cmd(0x10, 0x080000u),
             cmd(0x01, 0x200000u), cmd(0x04, 6u << 16u | (background ? 4u : 2u))});
        show(framebuffer);
    }
    // The last picture shown: how wide it is, and its colour (RRGGBB) at a place of the PSP's 480x272.
    std::uint32_t at(int x, int y, int *width = nullptr) const {
        char name[32];
        std::snprintf(name, sizeof name, "vk_%06lu.ppm", shown);
        std::ifstream file(folder / name, std::ios::binary);
        std::string kind;
        int w = 0, h = 0, most = 0;
        if (!(file >> kind >> w >> h >> most) || w <= 0 || h <= 0) return 0x1000000u; // no picture
        file.get();
        if (width != nullptr) *width = w;
        file.seekg((static_cast<std::streamoff>(y * h / 272) * w + x * w / 480) * 3, std::ios::cur);
        unsigned char c[3] = {};
        file.read(reinterpret_cast<char *>(c), 3);
        return static_cast<std::uint32_t>(c[0] << 16 | c[1] << 8 | c[2]);
    }
    // Whether it shows the square at x on red, `scale` times the PSP's size.
    bool shows(int x, int scale) const {
        int w = 0;
        const std::uint32_t inside = at(x + 20, 120, &w), beside = at(x - 10, 120), corner = at(5, 5);
        const bool ok = inside == 0x00FF00u && beside == 0xFF0000u && corner == 0xFF0000u && w == 480 * scale;
        if (!ok) std::printf("  square %06x, beside %06x, corner %06x, %d wide, expected x%d\n", inside, beside, corner, w, scale);
        return ok;
    }
};

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    folder = argv[1];
    mhf::host::SdlHost host;
    mhf::host::HostOptions options;
    options.hidden = true;
    options.vulkan = true;
    mhf::host::VulkanWindow window;
    if (!host.open(options) || !host.vulkan_window(window)) return 77;
    vk::WindowHooks hooks;
    hooks.get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(window.get_instance_proc_addr);
    hooks.instance_extensions = window.instance_extensions;
    hooks.create_surface = [create = window.create_surface](VkInstance i, VkSurfaceKHR &s) { return create(i, &s); };
    auto context = vk::Context::create(hooks);
    if (!context) return 77;
    allocate_memory = std::exchange(context->api.vkAllocateMemory, &on_allocate);
    free_memory = std::exchange(context->api.vkFreeMemory, &on_free);
    image_requirements = std::exchange(context->api.vkGetImageMemoryRequirements, &on_image);
    buffer_requirements = std::exchange(context->api.vkGetBufferMemoryRequirements, &on_buffer);

    std::printf("a background drawn once stays when the resolution changes\n");
    {
        Rig r(*context, 1);
        r.flip(50);
        for (int i = 0; i < 4; ++i) r.flip(50, false);
        MHF_CHECK(r.shows(50, 1));
        for (const int scale : {2, 3, 1}) {
            r.live.scale = scale;
            for (int i = 0; i < 3; ++i) r.flip(50, false);
            MHF_CHECK(r.shows(50, scale));
        }
    }
    std::printf("no memory for a higher resolution: the one in use stays, and it can be chosen later\n");
    {
        Rig r(*context, 1);
        for (int i = 0; i < 4; ++i) r.flip(20 + i);
        largest = 4u << 20u; // a target at x4 takes more
        r.live.scale = 4;
        for (int i = 0; i < 6; ++i) r.flip(100 + 10 * i);
        MHF_CHECK(r.shows(150, 1));
        largest = kNoLimit;
        r.live.scale = 4;
        for (int i = 0; i < 6; ++i) r.flip(200 + 10 * i);
        MHF_CHECK(r.shows(250, 4));
    }
    std::printf("a lower resolution is taken with both framebuffers, also without room beside the old ones\n");
    {
        Rig r(*context, 6);
        for (int i = 0; i < 6; ++i) r.flip(50 + i, true, i % 2 != 0 ? kSecond : 0u);
        budget = used + (20u << 20u);
        r.live.scale = 5;
        for (int i = 0; i < 10; ++i) r.flip(100 + i, true, i % 2 != 0 ? kSecond : 0u);
        r.flip(300);
        MHF_CHECK(r.shows(300, 5));
        r.flip(320, true, kSecond);
        MHF_CHECK(r.shows(320, 5));
        budget = kNoLimit;
    }
    std::printf("started at a resolution without room for it: a lower one\n");
    {
        largest = 4u << 20u;
        Rig r(*context, 4);
        for (int i = 0; i < 10; ++i) r.flip(100 + i);
        MHF_CHECK(r.shows(109, 2) || r.shows(109, 1));
        largest = kNoLimit;
    }
    std::printf("a copy taller than its source is cut, not stretched\n");
    {
        constexpr std::uint32_t kCopy = 0x110000u;
        Rig r(*context, 2);
        r.flip(200);
        const auto cmd = [](std::uint32_t c, std::uint32_t value) { return c << 24u | value; };
        r.run({cmd(0xB2, 0), cmd(0xB3, 0x04u << 16u | 512u), cmd(0xB4, kCopy), cmd(0xB5, 0x04u << 16u | 512u), cmd(0xEB, 0), cmd(0xEC, 0),
               cmd(0xEE, 479u | 399u << 10u), cmd(0xEA, 1)});
        r.show(kCopy);
        MHF_CHECK(r.shows(200, 2));
        MHF_CHECK(r.at(220, 160) == 0xFF0000u); // stretched, the square would reach down here
    }
    return mhf::test::finish("test_vk_scale");
}
