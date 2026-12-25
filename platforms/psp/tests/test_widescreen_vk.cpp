// Widescreen and the HUD size with the Vulkan renderer (issue #216), as the OpenGL renderer does them
// (frontend/hud_layout.hpp): in a window wider than the PSP's screen, a picture with 3D in it is stretched to the window
// and the 2D drawn over it is narrowed so it keeps its shape, the clock's corner toward the left edge, its scissor with
// it; a picture without 3D keeps the PSP's shape; at a smaller HUD size the quest HUD shrinks into its corner; and the
// renderer reports a flip that drew the quest HUD, for what the frontend shows over it (the horn's songs). The targets
// are read back into VRAM (MHF_VK_READBACK) and the window from the swapchain, where the driver allows it. Made-up draws
// in a window of 2:1 (lavapipe in CI, SDL's offscreen video driver); exits with code 77 (CTest SKIP_RETURN_CODE) only
// when there is no Vulkan.

#include "check.hpp"
#include "ge.hpp"
#include "host/sdl_host.hpp"
#include "vk_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr int kSkipCode = 77;
constexpr std::uint32_t kList = 0x08100000u; // a display list that only sets the state, in user memory
constexpr std::uint32_t kTexels = 0x08200000u; // a texture
constexpr std::uint32_t kGreen = 0xFF00FF00u, kRed = 0xFF0000FFu, kBlue = 0xFFFF0000u, kBlack = 0xFF000000u, kYellow = 0xFF00FFFFu;

using mhf::psp::gpu::DrawInfo;
using mhf::psp::gpu::Vertex;

Vertex vertex(float x, float y, std::uint32_t abgr) {
    Vertex v;
    v.x = x;
    v.y = y;
    v.z = 0.0f;
    v.w = 1.0f;
    v.r = static_cast<float>(abgr & 0xFFu);
    v.g = static_cast<float>((abgr >> 8u) & 0xFFu);
    v.b = static_cast<float>((abgr >> 16u) & 0xFFu);
    v.a = 255.0f;
    return v;
}

class Scene {
public:
    Scene(psprecomp::GuestMemory &memory, mhf::psp::gpu::Backend &backend) : memory_(memory), ge_(memory), backend_(backend) {}

