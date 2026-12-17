#pragma once

// Monster Hunter 4 Ultimate above 60 frames a second (docs/15-mh4u-plan.md, M9). The engine steps its game by the time
// each frame took, measured in sixtieths of a second (sMain's rate, 60), and its limiter holds it under a cap (sMain's
// cap, 60 in the European 1.0) and to one new picture per refresh of the screens. So more refreshes and a higher cap
// give more pictures at the same game speed: the runtime refreshes the screens as often as asked
// (Process::set_refresh_rate) and the cap is written once a frame. The engine names the cap itself: sMain registers it
// as its property mMaxFps, at +0x30.

#include "addresses.hpp"
#include "guest_memory.hpp"

#include <cstdint>
#include <cstring>

namespace mhf::mh4u {

struct FrameRate {
    float cap = 60.0f;

    void apply(ctr::GuestMemory& memory, const Addresses& at) const {
        try {
            const std::uint32_t main = memory.read32(at.main); // sMhMain's instance
            if (main == 0) return;
            std::uint32_t bits = 0;
            std::memcpy(&bits, &cap, 4);
            if (memory.read32(main + kCap) != bits) memory.write32(main + kCap, bits);
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kCap = 0x30;               // f32: the limiter's cap, in frames a second
};

} // namespace mhf::mh4u
