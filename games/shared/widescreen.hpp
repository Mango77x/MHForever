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

} // namespace mhf::shared
