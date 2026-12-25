#pragma once

// Vulkan drawing for the GE (docs/05-runtime-hle.md §6, issue #216), next to the OpenGL renderer (gl_backend.hpp), which
// stays the default. Same model: every framebuffer the game renders into is a render target at the internal resolution,
// and the displayed one is shown in the window.
//
// The core of the GE's drawing: render targets, textures and palettes, blending, depth, alpha test, fog, scissor, block
// transfers, render to texture and the screen copy games read back, with the system dialogs and the in-game menu drawn
// over the picture, SMAA, the in-game menu's blurred background, and widescreen and the HUD size, the 2D placed as the
// OpenGL renderer places it (hud_layout.hpp). Frame interpolation, texture packs, HD text, projected shadows, the sharpness
// gauge and what is shown over the quest HUD are the OpenGL renderer's for now. Runs on the GE thread, like the OpenGL
// renderer.

#include "backend.hpp"
#include "gl_backend.hpp" // OverlayImage, LiveSettings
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
                                                  OverlayImage *overlay = nullptr, LiveSettings *live = nullptr);

} // namespace mhf::psp
