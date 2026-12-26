// SMAA and the in-game menu's blurred background with the Vulkan renderer (issue #216), as the OpenGL renderer does
// them. SMAA: a 3D triangle with slanted edges over a 3D background, then 2D over it. Without SMAA every pixel is the
// triangle's color or the background's; with it, pixels along the slanted edges take some of both, and the 2D drawn
// after the 3D keeps its hard edges. The blur: with the menu open, the picture fills the whole window (cropped to its
// shape, not stretched), blurred and darkened. Made-up draws; the targets are read back into VRAM (MHF_VK_READBACK), the
// window from the swapchain where the driver allows it (lavapipe in CI, SDL's offscreen video driver). Without memory for
// their images both are left out and the picture stays. Exits with code 77 (CTest SKIP_RETURN_CODE) only when there is no
// Vulkan.

#include "check.hpp"
#include "ge.hpp"
#include "host/sdl_host.hpp"
#include "vk_backend.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

namespace {

constexpr int kSkipCode = 77;
constexpr std::uint32_t kList = 0x08100000u; // a display list that only sets the state, in user memory
constexpr std::uint32_t kGreen = 0xFF00FF00u, kRed = 0xFF0000FFu, kBlue = 0xFFFF0000u, kBlack = 0xFF000000u;

using mhf::psp::gpu::DrawInfo;
using mhf::psp::gpu::Vertex;

Vertex vertex(float x, float y, std::uint32_t abgr) {
    Vertex v;
    v.x = x;
    v.y = y;
    v.z = 0.0f;
    v.w = 1.0f;
    v.has_world = false;
    v.r = static_cast<float>(abgr & 0xFFu);
    v.g = static_cast<float>((abgr >> 8u) & 0xFFu);
    v.b = static_cast<float>((abgr >> 16u) & 0xFFu);
    v.a = 255.0f;
    return v;
}

int channel(std::uint32_t c, int i) { return static_cast<int>((c >> (8 * i)) & 0xFFu); }

// Stands in for the driver's vkAllocateMemory: after `allocations_left` more, there is none left (-1: no limit).
PFN_vkAllocateMemory real_allocate = nullptr;
int allocations_left = -1;
VKAPI_ATTR VkResult VKAPI_CALL limited_allocate(VkDevice device, const VkMemoryAllocateInfo *info,
                                                const VkAllocationCallbacks *callbacks, VkDeviceMemory *memory) {
    if (allocations_left == 0) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (allocations_left > 0) --allocations_left;
    return real_allocate(device, info, callbacks, memory);
}

class Scene {
public:
    Scene(psprecomp::GuestMemory &memory, mhf::psp::gpu::Backend &backend) : memory_(memory), ge_(memory), backend_(backend) {}

