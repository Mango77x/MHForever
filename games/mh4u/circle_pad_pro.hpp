#pragma once

// The right stick in Monster Hunter 4 Ultimate and 4G. The game knows about the Circle Pad Pro in two places: the answer
// to the question at the title (sUserData: 0 not asked yet, 1 no, 2 yes), which connects it, and an option of each
// hunter, off for a new one. A hunter whose option is off keeps the stick until the first quest ends: the game reads the
// option again on the way back to the village and disconnects the Circle Pad Pro, until the title connects it again. The
// runtime always has that stick (platforms/3ds/runtime/ir.cpp), so both always say yes, as in 3 Ultimate
// (mh3u/circle_pad_pro.hpp): the question never comes up and the stick works from the start.

#include "addresses.hpp"
#include "guest_memory.hpp"

#include <cstdint>

namespace mhf::mh4u {

struct CirclePadPro {
    void apply(ctr::GuestMemory& memory, const Addresses& at) const {
        try {
            const std::uint32_t save = memory.read32(at.save);
            if (save != 0 && memory.read32(save + kAnswer) != kYes) memory.write32(save + kAnswer, kYes);
            // With the option on and nothing connected the game says the connection was lost and turns it off again, so
            // the option waits for the connection. It stays off for a player who turns it off in the game's options.
            const std::uint32_t pad = memory.read32(at.pad);
            const std::uint32_t control = memory.read32(at.game_control);
            if (pad == 0 || control == 0) return;
            const bool connected = (memory.read32(pad + kWanted) & kWantedBit) != 0 && memory.read8(pad + kConnected) != 0;
            if (connected && memory.read8(control + kOption) == 0) {
                memory.write8(control + kOption, 1);
            }
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kAnswer = 0x54;
    static constexpr std::uint32_t kYes = 2;
    static constexpr std::uint32_t kWanted = 0x300;
    static constexpr std::uint32_t kWantedBit = 8; // the game wants it connected
    static constexpr std::uint32_t kConnected = 0x308;
    static constexpr std::uint32_t kOption = 0x64 + 0x19; // u8: the options' entry 0x19
};

} // namespace mhf::mh4u