    // The framebuffer at the start of VRAM (8888, rows of 512), nothing tested or blended; `through`: 2D (screen
    // coordinates) or 3D; the scissor from x1,y1 to x2,y2 (inclusive), the whole screen by default; `textured`: an 8x8
    // texture at kTexels, not filtered by the game.
    void state(bool through, std::uint32_t x1 = 0, std::uint32_t y1 = 0, std::uint32_t x2 = 479, std::uint32_t y2 = 271,
               bool textured = false) {
        const std::uint32_t words[] = {
            0x9Cu << 24u,                                 // framebuffer at VRAM 0
            (0x9Du << 24u) | 512u,                        // a row of 512
            (0xD2u << 24u) | 3u,                          // 8888
            (0xD4u << 24u) | x1 | (y1 << 10u),            // scissor from
            (0xD5u << 24u) | x2 | (y2 << 10u),            // to
            (0x1Eu << 24u) | (textured ? 1u : 0u),
            (0xA0u << 24u) | (kTexels & 0xFFFFFFu),       // the texture: its address,
            (0xA8u << 24u) | ((kTexels >> 24u) << 16u) | 8u, // its row,
            (0xB8u << 24u) | 3u | (3u << 8u),             // 8x8,
            0xC2u << 24u,                                 // not swizzled,
            (0xC3u << 24u) | 3u,                          // 8888,
            0xC6u << 24u,                                 // nearest,
            0xC7u << 24u,                                 // repeating
            (0xC9u << 24u) | 3u,                          // and in place of the color
            (0x12u << 24u) | (through ? 1u << 23u : 0u),  // vertex type
            0x0Cu << 24u,                                 // END
        };
        std::memcpy(memory_.raw_pointer(kList, sizeof words), words, sizeof words);
        ge_.run(kList, 0, {});
    }
    void quad(float x1, float y1, float x2, float y2, std::uint32_t color, std::uint32_t layer = DrawInfo::kNoLayer) {
        DrawInfo info;
        info.layer = layer;
        backend_.draw_started(info);
        backend_.triangle(ge_, vertex(x1, y1, color), vertex(x2, y1, color), vertex(x1, y2, color));
        backend_.triangle(ge_, vertex(x2, y1, color), vertex(x2, y2, color), vertex(x1, y2, color));
    }
    void sprite(float x1, float y1, float x2, float y2, std::uint32_t color, std::uint32_t layer) {
        DrawInfo info;
        info.layer = layer;
        info.through = true;
        backend_.draw_started(info);
        Vertex a = vertex(x1, y1, color), b = vertex(x2, y2, color);
        b.u = b.v = 8.0f; // the whole texture, if there is one
        backend_.sprite(ge_, a, b);
    }
    // The texture: its left half red, its right half blue.
    void texture() {
        for (std::uint32_t i = 0; i < 64; ++i) {
            const std::uint32_t c = i % 8 < 4 ? kRed : kBlue;
            std::memcpy(memory_.raw_pointer(kTexels + i * 4u, 4), &c, 4);
        }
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

int exercise(mhf::psp::vk::Context &context, mhf::psp::vk::Presenter &presenter) {
    using namespace mhf::psp;
    psprecomp::GuestMemory memory(32u * 1024u * 1024u);
    OverlayImage overlay;
    LiveSettings live;
    live.wide_aspect = 2.0f; // the window's shape, as the frontend works it out with widescreen on
    auto backend = make_vulkan_backend(context, &presenter, 1, memory, TextureFilter::Auto, &overlay, &live);
    MHF_CHECK(backend != nullptr);
    if (!backend) return mhf::test::finish("widescreen Vulkan");
    Scene scene(memory, *backend);
    const float stretch = 2.0f / (480.0f / 272.0f);
    std::vector<std::uint32_t> window;
    std::uint32_t w = 0, h = 0;
    bool captured = true;
    // The list ends: the targets are read back into VRAM, to be checked before the flip (which later copies the picture
    // shown into VRAM too, at 480x272, for games that read it).
    const auto end_list = [&] { backend->flush(); };
    const auto flip = [&](bool capture) {
        if (capture) presenter.request_capture();
        backend->present(psprecomp::GuestMemory::kVramPhysicalBase, 512, 3);
        if (capture && !presenter.take_capture(window, w, h)) captured = false;
    };
    const auto draw = [&] {
        scene.state(false);
        scene.quad(0, 0, 480, 272, kGreen); // 3D over the whole screen
        scene.state(true);
        scene.sprite(8, 8, 60, 56, kBlue, 3);       // the clock's corner, in a layer of its own
        scene.sprite(200, 100, 280, 140, kRed, 9);  // something in the middle
    };

    // The first flip makes the framebuffer a shown screen; the setting is taken at a flip.
    draw();
    end_list();
    flip(false);

    // Widescreen: the 2D over the 3D is narrowed by as much as the picture is stretched, toward the middle or, the
    // clock's corner, toward the left edge.
    draw();
    end_list();
    const float left = 240.0f - 40.0f / stretch, right = 240.0f + 40.0f / stretch, clock = 60.0f / stretch;
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(left) - 2u, 120) == kGreen);
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(left) + 2u, 120) == kRed);
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(right) - 2u, 120) == kRed);
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(right) + 2u, 120) == kGreen);
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(clock) - 2u, 30) == kBlue);
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(clock) + 2u, 30) == kGreen);
    MHF_CHECK(scene.vram(10, 30) == kBlue && scene.vram(30, 52) == kBlue && scene.vram(30, 58) == kGreen);
    flip(true);
    // ... and the picture fills the 2:1 window, no bars at its sides.
    if (captured && w == 1088u && h == 544u) {
        MHF_CHECK(window[272u * w + 2u] == kGreen && window[272u * w + w - 3u] == kGreen);
        MHF_CHECK(window[240u * w + 544u] == kRed); // the middle
    } else {
        std::printf("the swapchain cannot be read back here (%ux%u): the window was not checked\n", w, h);
    }
    // The quest HUD (the clock) was found: the frontend shows the horn's songs over it, a card in the overlay at the shape
    // of the stretched picture, here at the window's left edge.
    MHF_CHECK(live.quest_hud.load());
    const auto card = [&](bool visible) {
        std::lock_guard lock(overlay.mutex);
        overlay.visible = visible;
        overlay.width = 544;
        overlay.height = 272;
        overlay.aspect = 2.0f;
        overlay.pixels.assign(544u * 272u, 0u); // see-through
        for (std::size_t y = 100; y < 140; ++y) std::fill_n(overlay.pixels.begin() + static_cast<std::ptrdiff_t>(y * 544u + 2u), 80, kYellow);
        ++overlay.generation;
    };
    card(true);
    draw();
    end_list();
    flip(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(200)); // it fades in for 150 ms
    draw();
    end_list();
    flip(true);
    if (captured && w == 1088u && h == 544u) {
        MHF_CHECK(window[240u * w + 8u] == kYellow && window[240u * w + 160u] == kYellow && window[240u * w + 170u] == kGreen);
    }
    card(false);

    // The scissor goes with a narrowed draw and comes back for the next one: three draws with the same state of the GE, only
    // their layers differ (the renderer records only what changed).
    const auto at = [&](float x) { return static_cast<std::uint32_t>(240.0f + (x - 240.0f) / stretch); };
    scene.state(false);
    scene.quad(0, 0, 480, 272, kGreen);
    scene.state(true, 100, 100, 199, 139);
    scene.sprite(50, 90, 300, 150, kRed, 9);                 // narrowed toward the middle: red from 100 to 200, narrowed
    scene.sprite(0, 0, 480, 272, kBlue, 10);                 // over the whole screen: blue in the game's scissor
    scene.sprite(50, 90, 300, 120, kRed, 11);                // narrowed again
    end_list();
    MHF_CHECK(scene.vram(101, 130) == kBlue && scene.vram(198, 130) == kBlue && scene.vram(98, 130) == kGreen);
    MHF_CHECK(scene.vram(201, 130) == kRed && scene.vram(at(200) + 2u, 130) == kGreen);
    MHF_CHECK(scene.vram(101, 110) == kBlue && scene.vram(at(100) - 2u, 110) == kBlue && scene.vram(at(100) + 2u, 110) == kRed);
    MHF_CHECK(scene.vram(at(200) - 2u, 110) == kRed && scene.vram(at(200) + 2u, 110) == kGreen);
    MHF_CHECK(scene.vram(150, 98) == kGreen && scene.vram(150, 141) == kGreen);
    flip(false);

    // The names over hunters in the clock's layer (each letter 8x14) are narrowed toward their own middle, a new name's four
    // letters from its start, and the scissor stays as the game set it.
    scene.state(false);
    scene.quad(0, 0, 480, 272, kGreen);
    scene.state(true);
    scene.sprite(8, 8, 60, 56, kBlue, 3);
    scene.state(true, 305, 0, 479, 271);
    scene.sprite(300, 60, 308, 74, kRed, 3);
    end_list();
    MHF_CHECK(scene.vram(305, 66) == kRed && scene.vram(307, 66) == kRed && scene.vram(303, 66) == kGreen);
    flip(false);

    // A narrowed draw's texture is filtered, where the game's is not: between its red and blue half the two mix. One left
    // alone (over the whole screen) is drawn as the game says.
    scene.texture();
    const auto mixed = [&](std::uint32_t from, std::uint32_t to, std::uint32_t y) {
        int n = 0;
        for (std::uint32_t x = from; x < to; ++x) n += scene.vram(x, y) != kRed && scene.vram(x, y) != kBlue && scene.vram(x, y) != kGreen;
        return n;
    };
    scene.state(false);
    scene.quad(0, 0, 480, 272, kGreen);
    scene.state(true, 0, 0, 479, 271, true);
    scene.sprite(0, 0, 480, 272, kGreen, 2);
    end_list();
    MHF_CHECK(mixed(0, 480, 120) == 0 && scene.vram(200, 120) == kRed && scene.vram(280, 120) == kBlue);
    scene.state(true, 0, 0, 479, 271, true);
    scene.sprite(200, 100, 280, 140, kGreen, 9);
    end_list();
    MHF_CHECK(mixed(210, 270, 120) > 4 && scene.vram(static_cast<std::uint32_t>(left) + 2u, 120) == kRed &&
              scene.vram(static_cast<std::uint32_t>(right) - 2u, 120) == kBlue);
    flip(false);

    // A screen without 3D (a menu): the picture keeps the PSP's shape, with bars at its sides, and from the second
    // flip without 3D (2D drawn before a flip's 3D follows the flip before) its 2D is left alone.
    const auto menu = [&] {
        scene.state(true);
        scene.sprite(0, 0, 480, 272, kGreen, 2); // its background, over the whole screen
        scene.sprite(200, 100, 280, 140, kRed, 9);
    };
    menu();
    end_list();
    flip(true);
    MHF_CHECK(!live.quest_hud.load());
    if (captured && w == 1088u && h == 544u) {
        MHF_CHECK(window[272u * w + 2u] == kBlack && window[272u * w + 70u] == kGreen);
    }
    menu();
    end_list();
    MHF_CHECK(scene.vram(202, 120) == kRed && scene.vram(278, 120) == kRed && scene.vram(198, 120) == kGreen);
    flip(true);
    if (captured && w == 1088u && h == 544u) {
        MHF_CHECK(window[272u * w + 2u] == kBlack && window[272u * w + 70u] == kGreen);
    }

    // Off: nothing is narrowed and the picture keeps the PSP's shape (from the flip after the setting changed).
    live.wide_aspect = 0.0f;
    draw();
    end_list();
    flip(false);
    draw();
    end_list();
    MHF_CHECK(scene.vram(202, 120) == kRed && scene.vram(198, 120) == kGreen && scene.vram(58, 30) == kBlue);
    flip(true);
    if (captured && w == 1088u && h == 544u) {
        MHF_CHECK(window[272u * w + 2u] == kBlack && window[272u * w + 70u] == kGreen);
    }

    // HUD size: the clock's layer shrinks into the top left corner (half its size, 8,8-60,56 to 4,4-30,28), what else
    // is drawn keeps its size; with widescreen on it is narrowed after that.
    live.hud_size = 50;
    draw();
    end_list();
    MHF_CHECK(scene.vram(5, 5) == kBlue && scene.vram(28, 26) == kBlue && scene.vram(32, 20) == kGreen);
    MHF_CHECK(scene.vram(20, 30) == kGreen && scene.vram(202, 120) == kRed);
    flip(false);
    live.wide_aspect = 2.0f;
    draw();
    end_list();
    flip(false);
    draw();
    end_list();
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(30.0f / stretch) - 2u, 20) == kBlue);
    MHF_CHECK(scene.vram(static_cast<std::uint32_t>(30.0f / stretch) + 2u, 20) == kGreen && scene.vram(20, 30) == kGreen);
    flip(false);
    return mhf::test::finish("widescreen Vulkan");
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
    options.title = "test_widescreen_vk";
    options.hidden = true;
    options.width = 544; // a window of 2:1
    options.height = 272;
    options.scale = 2;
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
    return exercise(*context, *presenter);
}