    // The framebuffer at the start of VRAM (8888, rows of 512), the whole screen in the scissor, untextured, nothing
    // tested or blended; `through`: 2D (screen coordinates) or 3D.
    void state(bool through) {
        const std::uint32_t words[] = {
            0x9Cu << 24u,                                 // framebuffer at VRAM 0
            (0x9Du << 24u) | 512u,                        // a row of 512
            (0xD2u << 24u) | 3u,                          // 8888
            (0xD4u << 24u),                               // scissor from 0,0
            (0xD5u << 24u) | 479u | (271u << 10u),        // to 479,271
            (0x12u << 24u) | (through ? 1u << 23u : 0u),  // vertex type
            0x0Cu << 24u,                                 // END
        };
        std::memcpy(memory_.raw_pointer(kList, sizeof words), words, sizeof words);
        ge_.run(kList, 0, {});
    }
    void triangle(const Vertex &a, const Vertex &b, const Vertex &c) {
        backend_.draw_started(DrawInfo{});
        backend_.triangle(ge_, a, b, c);
    }
    void quad(float x1, float y1, float x2, float y2, std::uint32_t color) {
        backend_.draw_started(DrawInfo{});
        backend_.triangle(ge_, vertex(x1, y1, color), vertex(x2, y1, color), vertex(x1, y2, color));
        backend_.triangle(ge_, vertex(x2, y1, color), vertex(x2, y2, color), vertex(x1, y2, color));
    }
    void sprite(float x1, float y1, float x2, float y2, std::uint32_t color) {
        DrawInfo info;
        info.through = true;
        backend_.draw_started(info);
        backend_.sprite(ge_, vertex(x1, y1, color), vertex(x2, y2, color));
    }
    // A 3D picture: a black background and a green triangle with two slanted edges; then a red 2D square at `x`. All draws
    // have the same pipeline, texture, scissor and constants, so the square after SMAA also checks that the renderer binds
    // them again (it records only what changed, and SMAA's passes bind their own).
    void picture(float x) {
        state(false);
        quad(0, 0, 480, 272, kBlack);
        triangle(vertex(40, 20, kGreen), vertex(440, 60, kGreen), vertex(40, 250, kGreen));
        state(true);
        sprite(x, 180, x + 40, 220, kRed);
    }
    [[nodiscard]] std::uint32_t vram(std::uint32_t x, std::uint32_t y) const {
        std::uint32_t c = 0;
        std::memcpy(&c, memory_.raw_pointer(psprecomp::GuestMemory::kVramPhysicalBase + (y * 512u + x) * 4u, 4), 4);
        return c | 0xFF000000u;
    }

private:
    psprecomp::GuestMemory &memory_;
    mhf::psp::gpu::Ge ge_;
    mhf::psp::gpu::Backend &backend_;
};

// Pixels in the 3D part of a picture (left of the 2D square) that are neither the triangle's green nor the background's
// black: those SMAA blended.
template <typename Pixel> int blended(Pixel pixel) {
    int count = 0;
    for (std::uint32_t y = 0; y < 272; ++y) {
        for (std::uint32_t x = 0; x < 360; ++x) {
            const std::uint32_t c = pixel(x, y) | 0xFF000000u;
            if (c != kGreen && c != kBlack) ++count;
        }
    }
    return count;
}

void check_smaa(mhf::psp::vk::Context &context, psprecomp::GuestMemory &memory) {
    using namespace mhf::psp;
    LiveSettings live;
    auto backend = make_vulkan_backend(context, nullptr, 1, memory, TextureFilter::Auto, nullptr, &live);
    MHF_CHECK(backend != nullptr);
    if (!backend) return;
    Scene scene(memory, *backend);
    const auto in_vram = [&](std::uint32_t x, std::uint32_t y) { return scene.vram(x, y); };
    const auto flip = [&] { backend->present(psprecomp::GuestMemory::kVramPhysicalBase, 512, 3); };

    // Off: hard edges.
    scene.picture(380);
    backend->flush();
    const int off = blended(in_vram);
    std::printf("SMAA off: %d blended pixels\n", off);
    MHF_CHECK(off == 0);
    flip();

    // On: the slanted edges are smoothed, the rest is left as it was, and the 2D after the 3D keeps its hard edges.
    live.smaa = true;
    scene.picture(380);
    backend->flush();
    const int on = blended(in_vram);
    std::printf("SMAA on: %d blended pixels\n", on);
    MHF_CHECK(on > 200);
    MHF_CHECK(scene.vram(60, 120) == kGreen && scene.vram(470, 20) == kBlack && scene.vram(300, 250) == kBlack);
    // On the triangle's long edge (from 440,60 to 40,250): a pixel crossed by it is part green, part black.
    bool mixed = false;
    for (std::uint32_t y = 100; y < 110; ++y) {
        for (std::uint32_t x = 330; x < 360; ++x) {
            const std::uint32_t c = scene.vram(x, y);
            if (channel(c, 1) > 20 && channel(c, 1) < 235 && channel(c, 0) == 0 && channel(c, 2) == 0) mixed = true;
        }
    }
    MHF_CHECK(mixed);
    MHF_CHECK(scene.vram(380, 200) == kRed && scene.vram(379, 200) == kBlack && scene.vram(419, 200) == kRed &&
              scene.vram(420, 200) == kBlack && scene.vram(400, 180) == kRed && scene.vram(400, 179) == kBlack);
    flip();

    // A picture whose 3D no 2D follows gets its SMAA when it is shown (read back with the next flip's first draw, a
    // small square in a corner).
    scene.state(false);
    scene.quad(0, 0, 480, 272, kBlack);
    scene.triangle(vertex(40, 20, kGreen), vertex(440, 60, kGreen), vertex(40, 250, kGreen));
    backend->flush();
    MHF_CHECK(blended(in_vram) == 0);
    flip();
    scene.state(true);
    scene.sprite(470, 2, 474, 6, kRed);
    backend->flush();
    MHF_CHECK(blended(in_vram) > 200);
    flip();

    // Off again: hard edges again.
    live.smaa = false;
    scene.picture(380);
    backend->flush();
    MHF_CHECK(blended(in_vram) == 0);
    flip();

    // Another internal resolution, without memory for SMAA's images at it (the target's own two are had): hard edges, and
    // everything else is drawn. At the next one there is memory again: smooth.
    live.smaa = true;
    live.scale = 2;
    flip();
    allocations_left = 2;
    scene.picture(380);
    backend->flush();
    MHF_CHECK(allocations_left == 0);
    allocations_left = -1;
    MHF_CHECK(blended(in_vram) == 0 && scene.vram(60, 120) == kGreen && scene.vram(400, 200) == kRed);
    live.scale = 3;
    flip();
    scene.picture(380);
    backend->flush();
    MHF_CHECK(blended(in_vram) > 100);
    MHF_CHECK(scene.vram(380, 200) == kRed && scene.vram(379, 200) == kBlack);
    flip();
}

// The menu's background in a window of 2:1, wider than the picture: left half green, right half red, a blue band over the
// top 10 rows (cropped away with the picture's top and bottom).
void check_blur(mhf::psp::vk::Context &context, mhf::psp::vk::Presenter &presenter, psprecomp::GuestMemory &memory) {
    using namespace mhf::psp;
    OverlayImage overlay;
    LiveSettings live;
    auto backend = make_vulkan_backend(context, &presenter, 1, memory, TextureFilter::Auto, &overlay, &live);
    MHF_CHECK(backend != nullptr);
    if (!backend) return;
    Scene scene(memory, *backend);
    std::vector<std::uint32_t> picture;
    std::uint32_t w = 0, h = 0;
    const auto show = [&](bool menu) {
        {
            std::lock_guard lock(overlay.mutex);
            overlay.continuous = menu;
            ++overlay.generation;
        }
        scene.state(false);
        scene.quad(0, 0, 240, 272, kGreen);
        scene.quad(240, 0, 480, 272, kRed);
        scene.quad(0, 0, 480, 10, kBlue);
        backend->flush();
        presenter.request_capture();
        backend->present(psprecomp::GuestMemory::kVramPhysicalBase, 512, 3);
        return presenter.take_capture(picture, w, h) && w == 544u && h == 272u;
    };
    const auto at = [&](std::uint32_t x, std::uint32_t y) { return picture[y * w + x]; };

    // Closed: the picture as it is, letterboxed (black bars at its sides), its halves meeting sharply.
    if (!show(false)) {
        std::printf("the swapchain cannot be read back here (%ux%u): the blur was not checked\n", w, h);
        return;
    }
    if (w == 544u && h == 272u) {
        MHF_CHECK((at(2, 136) | 0xFF000000u) == kBlack && (at(541, 136) | 0xFF000000u) == kBlack);
        MHF_CHECK((at(40, 136) | 0xFF000000u) == kGreen && (at(500, 136) | 0xFF000000u) == kRed);
        MHF_CHECK((at(270, 136) | 0xFF000000u) == kGreen && (at(274, 136) | 0xFF000000u) == kRed);
        MHF_CHECK(channel(at(272, 4), 2) > 200); // the blue band
    }

    // Open: the whole window, darkened (green at 55%), the halves blurred into each other, the band cropped away.
    MHF_CHECK(show(true));
    if (w == 544u && h == 272u) {
        const std::uint32_t left = at(2, 136), right = at(541, 136), middle = at(272, 136), top = at(100, 1);
        std::printf("blurred: left %08x, right %08x, middle %08x, top %08x\n", left, right, middle, top);
        MHF_CHECK(channel(left, 1) > 120 && channel(left, 1) < 160 && channel(left, 0) < 10);
        MHF_CHECK(channel(right, 0) > 120 && channel(right, 0) < 160 && channel(right, 1) < 10);
        MHF_CHECK(channel(middle, 0) > 30 && channel(middle, 1) > 30);
        MHF_CHECK(channel(top, 2) < 40 && channel(top, 1) > 100);
    }

    // The game shows nothing new: the same background again (tick), not the picture itself.
    const std::vector<std::uint32_t> before = picture;
    presenter.request_capture();
    backend->tick();
    MHF_CHECK(presenter.take_capture(picture, w, h) && picture == before);

    // Closed again: sharp.
    MHF_CHECK(show(false));
    if (w == 544u && h == 272u) MHF_CHECK((at(2, 136) | 0xFF000000u) == kBlack && (at(270, 136) | 0xFF000000u) == kGreen);
}

// Without memory for the background's images the menu is over the picture as it is, and the renderer goes on.
void check_no_blur(mhf::psp::vk::Context &context, mhf::psp::vk::Presenter &presenter, psprecomp::GuestMemory &memory) {
    using namespace mhf::psp;
    OverlayImage overlay;
    auto backend = make_vulkan_backend(context, &presenter, 1, memory, TextureFilter::Auto, &overlay, nullptr);
    MHF_CHECK(backend != nullptr);
    if (!backend) return;
    Scene scene(memory, *backend);
    std::vector<std::uint32_t> picture;
    std::uint32_t w = 0, h = 0;
    for (const bool menu : {false, false, false, true, true}) {
        overlay.continuous = menu;
        scene.state(false);
        scene.quad(0, 0, 480, 272, kGreen);
        backend->flush();
        presenter.request_capture();
        allocations_left = menu ? 0 : -1;
        backend->present(psprecomp::GuestMemory::kVramPhysicalBase, 512, 3);
        allocations_left = -1;
    }
    if (!presenter.take_capture(picture, w, h)) return; // said by check_blur
    MHF_CHECK(w == 544u && h == 272u);
    if (w == 544u && h == 272u) {
        MHF_CHECK((picture[136 * w + 272] | 0xFF000000u) == kGreen && (picture[136 * w + 2] | 0xFF000000u) == kBlack);
    }
}

} // namespace

