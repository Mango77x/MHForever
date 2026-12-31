#pragma once

// Where GameSys keeps what the hunter has (found 2026-12-18 in the European release; the save's layout is the
// decompilation's UserData at +0x4A0, the hunter rank at +0x44BC and the hunt counters at +0x44CC checked earlier with
// PPSSPP's debugger). Used by the item and equipment sets (loadouts.cpp) and the wishlist (wishlist.cpp).

#include <cstdint>

namespace mhf::mhfu {

inline constexpr std::uint32_t kGameSysName = 0x4A0;         // u8[16]: the hunter's name
inline constexpr std::uint32_t kGameSysEquipmentBox = 0x548; // 1000 x 12 bytes: u8 present, u8 kind, u16 id...
inline constexpr std::uint32_t kGameSysItemBox = 0x3428;     // 1000 x {u16 item, s16 count}
// The pouch is kept twice: the save's copy, and the one the game works with (the item box's menus, quests), which the
// game copies to the save's at times (0x088D8900, and back at 0x088D893C). The sets read the working one and write both.
inline constexpr std::uint32_t kGameSysPouch = 0x43C8;         // 24 x {u16 item, s16 count}: the save's
inline constexpr std::uint32_t kGameSysWorkingPouch = 0x6AEA6; // the same, as the game works with it (mh_inventory_slot)
inline constexpr std::uint32_t kEquipmentBoxSlots = 1000, kItemBoxSlots = 1000;

} // namespace mhf::mhfu
