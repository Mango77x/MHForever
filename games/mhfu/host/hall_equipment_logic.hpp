#pragma once

// --hall-change-equipment: a hunter's worn equipment as the hall's peer table keeps it (games/mhfu/host/main.cpp).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace mhf::mhfu {

// 6 entries of 12 bytes {u8 used, u8 kind, u16 id, ...}: the weapon, then the armour kinds 0 to 4 (legs, head, chest,
// arms, waist). GameSys (+0x4C0) and a row of the peer table (+0x40) keep them in that same order.
inline constexpr std::size_t kWornEntries = 6, kWornEntrySize = 12, kWornSize = kWornEntries * kWornEntrySize;

// Writes the worn equipment into a hunter's row, entry for entry; true when the row changed. By position, not by the
// kind byte: a weapon's kind is 5 for a blade and 6 for a gun, so a swap between the two has no entry of the same kind
// to go to, and an empty entry is all zeros, kind 0, the legs' kind.
inline bool store_worn_equipment(std::span<std::uint8_t, kWornSize> row, std::span<const std::uint8_t, kWornSize> worn) {
    bool changed = false;
    for (std::size_t b = 0; b < kWornSize; ++b) {
        if (row[b] != worn[b]) {
            row[b] = worn[b];
            changed = true;
        }
    }
    return changed;
}

} // namespace mhf::mhfu
