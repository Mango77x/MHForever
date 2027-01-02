#pragma once

#include <array>
#include <cstdint>

namespace mhf::mh3u {

// 3 Ultimate's kinds of weapon, on both consoles, in 4 Ultimate's order, which the advanced controls have: great sword,
// sword and shield, hammer, lance, heavy bowgun, light bowgun, long sword, switch axe, gunlance, bow, dual blades, hunting
// horn. The game has a medium bowgun between its two others. -1 for what is none.
inline int weapon_of(std::uint8_t kind) {
    constexpr std::array<int, 13> kWeapons{0, 1, 2, 3, 4, 4, 5, 6, 7, 8, 9, 10, 11};
    return kind < kWeapons.size() ? kWeapons[kind] : -1;
}

} // namespace mhf::mh3u
