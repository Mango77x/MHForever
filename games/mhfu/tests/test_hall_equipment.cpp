// The hall's peer row after a change of equipment (games/mhfu/host/hall_equipment_logic.hpp). Made-up ids: no game data.

#include "check.hpp"
#include "hall_equipment_logic.hpp"

#include <array>
#include <cstdint>

using namespace mhf::mhfu;

namespace {

using Worn = std::array<std::uint8_t, kWornSize>;

// used, kind and id of each of the 6 entries; an empty entry is all zeros.
Worn worn(const std::array<std::array<int, 3>, kWornEntries> &entries) {
    Worn w{};
    for (std::size_t i = 0; i < kWornEntries; ++i) {
        if (entries[i][0] == 0) continue;
        w[i * kWornEntrySize] = 1;
        w[i * kWornEntrySize + 1] = static_cast<std::uint8_t>(entries[i][1]);
        w[i * kWornEntrySize + 2] = static_cast<std::uint8_t>(entries[i][2] & 0xFF);
        w[i * kWornEntrySize + 3] = static_cast<std::uint8_t>(entries[i][2] >> 8);
        w[i * kWornEntrySize + 4] = 6; // the rest of a piece (upgrades, decorations) goes with it
    }
    return w;
}

std::uint16_t id(const Worn &w, std::size_t entry) {
    return static_cast<std::uint16_t>(w[entry * kWornEntrySize + 2] | (w[entry * kWornEntrySize + 3] << 8));
}

} // namespace

int main() {
    // A blade (kind 5) and five armour pieces, as the row was on entering the hall.
    const Worn entered = worn({{{1, 5, 55}, {1, 0, 140}, {1, 1, 147}, {1, 2, 145}, {1, 3, 143}, {1, 4, 141}}});

    // To a bow (kind 6): the game takes off the armour a gunner cannot wear, here all but the head.
    {
        Worn row = entered;
        const Worn bow = worn({{{1, 6, 116}, {0, 0, 0}, {1, 1, 147}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}});
        MHF_CHECK(store_worn_equipment(row, bow));
        MHF_CHECK(row == bow);
        MHF_CHECK(row[1] == 6 && id(row, 0) == 116); // the weapon's kind and id: the quest takes its class from them
        MHF_CHECK(row[kWornEntrySize] == 0);         // the legs are empty, not the old ones
        MHF_CHECK(row[3 * kWornEntrySize] == 0);     // nor is the chest the old one
        MHF_CHECK(id(row, 2) == 147);                // the head stays
        MHF_CHECK(!store_worn_equipment(row, bow));  // the same again changes nothing: no second model reload
    }
    // And back from the bow to a blade.
    {
        Worn row = worn({{{1, 6, 116}, {0, 0, 0}, {1, 1, 147}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}});
        MHF_CHECK(store_worn_equipment(row, entered));
        MHF_CHECK(row == entered);
    }
    // A blade for another blade changes the weapon only.
    {
        Worn row = entered;
        Worn other = entered;
        other[2] = 34;
        MHF_CHECK(store_worn_equipment(row, other));
        MHF_CHECK(id(row, 0) == 34 && row[1] == 5);
        for (std::size_t b = kWornEntrySize; b < kWornSize; ++b) MHF_CHECK(row[b] == entered[b]);
    }
    return mhf::test::finish("mhfu_hall_equipment");
}