int main() {
    // The targets go back into VRAM after every list (read once, when the renderer first needs it).
#if defined(_WIN32)
    _putenv_s("MHF_VK_READBACK", "1");
#else
    setenv("MHF_VK_READBACK", "1", 1);
#endif
    mhf::host::SdlHost host;
    mhf::host::HostOptions options;
    options.title = "test_post_vk";
    options.hidden = true;
    options.width = 544; // a window of 2:1
    options.height = 272;
    options.scale = 1;
    options.vulkan = true;
    mhf::host::VulkanWindow window;
    if (!host.open(options) || !host.vulkan_window(window)) {
        std::printf("no Vulkan loader: skipped\n");
        return kSkipCode;
    }
    mhf::psp::vk::WindowHooks hooks;
    hooks.get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(window.get_instance_proc_addr);
    hooks.instance_extensions = window.instance_extensions;
    hooks.create_surface = [create = window.create_surface](VkInstance instance, VkSurfaceKHR &surface) {
        return create(instance, &surface);
    };
    auto context = mhf::psp::vk::Context::create(hooks);
    if (!context) {
        std::printf("no Vulkan 1.1 device that can show pictures in the window: skipped\n");
        return kSkipCode;
    }
    auto presenter = mhf::psp::vk::Presenter::create(*context, [&host](int &w, int &h) { host.window_pixel_size(w, h); });
    if (!presenter) {
        std::printf("no swapchain: skipped\n");
        return kSkipCode;
    }
    psprecomp::GuestMemory memory(32u * 1024u * 1024u);
    real_allocate = std::exchange(context->api.vkAllocateMemory, limited_allocate);
    check_smaa(*context, memory);
    check_blur(*context, *presenter, memory);
    check_no_blur(*context, *presenter, memory);
    context->api.vkAllocateMemory = real_allocate;
    return mhf::test::finish("SMAA and the menu's blur, Vulkan");
}
