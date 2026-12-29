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
};

// The European cartridge, 1.0.
inline constexpr EquipmentTables kEquipmentEurope10{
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

} // namespace mhf::mh4u::wiki
