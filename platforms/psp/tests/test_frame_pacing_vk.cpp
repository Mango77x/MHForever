// The Vulkan renderer's flips (issue #216): a screen the CPU made in VRAM is shown in the window, and the frame pacing
// measurement of the Video tab counts what reached the window. Runs on any Vulkan 1.1 driver (lavapipe in CI) with SDL's
// offscreen video driver. Exits with code 77 (CTest SKIP_RETURN_CODE) only when there is no Vulkan.

#include "check.hpp"
#include "host/sdl_host.hpp"
#include "vk_backend.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr int kSkipCode = 77;

int exercise(mhf::psp::vk::Context &context, mhf::psp::vk::Presenter &presenter) {
    using namespace mhf::psp;
    psprecomp::GuestMemory memory(32u * 1024u * 1024u);
    // A screen made by the CPU: 480x272 in 8888 with a row of 512, left half red, right half blue.
    for (std::uint32_t y = 0; y < 272; ++y) {
        auto *row = memory.raw_pointer(psprecomp::GuestMemory::kVramPhysicalBase + y * 512u * 4u, 480u * 4u);
        for (std::uint32_t x = 0; x < 480; ++x) {
            const std::uint32_t c = x < 240 ? 0xFF0000FFu : 0xFFFF0000u;
            std::memcpy(row + x * 4u, &c, 4);
        }
    }
    OverlayImage overlay;
    LiveSettings live;
    auto backend = make_vulkan_backend(context, &presenter, 2, memory, TextureFilter::Auto, &overlay, &live);
    MHF_CHECK(backend != nullptr);
    if (!backend) return mhf::test::finish("frame pacing Vulkan");
    const auto present = [&] { backend->present(psprecomp::GuestMemory::kVramPhysicalBase, 512, 3); };

    live.frame_pacing.start(FramePacingCapture::Clock::now());
    present();
    present();
    presenter.request_capture();
    present();
    auto result = live.frame_pacing.finish();
    MHF_CHECK(result.has_value());
    if (result) {
        MHF_CHECK(result->intervals == 2 && result->interpolated == 0);
        MHF_CHECK(result->diagnostics[PacingEvent::NonInterpolatedSwapFailed] == 0);
        const FramePacingTotals &d = result->diagnostics;
        MHF_CHECK(d[PacingEvent::Disabled] == 2);
        // The swap is made of its four parts, each its own time inside show().
        MHF_CHECK(d.submit_us > 0.0 && d.present_us > 0.0 && d.image_wait_us > 0.0);
        MHF_CHECK(std::abs(d.swap_us - (d.image_wait_us + d.submit_us + d.present_us + d.gpu_wait_us)) < 0.01);
        MHF_CHECK(d.swap_us <= d.show_us);
        MHF_CHECK(d.before_swap_us == 0.0); // no display list, nothing read back
#if defined(_WIN32)
        MHF_CHECK(result->drawing_cpu_pct() >= 0.0); // counted in steps of about 15 ms: these pictures may be done before the first
#else
        MHF_CHECK(result->drawing_cpu_pct() > 0.0);
#endif
    }
    std::vector<std::uint32_t> window;
    std::uint32_t w = 0, h = 0;
    if (presenter.take_capture(window, w, h)) {
        MHF_CHECK(w == 960u && h == 544u);
        if (w == 960u && h == 544u) {
            MHF_CHECK(window[272u * 960u + 100u] == 0xFF0000FFu); // the left half, linear filtering inside it
            MHF_CHECK(window[272u * 960u + 860u] == 0xFFFF0000u);
        }
    } else {
        std::printf("the swapchain cannot be read back here: the picture was not checked\n");
    }

    // Nothing is counted while no measurement runs.
    present();
    result = live.frame_pacing.finish();
    MHF_CHECK(result.has_value() && result->intervals == 2);

    // Nor what is shown while the menu is up, nor the last picture drawn again.
    overlay.continuous = true;
    live.frame_pacing.start(FramePacingCapture::Clock::now());
    present();
    present();
    overlay.continuous = false;
    backend->tick();
    backend->tick();
    MHF_CHECK(!live.frame_pacing.finish());
    return mhf::test::finish("frame pacing Vulkan");
}

} // namespace

int main() {
    mhf::host::SdlHost host;
    mhf::host::HostOptions options;
    options.title = "test_frame_pacing_vk";
    options.hidden = true;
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
