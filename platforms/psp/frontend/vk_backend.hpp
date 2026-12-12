#pragma once

// Vulkan drawing for the GE (docs/05-runtime-hle.md §6, issue #216), next to the OpenGL renderer (gl_backend.hpp), which
// stays the default. Same model: every framebuffer the game renders into is a render target at the internal resolution,
// and the displayed one is shown in the window.
//
// The core of the GE's drawing, built in steps (what it draws so far: docs/05-runtime-hle.md §6); until it is complete
// the frontend uses this renderer only with MHF_VK_DRAW=1. Runs on the GE thread, like the OpenGL renderer.

#include "backend.hpp"
#include "gl_backend.hpp" // LiveSettings
#include "texture_filter.hpp"
#include "vk_present.hpp"

#include "psprecomp/guest_memory.hpp"

#include <memory>

namespace mhf::psp {

// Returns nullptr (after logging why) when the renderer cannot start. `context` and `presenter` (the window's swapchain;
// nullptr draws off screen) belong to the caller and must outlive the renderer. `scale` is the internal resolution
// multiplier (1 = the original 480x272). `live` (optional) is read every draw, as by the OpenGL renderer.
std::unique_ptr<gpu::Backend> make_vulkan_backend(vk::Context &context, vk::Presenter *presenter, int scale,
                                                  psprecomp::GuestMemory &memory,
                                                  TextureFilter texture_filter = TextureFilter::Auto,
                                                  LiveSettings *live = nullptr);

} // namespace mhf::psp
