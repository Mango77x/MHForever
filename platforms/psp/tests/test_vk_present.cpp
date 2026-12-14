// The Vulkan renderer's window (issue #216): instance, device and swapchain made through SDL (host::SdlHost), and a
// 480x272 picture shown through the swapchain, read back and compared pixel for pixel, also in a resized window. Runs
// on any Vulkan 1.1 driver; CI uses lavapipe with SDL's offscreen video driver. Exits with code 77 (CTest
// SKIP_RETURN_CODE) only when there is no Vulkan loader or no device that can show pictures in the window.

#include "vk_present.hpp"

#include "check.hpp"
#include "host/sdl_host.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

constexpr int kSkipCode = 77;

// A picture whose every pixel tells where it is: red and green from x and y, blue marks the quadrant.
std::uint32_t pattern(int x, int y) {
    const std::uint32_t r = static_cast<std::uint32_t>(x * 255 / 479), g = static_cast<std::uint32_t>(y * 255 / 271);
    const std::uint32_t b = (x < 240 ? 0u : 0x80u) | (y < 136 ? 0u : 0x40u);
    return r | (g << 8u) | (b << 16u) | 0x7F000000u; // the alpha is not shown: the picture is opaque
}

bool shows_picture(mhf::psp::vk::Presenter &presenter, int frames, const std::vector<std::uint32_t> &picture,
                   std::uint32_t expected_width, std::uint32_t expected_height) {
    for (int i = 0; i < frames; ++i) {
        if (i == frames - 1) presenter.request_capture();
        if (!presenter.show(picture.data(), 480, 272, 480)) return false;
    }
    std::vector<std::uint32_t> window;
    std::uint32_t w = 0, h = 0;
    if (!presenter.take_capture(window, w, h)) {
        std::printf("the swapchain cannot be read back here\n");
        return false;
    }
    MHF_CHECK(w == expected_width && h == expected_height);
    if (w != expected_width || h != expected_height) return false;
    // The window is exactly twice the picture: each picture pixel is a 2x2 block (nearest filtering, no letterbox).
    int wrong = 0;
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t want = (picture[(y / 2u) * 480u + x / 2u] & 0x00FFFFFFu) | 0xFF000000u;
            if (window[y * w + x] != want && ++wrong <= 5) {
                std::printf("window pixel %u,%u: %08x, expected %08x\n", x, y, window[y * w + x], want);
            }
        }
    }
    MHF_CHECK(wrong == 0);
    return wrong == 0;
}

} // namespace

int main() {
    mhf::host::SdlHost host;
    mhf::host::HostOptions options;
    options.title = "test_vk_present";
    options.hidden = true;
    options.scale = 2;
    options.vulkan = true;
    if (!host.open(options)) {
        std::printf("no window for Vulkan (no Vulkan loader?): skipped\n");
        return kSkipCode;
    }
    mhf::host::VulkanWindow window;
    if (!host.vulkan_window(window)) {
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
    MHF_CHECK(context->properties.apiVersion >= VK_API_VERSION_1_1);
    {
        auto presenter = mhf::psp::vk::Presenter::create(*context, [&host](int &w, int &h) { host.window_pixel_size(w, h); });
        MHF_CHECK(presenter != nullptr);
        if (presenter) {
            // The emulated vblank paces: the swapchain should not wait where the driver lets it.
            std::printf("present mode %d\n", static_cast<int>(presenter->present_mode()));
            std::vector<std::uint32_t> picture(480u * 272u);
            for (int y = 0; y < 272; ++y) {
                for (int x = 0; x < 480; ++x) picture[static_cast<std::size_t>(y) * 480u + static_cast<std::size_t>(x)] = pattern(x, y);
            }
            int w = 0, h = 0;
            host.window_pixel_size(w, h);
            // More pictures than frames in flight and swapchain images, so that every one is reused.
            MHF_CHECK(shows_picture(*presenter, 7, picture, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)));
            // A picture with a row stride wider than the picture.
            std::vector<std::uint32_t> wide(512u * 272u, 0xFF0000FFu);
            for (int y = 0; y < 272; ++y) {
                for (int x = 0; x < 480; ++x) wide[static_cast<std::size_t>(y) * 512u + static_cast<std::size_t>(x)] = pattern(x, y);
            }
            presenter->request_capture();
            MHF_CHECK(presenter->show(wide.data(), 480, 272, 512));
            std::vector<std::uint32_t> shown;
            std::uint32_t sw = 0, sh = 0;
            MHF_CHECK(presenter->take_capture(shown, sw, sh));
            MHF_CHECK(sw == 960u && sh == 544u && shown.size() == 960u * 544u);
            if (shown.size() == 960u * 544u) {
                MHF_CHECK(shown[0] == ((pattern(0, 0) & 0x00FFFFFFu) | 0xFF000000u));
                MHF_CHECK(shown[543u * 960u + 959u] == ((pattern(479, 271) & 0x00FFFFFFu) | 0xFF000000u));
            }
            // A resized window gets a swapchain of its new size, the picture letterboxed into it: 700x500 leaves
            // 700x397 for 480:272, black bars of 51 and 52 rows above and below.
            SDL_SetWindowSize(static_cast<SDL_Window *>(host.window_handle()), 700, 500);
            SDL_SyncWindow(static_cast<SDL_Window *>(host.window_handle()));
            host.window_pixel_size(w, h);
            if (w == 700 && h == 500) {
                for (int i = 0; i < 3; ++i) {
                    if (i == 2) presenter->request_capture();
                    MHF_CHECK(presenter->show(picture.data(), 480, 272, 480));
                }
                MHF_CHECK(presenter->take_capture(shown, sw, sh));
                MHF_CHECK(sw == 700u && sh == 500u && shown.size() == 700u * 500u);
                if (shown.size() == 700u * 500u) {
                    MHF_CHECK(shown[50u * 700u + 350u] == 0xFF000000u);
                    MHF_CHECK(shown[51u * 700u] == ((pattern(0, 0) & 0x00FFFFFFu) | 0xFF000000u));
                    MHF_CHECK(shown[447u * 700u + 699u] == ((pattern(479, 271) & 0x00FFFFFFu) | 0xFF000000u));
                    MHF_CHECK(shown[448u * 700u + 350u] == 0xFF000000u);
                }
            } else {
                std::printf("the window cannot be resized here (%dx%d): the resize is not checked\n", w, h);
            }
        }
    }
    return mhf::test::finish("test_vk_present");
}
