#pragma once

// Monster Hunter 4 Ultimate above 60 frames a second (docs/15-mh4u-plan.md, M9). The engine steps its game by the time
// each frame took, measured in sixtieths of a second (sMain's rate, 60), and its limiter holds it under a cap (sMain's
// cap, 60 in the European 1.0) and to one new picture per refresh of the screens. So more refreshes and a higher cap
// give more pictures at the same game speed: the runtime refreshes the screens as often as asked
// (Process::set_refresh_rate) and the cap is written once a frame. As MH4UltimateDC (GPL-3.0) found and does for USA
// 1.3.0. Its notes also report a race when a quest starts above 60 fps, from Azahar's asynchronous file reads; it never
// showed with reads done in place, as this runtime does them.

#include "guest_memory.hpp"

#include <cstdint>
#include <cstring>

namespace mhf::mh4u {

struct FrameRate {
    float cap = 60.0f;

    void apply(ctr::GuestMemory& memory) const {
        try {
            const std::uint32_t main = memory.read32(kMainPointer);
            if (main == 0) return;
            std::uint32_t bits = 0;
            std::memcpy(&bits, &cap, 4);
            if (memory.read32(main + kCap) != bits) memory.write32(main + kCap, bits);
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kMainPointer = 0x0105718c; // sMhMain's instance, EU and USA 1.0 (USA 1.3.0: 0x01057194)
    static constexpr std::uint32_t kCap = 0x30;               // f32: the limiter's cap, in frames a second
};

} // namespace mhf::mh4u
