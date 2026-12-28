#pragma once

// The right stick in Monster Hunter 3 Ultimate. The game turns its camera with the Circle Pad Pro's stick only when the
// player says they have one: it asks a new character once, with "no" chosen first, keeps the answer in the character's
// options (0 not asked yet, 1 do not use it, 2 use it) and reads it when the character is loaded. The runtime always has
// that stick (platforms/3ds/runtime/ir.cpp), so the option always says yes: the question never comes up and the stick,
// or the mouse, turns the camera from the start.

#include "guest_memory.hpp"

#include <cstdint>

namespace mhf::mh3u {

struct CirclePadPro {
    void apply(ctr::GuestMemory& memory) const {
        try {
            const std::uint32_t options = memory.read32(kSave); // sSave's instance
            if (options != 0 && memory.read8(options + kOption) != kUse) memory.write8(options + kOption, kUse);
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kSave = 0x00c3b978;
    static constexpr std::uint32_t kOption = 0x230 + 0x1c; // u8: the options' entry 0x1c
    static constexpr std::uint8_t kUse = 2;
};

} // namespace mhf::mh3u
