#pragma once

// The 4 Ultimate wiki's equipment (docs/17-wiki.md): weapons, armor, their recipes, the weapon icons and rarity
// colours.

#include "wiki.hpp"

#include <array>
#include <cstdint>

namespace mhf::mh4u::wiki {

inline constexpr std::size_t kWeaponClasses = 14;

// Guest addresses, but for glaive_upgrade_count and upgrade_counts. A table per weapon class is in the game's own order
// of them (kClasses in equipment.cpp).
struct EquipmentTables {
    std::uint32_t descriptions;       // u32 pointers (armor slots, talismans, weapon classes) to u16 Exp messages
    std::uint32_t blades;             // u32 pointers to 24-byte records, 0 for the bowguns and the bow
    std::uint32_t guns;               // u32 pointers to 40-byte records, for the bowguns and the bow
    std::uint32_t armor;              // u32 pointers (body, arms, waist, legs, head) to 40-byte records
    std::uint32_t attack_classes;     // u8 per weapon class: its place in attack_multipliers
    std::uint32_t attack_multipliers; // u32, in hundredths
    std::uint32_t sharpness_bars;     // 14 bytes a bar: the end of each of the 7 colours, s16
    std::uint32_t armor_recipes;      // 24-byte records up to a type of 0xFF
    std::uint32_t weapon_recipes;     // the same
    std::uint32_t upgrades;           // u32 pointers to 24-byte records, 0 for the insect glaives
    std::array<std::uint16_t, kWeaponClasses> upgrade_counts;
    std::uint32_t glaive_upgrades; // 12-byte records
    std::uint16_t glaive_upgrade_count;
    std::uint32_t shelling_types;      // u32 messages of msg\common\Menu, 3
    std::uint32_t switch_axe_phials;   // u16 messages of msg\common\Menu, 6
    std::uint32_t charge_blade_phials; // the same, 2
    std::uint32_t rarity_colours;      // R, G, B per rarity
    std::uint32_t icons;               // u8 per weapon class: its square in the icon texture
    // Their messages of msg\common\Menu: fire, water, thunder, dragon and ice; poison, paralysis, sleep and blast.
    std::array<std::uint16_t, 5> element_names{557, 555, 558, 559, 556};
    std::array<std::uint16_t, 4> status_names{544, 545, 546, 550};
};

// The European and North American cartridges, 1.0 and 1.1.
inline constexpr EquipmentTables kEquipmentWest{
    .descriptions = 0x00DF4FE4,
    .blades = 0x00F58868,
    .guns = 0x00F588A0,
    .armor = 0x00F588DC,
    .attack_classes = 0x00F5F303,
    .attack_multipliers = 0x00ED24A0,
    .sharpness_bars = 0x00F581E4,
    .armor_recipes = 0x00F400FC,
    .weapon_recipes = 0x00F51DFC,
    .upgrades = 0x00F56974,
    .upgrade_counts = {228, 235, 231, 200, 172, 142, 207, 182, 206, 190, 214, 171, 0, 101},
    .glaive_upgrades = 0x00F569AC,
    .glaive_upgrade_count = 135,
    .shelling_types = 0x00ED2694,
    .switch_axe_phials = 0x00ED26A0,
    .charge_blade_phials = 0x00ED2480,
    .rarity_colours = 0x00E063F6,
    .icons = 0x00FB8117,
};

// The Japanese cartridge, Rev 1 (Monster Hunter 4G). The messages the others name the elements with are longer in it
// ("fire attribute", "poison phial boost"), so these are the short ones.
inline constexpr EquipmentTables kEquipmentJapanRev1{
    .descriptions = 0x00DC8200,
    .blades = 0x00F2A18C,
    .guns = 0x00F2A1C4,
    .armor = 0x00F2A200,
    .attack_classes = 0x00F30E27,
    .attack_multipliers = 0x00EA380C,
    .sharpness_bars = 0x00F29B0A,
    .armor_recipes = 0x00F112F4,
    .weapon_recipes = 0x00F2348C,
    .upgrades = 0x00F282A4,
    .upgrade_counts = {228, 235, 231, 200, 172, 142, 207, 182, 206, 190, 215, 170, 0, 101},
    .glaive_upgrades = 0x00F282DC,
    .glaive_upgrade_count = 135,
    .shelling_types = 0x00EA3A24,
    .switch_axe_phials = 0x00EA3A30,
    .charge_blade_phials = 0x00EA37EC,
    .rarity_colours = 0x00DD9AFE,
    .icons = 0x00F89C23,
    .element_names = {327, 328, 330, 331, 329},
    .status_names = {332, 333, 334, 335},
};

} // namespace mhf::mh4u::wiki
