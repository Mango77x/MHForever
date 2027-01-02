#pragma once

// Where Dos keeps the wiki's tables (docs/30-wiki-mhdos.md): addresses in the console's memory and numbers of DATA.BIN
// files. They are the same in the Japanese release (SLPM-66280, version 1.04) and in the copy with the English patch, whose
// text is other bytes behind the same pointers.

#include <array>
#include <cstdint>

namespace mhf::mhdos::wiki {

// A code module: a file of DATA.BIN's second archive, loaded whole at `address`.
struct ModuleAt {
    std::uint32_t file = 0, address = 0;
};

struct Layout {
    ModuleAt menu{0, 0x2E3900};  // sub_main.bin, always loaded: items, equipment, skills, combinations, most text
    ModuleAt town{3, 0x6AF200};  // lobby.bin: recipes, upgrades, shops
    ModuleAt field{5, 0x8FAE00}; // gm_sub.bin: what monsters give

    // In `menu`. Names are u32 pointers to text, one per id.
    std::uint32_t items = 0x45F110;              // 24 bytes per item
    std::uint32_t item_names = 0x464770;
    std::uint32_t item_descriptions = 0x432A10;     // u32 pointer per item
    std::uint32_t item_colours = 0x430A70;       // u32 per icon colour: bytes B, G, R, A
    std::uint32_t blades = 0x44CCA0;             // 24 bytes per blademaster weapon
    std::uint32_t blade_names = 0x45C2E0;
    std::uint32_t guns = 0x44FA30;               // 24 bytes per gunner weapon
    std::uint32_t gun_names = 0x45CA80;
    std::uint32_t equipment_descriptions = 0x4338C0; // four u32 pointers (a line each) per piece: blades, guns, armor
    std::uint32_t weapon_classes = 0x45DF80;     // u8 per weapon model
    std::uint32_t class_names = 0x446030;
    std::uint32_t attack_multipliers = 0x4326C0; // u32 per class: percent
    std::uint32_t sharpness_bars = 0x45E860;     // u32 pointer per class, to s16[6] per bar
    std::uint32_t element_names = 0x446260;      // five elements, then three statuses
    std::uint32_t rarity_colours = 0x43AB38;     // u8 per rarity: its colour in rarity_palette
    std::uint32_t rarity_palette = 0x43AB10;     // u32: bytes B, G, R
    std::array<std::uint32_t, 5> armor{0x450630, 0x452DC0, 0x4553C0, 0x4578F0, 0x459E00}; // 40 bytes per piece
    std::array<std::uint32_t, 5> armor_names{0x45CC80, 0x45D080, 0x45D450, 0x45D810, 0x45DBD0};
    std::uint32_t skill_names = 0x447140;
    std::uint32_t tree_names = 0x447470;
    std::uint32_t skill_activations = 0x44A9A0;  // 16 bytes per skill tree, up to a tree 0xFFFF
    std::uint32_t decorations = 0x403DF0;        // 16 bytes per decoration
    std::uint32_t combos = 0x41D2F0;             // 8 bytes per combination
    std::uint32_t combo_index = 0x41D8E0;        // u8 count, u8 first per item
    std::uint32_t triple_combos = 0x41E020;      // the same with three items
    std::uint32_t triple_pairs = 0x41E1A0;       // u16 second item, s8 count, u8 first
    std::uint32_t triple_index = 0x41E250;       // u8 count, u8 first pair per item
    std::uint32_t combo_rates = 0x41E988;        // u8: percent per rate class
    std::uint32_t combo_least = 0x41E9F0;        // u32 pointer per quantity class: the first byte is the least it makes
    std::uint32_t combo_most = 0x41EA18;         // u8 per quantity class: the most it makes
    std::uint32_t monster_names = 0x445620;
    std::uint32_t map_names = 0x446E80;

    // In `town`.
    std::uint32_t armor_recipes = 0x802C70;      // 24 bytes per recipe, up to a kind 0xFF
    std::uint32_t weapon_recipes = 0x805D00;     // the same
    std::uint32_t blade_upgrades = 0x807340;     // 24 bytes per weapon
    std::uint32_t gun_upgrades = 0x80A0D0;       // the same
    std::uint32_t decoration_recipes = 0x7E8AB0; // 18 bytes per recipe, up to an item 0

    // In `field`.
    std::uint32_t monster_parts = 0x90CBD0;      // u32 pointer per monster to u32 pointers, one per state: 10 bytes per part
    std::uint32_t carve_lists = 0x92DDA0;        // u32 pointer per list: u16 percent, u16 item, up to a 0xFFFF
    std::uint32_t carves = 0x92E8B0;             // u32 pointer per monster to 16-byte records
    std::uint32_t shiny_drops = 0x92EB10;        // u32 pointer per monster to 8-byte records
    std::uint32_t reward_lists = 0x930B00;       // u32 pointer per list: u16 percent, u16 item, u16 quantity, up to a 0xFFFF
    std::uint32_t rewards = 0x931060;            // 8 bytes per capture or broken part, up to a monster 0xFF

    // Files of DATA.BIN's first archive.
    std::uint32_t icons = 41;    // compressed: the item and weapon icons
    std::uint32_t monster_icons = 31; // compressed: a TIM2
    std::uint32_t quests = 6586; // an archive: six files per quest
};

} // namespace mhf::mhdos::wiki
