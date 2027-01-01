#pragma once

// What a monster is weak to, for the wikis (docs/17-wiki.md): worked out from the game's own table of how much damage each
// part of its body takes.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace mhf::games {

// A part's row: `size` bytes, with the percentages from `first`: cutting, impact, shots, then the elements in the order
// below (`ice` false for Freedom 1, which has no ice).
struct PartRows {
    std::size_t size = 10, first = 0;
    bool ice = true;
};

// The element that does the most over all the parts, with the one that does at least nine tenths as much. Empty when more
// than two do (the monster has no weakness to speak of) or when there is no part. Reads as many rows as `bytes` holds.
inline std::vector<std::string_view> weaknesses(std::span<const std::uint8_t> bytes, const PartRows &rows = {}) {
    static constexpr std::array<std::string_view, 5> kWithIce{"fire", "water", "ice", "thunder", "dragon"};
    static constexpr std::array<std::string_view, 4> kWithoutIce{"fire", "water", "thunder", "dragon"};
    const std::span<const std::string_view> names = rows.ice ? std::span<const std::string_view>(kWithIce) : kWithoutIce;
    constexpr std::uint8_t kMost = 200; // more is not a percentage: the monster has fewer parts than there was room for
    std::array<unsigned, 5> sums{};
    for (std::size_t at = 0; at + rows.size <= bytes.size(); at += rows.size) {
        const auto row = bytes.subspan(at + rows.first, 3 + names.size());
        if (std::any_of(row.begin(), row.end(), [](std::uint8_t v) { return v > kMost; })) break;
        const auto weapons = row.first(3), elements = row.subspan(3);
        if (weapons[0] == 0 && weapons[1] == 0) continue; // no part
        // The rows that fill the table: everything at 100, or the weapons alone (4 Ultimate's have 100 in the third element).
        if (std::all_of(weapons.begin(), weapons.end(), [](std::uint8_t v) { return v == 100; })) {
            const auto is = [&](std::uint8_t value) { return std::all_of(elements.begin(), elements.end(), [&](std::uint8_t v) { return v == value; }); };
            if (is(100) || is(0)) continue;
            if (rows.ice && elements[2] == 100 && elements[0] + elements[1] + elements[3] + elements[4] == 0) continue;
        }
        for (std::size_t e = 0; e < elements.size(); ++e) sums[e] += elements[e];
    }
    const unsigned most = *std::max_element(sums.begin(), sums.end());
    std::vector<std::string_view> found;
    if (most == 0) return found;
    for (std::size_t e = 0; e < names.size(); ++e)
        if (sums[e] * 10 >= most * 9) found.push_back(names[e]);
    if (found.size() > 2) found.clear();
    return found;
}

// Adds it to a monster's object in the wiki's file.
template <class Json> void write_weakness(Json &json, std::span<const std::uint8_t> bytes, const PartRows &rows = {}) {
    const auto found = weaknesses(bytes, rows);
    if (found.empty()) return;
    json.begin_array("weakness");
    for (const auto element : found) json.value({}, element);
    json.end_array();
}

} // namespace mhf::games
