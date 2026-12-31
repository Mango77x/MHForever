#pragma once

// Widescreen's camera for the PSP games whose engine builds it as Freedom 2 does (docs/18-mhf2-module.md): the 3D camera
// keeps its aspect ratio (width over height) at camera + 8, which the projection reads for every picture. The two
// functions that set a camera up store the PSP's 480:272 there, built in v0; their call patches (mh_camera_aspect_made
// and mh_camera_aspect_reset in the region map) put the window's shape in v0 instead. Every camera set up is remembered,
// and at every host poll each one that still holds 480:272 or a shape put there before gets the wanted one, so a change
// of window or setting applies at once. The camera's update builds its projection again only when camera + 12 differs
// from the copy it keeps at camera + 16, so a shape written from outside also changes that copy. The GL backend stretches
// the picture to the same shape.

#include "mhf/psp/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace mhf::shared {

class WideCamera {
public:
    // At the two call patches: v0 is what the next instruction stores at camera + 8.
    void set_up(psp::Context &ctx, std::uint32_t camera) {
        const std::uint32_t wanted = wanted_.load();
        ctx.gpr[2] = wanted;
        std::erase(cameras_, camera);
        cameras_.push_back(camera);
        if (cameras_.size() > 16) cameras_.erase(cameras_.begin()); // the oldest: long gone
        if (put_.empty() && wanted != kPspBits) {
            std::fprintf(stderr, "[widescreen] the camera at %08X draws at %.3f:1\n", camera, std::bit_cast<float>(wanted));
        }
        remember(wanted);
    }

    // At every host poll: the shape the frontend wants (0: the PSP's). A camera holding anything else is left alone: the
    // game set it itself, or that memory is something else now.
    template <typename Memory>
    void keep(Memory &memory, float aspect) {
        const std::uint32_t wanted = aspect > 0.0f ? std::bit_cast<std::uint32_t>(aspect) : kPspBits;
        wanted_ = wanted;
        remember(wanted);
        for (const std::uint32_t camera : cameras_) {
            if (!memory.contains(camera + kAspect, kBuiltCopy - kAspect + 4)) continue;
            const std::uint32_t now = memory.load32(camera + kAspect);
            if (now == wanted || (now != kPspBits && std::find(put_.begin(), put_.end(), now) == put_.end())) continue;
            memory.store32(camera + kAspect, wanted);
            memory.store32(camera + kBuiltCopy, memory.load32(camera + kBuilt) ^ 1u); // build it again
        }
    }

private:
    static constexpr std::uint32_t kAspect = 8, kBuilt = 12, kBuiltCopy = 16; // floats in the camera
    static constexpr std::uint32_t kPspBits = 0x3FE1E1E2u;                    // 480 / 272, as the game builds it

    void remember(std::uint32_t shape) {
        if (shape != kPspBits && std::find(put_.begin(), put_.end(), shape) == put_.end()) put_.push_back(shape);
    }

    std::atomic<std::uint32_t> wanted_{kPspBits};
    std::vector<std::uint32_t> cameras_; // the cameras set up so far (the latest last)
    std::vector<std::uint32_t> put_;     // the shapes put into them so far
};

// The camera's culling planes, where the camera has just made them (call patch mh_camera_aspect_culling): left, right, top
// and bottom, 16 bytes each from camera + `planes`, a normal in view space (the view looks down -z). The game draws a
// character or a prop only when its sphere touches all four. It makes the sides from the field of view alone, right for
// the PSP's picture with the field of view of its usual camera, and the top and bottom from the sides divided by the
// shape: with a wider shape the top closes in and people far away, high in the picture, vanish in full view; with another
// field of view all four are off. Here none of them is ever inside the picture, and with a wider shape the sides also
// keep the margin the game gives them. Planes that already are outside stay as the game made them.
template <typename Memory>
void widen_culling(Memory &memory, std::uint32_t camera, std::uint32_t planes) {
    constexpr float kPsp = 480.0f / 272.0f;
    if (planes == 0 || !memory.contains(camera, 16) || !memory.contains(camera + planes, 64)) return;
    const auto get = [&](std::uint32_t at) { return std::bit_cast<float>(memory.load32(camera + at)); };
    const float aspect = get(8), fov = get(12);           // width over height, and the vertical field of view
    const float x = get(planes + 16), z = get(planes + 24); // the right plane: z / x is the tangent of its half-angle
    if (!(aspect > 0.1f) || !(aspect < 16.0f) || !(fov > 0.01f) || !(fov < 3.0f) || !(x > 1e-4f) || !(z > 0.0f)) return;
    const float made_side = z / x, made_up = made_side / aspect, seen = std::tan(fov * 0.5f);
    const float side = std::max(made_side * std::max(aspect / kPsp, 1.0f), seen * aspect);
    const float up = std::max(made_side / std::min(aspect, kPsp), seen);
    const auto put = [&](std::uint32_t plane, float nx, float ny, float nz) {
        memory.store32(camera + planes + plane, std::bit_cast<std::uint32_t>(nx));
        memory.store32(camera + planes + plane + 4, std::bit_cast<std::uint32_t>(ny));
        memory.store32(camera + planes + plane + 8, std::bit_cast<std::uint32_t>(nz));
    };
    if (side > made_side * 1.001f) {
        const float length = std::sqrt(1.0f + side * side);
        put(0, -1.0f / length, 0.0f, side / length);
        put(16, 1.0f / length, 0.0f, side / length);
    }
    if (up > made_up * 1.001f) {
        const float length = std::sqrt(1.0f + up * up);
        put(32, 0.0f, 1.0f / length, up / length);
        put(48, 0.0f, -1.0f / length, up / length);
    }
}

} // namespace mhf::shared
