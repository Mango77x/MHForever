#pragma once

// Reading the hunter of this machine and other objects in the memory of the PSP games, for the modules that tell what the
// hunter is doing (hunter_state.cpp; games/mhp3/host/action_state.cpp). Only reads; nothing is taken to be there.

#include "psprecomp/guest_memory.hpp"

#include <cstdint>

namespace mhf::shared {

// A u32 of the object that a pointer of the game leads to, or 0 when there is none. `pointer` is the pointer's own address,
// 0 when it is not known for the release.
[[nodiscard]] inline std::uint32_t object_word(const psprecomp::GuestMemory &m, std::uint32_t pointer, std::uint32_t offset) {
    if (pointer == 0) return 0;
    const std::uint32_t object = m.load32(pointer);
    return m.contains(object, offset + 4) ? m.load32(object + offset) : 0;
}

// Where a game keeps which of its players this machine plays.
struct PlayerSlots {
    std::uint32_t player_id; // GameSys: u8, the slot of this machine's player
    std::uint32_t players;   // PlayerManager: a Player* for each slot
};

// This machine's Player, or 0 when there is none with at least `size` bytes.
[[nodiscard]] inline std::uint32_t local_player(const psprecomp::GuestMemory &m, std::uint32_t sys, std::uint32_t manager,
                                                const PlayerSlots &at, std::uint32_t size) {
    constexpr std::uint32_t kSlots = 6;
    if (!m.contains(sys, at.player_id + 1) || !m.contains(manager, at.players + kSlots * 4)) return 0;
    const std::uint32_t slot = m.load8(sys + at.player_id);
    if (slot >= kSlots) return 0;
    const std::uint32_t player = m.load32(manager + at.players + slot * 4);
    return m.contains(player, size) ? player : 0;
}

} // namespace mhf::shared
