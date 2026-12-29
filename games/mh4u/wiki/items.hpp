#pragma once

// Where one release keeps its item, skill, combination and shop tables (docs/17-wiki.md has their layouts).

#include <array>
#include <cstdint>

namespace mhf::mh4u::wiki {

struct ItemTables {
    // Items: one record each, by item id. The last one is the game's "(None)".
    std::uint32_t items{}, item_count{};
    // The straight-line code of the static initialiser that builds the icon colours, and where it puts them (R, G, B, A).
    std::uint32_t colour_code{}, colour_code_end{}, colours{}, colour_count{};
    // Decorations by the index their item's record gives, from index 0 (none), and their recipes.
    std::uint32_t decorations{}, decoration_count{}, recipes{}, recipe_count{};
    // Per skill tree, the skills its totals give, up to a tree 0xFFFF. The trees and skills that have a text.
    std::uint32_t activation{}, tree_count{}, skill_count{};
    // Combinations: groups by first item, their records, the game's list of pairs (ends at 0xFFFF), base rates, and per kind of
    // quantity its largest number and its chances.
    std::uint32_t combo_groups{}, combo_group_count{}, combos{}, combo_count{}, combo_list{};
    std::uint32_t combo_rates{}, combo_rate_count{}, combo_maximum{}, combo_quantities{}, combo_quantity_count{};
    // Shops: lists that end at item 0. The merchant has one of several lists at a time.
    std::uint32_t village_shop{}, guild_shop{}, elder_shop{};
    std::array<std::uint32_t, 6> merchant{};
};

// European 1.0 (CTR-P-BFGP).
inline constexpr ItemTables kItemsEurope10{
    .items = 0x00F029E4,
    .item_count = 1937,
    .colour_code = 0x00D5A364,
    .colour_code_end = 0x00D5A640,
    .colours = 0x0108A1AC,
    .colour_count = 14,
    .decorations = 0x00F578D4,
    .decoration_count = 290,
    .recipes = 0x00F5530C,
    .recipe_count = 238,
    .activation = 0x00F5DFF0,
    .tree_count = 145,
    .skill_count = 278,
    .combo_groups = 0x00F2C212,
    .combo_group_count = 68,
    .combos = 0x00F2BCD2,
    .combo_count = 168,
    .combo_list = 0x00F2C322,
    .combo_rates = 0x00F2BC86,
    .combo_rate_count = 6,
    .combo_maximum = 0x00F2BCBC,
    .combo_quantities = 0x00F2BC90,
    .combo_quantity_count = 11,
    .village_shop = 0x00F0D6FC,
    .guild_shop = 0x00F0D98A,
    .elder_shop = 0x00F0DC1E,
    .merchant = {0x00F0DF86, 0x00F0DFBC, 0x00F0DFF2, 0x00F0E028, 0x00F0E05E, 0x00F0E094},
};

// The other European and North American releases differ in the initialiser and, in 1.1, in where it puts the colours.
constexpr ItemTables with_colours(ItemTables tables, std::uint32_t code, std::uint32_t colours) {
    tables.colour_code_end = code + (tables.colour_code_end - tables.colour_code);
    tables.colour_code = code;
    tables.colours = colours;
    return tables;
}
inline constexpr ItemTables kItemsNorthAmerica10 = with_colours(kItemsEurope10, 0x00D5A33C, 0x0108A1AC);
inline constexpr ItemTables kItemsEurope11 = with_colours(kItemsEurope10, 0x00D5A9FC, 0x0108A1B4);
inline constexpr ItemTables kItemsNorthAmerica11 = with_colours(kItemsEurope10, 0x00D5A9AC, 0x0108A1B4);

// Monster Hunter 4G (CTR-P-BFGJ), Rev 1.
inline constexpr ItemTables kItemsJapanRev1{
    .items = 0x00ED3BEC,
    .item_count = 1937,
    .colour_code = 0x00D2E860,
    .colour_code_end = 0x00D2EB3C,
    .colours = 0x0105B9C4,
    .colour_count = 14,
    .decorations = 0x00F291FA,
    .decoration_count = 290,
    .recipes = 0x00F26C3C,
    .recipe_count = 238,
    .activation = 0x00F2FB14,
    .tree_count = 145,
    .skill_count = 278,
    .combo_groups = 0x00EFD40A,
    .combo_group_count = 68,
    .combos = 0x00EFCECA,
    .combo_count = 168,
    .combo_list = 0x00EFD51A,
    .combo_rates = 0x00EFCE7E,
    .combo_rate_count = 6,
    .combo_maximum = 0x00EFCEB4,
    .combo_quantities = 0x00EFCE88,
    .combo_quantity_count = 11,
    .village_shop = 0x00EDE904,
    .guild_shop = 0x00EDEB92,
    .elder_shop = 0x00EDEE26,
    .merchant = {0x00EDF18E, 0x00EDF1C4, 0x00EDF1FA, 0x00EDF230, 0x00EDF266, 0x00EDF29C},
};

} // namespace mhf::mh4u::wiki
