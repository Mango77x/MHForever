#include "sharpness_gauge.hpp"

#include "sharpness_logic.hpp"

#include <array>

namespace mhf::shared {
namespace {

// Struct offsets, found in Freedom Unite's European release (2026-12-07, PPSSPP's debugger and the code that wears the
// blade); Freedom 2 has the same ones.
constexpr std::uint32_t kGameSysPlayerId = 0x28;       // u8 in GameSys: the player slot this machine plays
constexpr std::uint32_t kGameSysMenu = 0x10, kCockpitWindow = 0x52F; // a game menu is open
constexpr std::uint32_t kPlayerManagerPlayers = 0x0C;  // Player*[6] in the PlayerManager, by player slot
constexpr std::uint32_t kPlayerSlots = 6;
// The Player's own copy of its weapon (u8 type at +1, 5 blademaster; u16 id at +2), what the game's sharpness reads.
constexpr std::uint32_t kPlayerWeapon = 0x4E8;
constexpr std::uint32_t kWeaponInfoSize = 24;         // a blademaster weapon's record: model id u16 at +0
constexpr std::uint32_t kWeaponSharpnessBar = 8;      // u8: the weapon's bar in its class's sharpness bars
constexpr std::uint32_t kWeaponClasses = 11;          // one table of bars per weapon class
constexpr std::uint8_t kBlademasterWeapon = 5;

} // namespace

std::optional<float> sharpness_left(psp::Runtime &rt, const SharpnessLayout &at) {
    if (!at.mapped() || !rt.overlay_active("_ovl_game_task")) return std::nullopt; // only in a quest
    const psprecomp::GuestMemory &memory = rt.memory();
    const std::uint32_t game_sys = memory.load32(at.game_sys);
    if (!memory.contains(game_sys + kGameSysPlayerId, 1)) return std::nullopt;
    if (at.cockpit != 0) { // hidden while one of the game's own menus is open over the HUD
        const std::uint32_t cockpit = memory.load32(at.cockpit);
        const bool menu = memory.load8(game_sys + kGameSysMenu) != 0 ||
                          (memory.contains(cockpit + at.cockpit_menu, 1) &&
                           (memory.load8(cockpit + at.cockpit_menu) != 0 || memory.load8(cockpit + kCockpitWindow) != 0));
        if (menu) return std::nullopt;
    }
    const std::uint32_t slot = memory.load8(game_sys + kGameSysPlayerId);
    const std::uint32_t manager = memory.load32(at.player_manager);
    if (slot >= kPlayerSlots || !memory.contains(manager + kPlayerManagerPlayers, kPlayerSlots * 4)) return std::nullopt;
    const std::uint32_t player = memory.load32(manager + kPlayerManagerPlayers + slot * 4);
    if (!memory.contains(player + kPlayerWeapon, 4) || !memory.contains(player + at.left, 2) ||
        !memory.contains(player + at.most, 2)) {
        return std::nullopt;
    }
    if (memory.load8(player + kPlayerWeapon + 1) != kBlademasterWeapon) return std::nullopt;
    // The weapon's bar: its class (from its model) picks the table, its own byte the bar in it.
    const std::uint32_t weapon = at.weapons + memory.load16(player + kPlayerWeapon + 2) * kWeaponInfoSize;
    if (!memory.contains(weapon, kWeaponInfoSize)) return std::nullopt;
    const std::uint32_t weapon_class = memory.load8(at.model_classes + memory.load16(weapon));
    if (weapon_class >= kWeaponClasses) return std::nullopt;
    const std::uint32_t bars = memory.load32(at.bars + weapon_class * 4);
    const std::uint32_t bar_at = bars + memory.load8(weapon + kWeaponSharpnessBar) * kSharpnessColours * 2;
    if (bars == 0 || !memory.contains(bar_at, kSharpnessColours * 2)) return std::nullopt;
    std::array<std::int16_t, kSharpnessColours> ends{};
    for (std::uint32_t i = 0; i < kSharpnessColours; ++i) ends[i] = static_cast<std::int16_t>(memory.load16(bar_at + i * 2));
    // What is left is set to the most as a quest starts, goes down with each hit and is never below 0.
    const auto most = static_cast<std::int16_t>(memory.load16(player + at.most));
    const auto left = static_cast<std::int16_t>(memory.load16(player + at.left));
    if (most <= 0 || left < 0) return std::nullopt; // not in a quest: the blade is set up as one starts
    const std::optional<SharpnessLevel> level = sharpness_level(sharpness_bar_from_ends(ends, most), static_cast<std::uint32_t>(left));
    if (!level) return std::nullopt;
    return sharpness_steps(level->left);
}

} // namespace mhf::shared
