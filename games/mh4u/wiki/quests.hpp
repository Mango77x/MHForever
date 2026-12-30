#pragma once

// Where one release keeps its monster, drop and quest tables (docs/17-wiki.md has their layouts).

#include <array>
#include <cstdint>

namespace mhf::mh4u::wiki {

struct QuestTables {
    std::uint32_t monster_count{}; // the tables by monster id have this many entries
    // Ids that are no monster: "No enemy", the rocks and a dummy.
    std::array<std::uint8_t, 7> not_monsters{};
    // Icon by monster id (0x7F: none), and the cells of the sheet the game draws them from.
    std::uint32_t icons{}, icon_count{};
    // The Hunter's Notes' monsters: 8 bytes each. The message of the first kind, and the monster whose kind they hide.
    std::uint32_t notebook{}, notebook_count{}, first_kind{}, hidden_kind{};
    // Where a release's names do not tell a form's species by being the same: the form and its species (0 for a form that is
    // not to be taken for the one it shares its name with).
    std::array<std::array<std::uint8_t, 2>, 3> forms{};
    // Capture and part rewards: first pointer by monster id, then four pointers a part (by rank).
    std::uint32_t reward_index{}, reward_lists{}, reward_list_count{};
    // The items a reward list has when it is for a frenzied or apex monster.
    std::array<std::uint16_t, 6> frenzy_items{};
    // Carving: points by monster id (end: the end of the last ones), and the lists they and the shiny drops give by rank.
    // The list numbers of bodies are below first_tail, those of severed tails below first_other.
    std::uint32_t carve_points{}, carve_points_end{}, carve_lists{}, first_tail{}, first_other{};
    std::uint32_t shiny{}; // list number by monster id (0xFFFF: none)
    // The chances out of 32 of each reward of a capture and of a part break.
    std::array<int, 3> capture_draws{};
    std::array<int, 1> break_draws{};
    std::uint32_t map_count{};
};

// The European and North American releases, 1.0 and 1.1.
inline constexpr QuestTables kQuestsWest{
    .monster_count = 123,
    .not_monsters = {0, 81, 84, 85, 86, 87, 104},
    .icons = 0x00E06698,
    .icon_count = 124,
    .notebook = 0x00DF35B0,
    .notebook_count = 91,
    .first_kind = 22,
    .hidden_kind = 28,
    .reward_index = 0x00F384D0,
    .reward_lists = 0x00F386C0,
    .reward_list_count = 1380,
    .frenzy_items = {688, 689, 690, 1645, 1646, 1647},
    .carve_points = 0x01003BEC,
    .carve_points_end = 0x01004ACC,
    .carve_lists = 0x01002A5C,
    .first_tail = 460,
    .first_other = 644,
    .shiny = 0x01003DDC,
    .capture_draws = {32, 32, 22},
    .break_draws = {32},
    .map_count = 21,
};

// Monster Hunter 4G (CTR-P-BFGJ), Rev 1: the same counts.
inline constexpr QuestTables kQuestsJapanRev1 = [] {
    QuestTables t = kQuestsWest;
    t.icons = 0x00DD9D84;
    t.notebook = 0x00DC6760;
    t.forms = {{{43, 42}, {45, 19}, {98, 0}}}; // Savage Deviljho, Furious Rajang and Raging Brachydios
    t.reward_index = 0x00F096C8;
    t.reward_lists = 0x00F098B8;
    t.carve_points = 0x00FD5420;
    t.carve_points_end = 0x00FD6300;
    t.carve_lists = 0x00FD4290;
    t.shiny = 0x00FD5610;
    return t;
}();

} // namespace mhf::mh4u::wiki
