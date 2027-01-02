#pragma once

// Monster Hunter 4 Ultimate above 60 frames a second (docs/15-mh4u-plan.md, M9). The engine steps its game by the time
// each frame took, measured in sixtieths of a second (sMain's rate, 60), and its limiter holds it under a cap (sMain's
// cap, 60 in the European 1.0) and to one new picture per refresh of the screens. So more refreshes and a higher cap
// give more pictures at the same game speed: the runtime refreshes the screens as often as asked
// (Process::set_refresh_rate) and the cap is written once a frame. The engine names the cap itself: sMain registers it
// as its property mMaxFps, at +0x30.
//
// The refresh alone sets the pace: the cap stands above it. A cap at the refresh's own rate (60 against 59.83) leaves
// the limiter a few hundredths of a millisecond, and each time the two drift past each other the game misses every other
// refresh for up to half a second, which players see as hitches.

#include "addresses.hpp"
#include "guest_memory.hpp"

#include <cstdint>
#include <cstring>

namespace mhf::mh4u {

struct FrameRate {
    int pictures = 60; // the pictures a second wanted
    // The cap sets the pace, where the runtime shows the pictures in its own time (ctr::PicaGl::set_between): with room, the
    // game makes 37 a second for 30, and those the screens leave out are steps missed.
    bool even = false;

    // Room for the refresh to set the pace. At 30 the screens take every second refresh (Process::show_every).
    float cap() const { return static_cast<float>(pictures) * (even ? 59.83f / 60 : 1.25f); }

    void apply(ctr::GuestMemory& memory, const Addresses& at) const {
        try {
            const std::uint32_t main = memory.read32(at.main); // sMhMain's instance
            if (main == 0) return;
            std::uint32_t bits = 0;
            const float most = cap();
            std::memcpy(&bits, &most, 4);
            if (memory.read32(main + kCap) != bits) memory.write32(main + kCap, bits);
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kCap = 0x30;               // f32: the limiter's cap, in frames a second
};

} // namespace mhf::mh4u
