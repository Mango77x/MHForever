#include "sharpness.hpp"

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]
#include "sharpness_logic.hpp"

#include <array>
#include <string_view>

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;

// Struct offsets, found in the European release (2026-12-07, PPSSPP's debugger and the code that wears the blade).
constexpr std::uint32_t kGameSysPlayerId = 0x28;       // u8 in GameSys: the player slot this machine plays
constexpr std::uint32_t kGameSysMenu = 0x10, kCockpitMenu = 0x604, kCockpitWindow = 0x52F; // a game menu is open
constexpr std::uint32_t kPlayerManagerPlayers = 0x0C;  // Player*[6] in the PlayerManager, by player slot
constexpr std::uint32_t kPlayerSlots = 6;
// The Player's own copy of its weapon (u8 type at +1, 5 blademaster; u16 id at +2), what the game's sharpness reads.
constexpr std::uint32_t kPlayerWeapon = 0x4E8;
constexpr std::uint32_t kPlayerSharpnessMost = 0x60C; // s16: the most the blade holds (its level and Sharpness +1 in)
constexpr std::uint32_t kPlayerSharpness = 0x10F2;    // s16: what is left, from the bar's bottom; set to the most as a
                                                      // quest starts, down with each hit, never below 0
constexpr std::uint32_t kWeaponInfoSize = 24;         // mh_blademaster_weapons: model id u16 at +0
constexpr std::uint32_t kWeaponSharpnessBar = 8;      // u8: the weapon's bar in its class's sharpness bars
constexpr std::uint32_t kWeaponClasses = 11;          // mh_sharpness_bars: one table per weapon class
constexpr std::uint8_t kBlademasterWeapon = 5;

constexpr bool kMapped = region::mh_game_sys && region::mh_player_manager && region::mh_horn_songs &&
                         region::mh_blademaster_weapons && region::mh_weapon_model_classes && region::mh_sharpness_bars;

// Where the game draws the blade of its sharpness gauge with the HUD at full size, in the 480x272 canvas (ULES01213,
// measured in a quest): the icon is drawn at (60, 32), its handle up to x 70; the edge runs straight to x 94 and curves
// up to the tip at (100, 33). Each row of the blade, y 33 to 39, ends at its black outline (row_ends), so the darkening
// covers the tip without reaching the picture around it.
constexpr overlay::SharpnessGauge kBlade{.x1 = 70.0f, .y1 = 33.0f, .x2 = 100.0f, .y2 = 39.0f, .tip_right = true,
                                         .row_ends = {102.0f, 101.0f, 100.0f, 98.0f, 97.0f, 95.0f}, .rows = 6};

} // namespace

bool SharpnessGaugeReader::mapped() { return kMapped; }

std::optional<overlay::SharpnessGauge> SharpnessGaugeReader::read(psp::Runtime &rt) const {
    if constexpr (!kMapped) {
        (void)rt;
        return std::nullopt;
    } else {
        // In a quest: the quest overlay (game_task.ovl, where the horn's songs are) is loaded.
        const psp::Program *overlay = rt.active_overlay_at(*region::mh_horn_songs);
        if (overlay == nullptr || !std::string_view(overlay->name).ends_with("_ovl_game_task")) return std::nullopt;
        const psprecomp::GuestMemory &memory = rt.memory();
        const std::uint32_t game_sys = memory.load32(*region::mh_game_sys);
        if (!memory.contains(game_sys + kGameSysPlayerId, 1)) return std::nullopt;
        if constexpr (region::mh_cockpit.has_value()) { // hidden while one of the game's own menus is open over the HUD
            const std::uint32_t cockpit = memory.load32(*region::mh_cockpit);
            const bool menu = memory.load8(game_sys + kGameSysMenu) != 0 ||
                              (memory.contains(cockpit + kCockpitMenu, 1) &&
                               (memory.load8(cockpit + kCockpitMenu) != 0 || memory.load8(cockpit + kCockpitWindow) != 0));
            if (menu) return std::nullopt;
        }
        const std::uint32_t slot = memory.load8(game_sys + kGameSysPlayerId);
        const std::uint32_t manager = memory.load32(*region::mh_player_manager);
        if (slot >= kPlayerSlots || !memory.contains(manager + kPlayerManagerPlayers, kPlayerSlots * 4)) return std::nullopt;
        const std::uint32_t player = memory.load32(manager + kPlayerManagerPlayers + slot * 4);
        if (!memory.contains(player + kPlayerWeapon, 4) || !memory.contains(player + kPlayerSharpness, 2) ||
            !memory.contains(player + kPlayerSharpnessMost, 2)) {
            return std::nullopt;
        }
        if (memory.load8(player + kPlayerWeapon + 1) != kBlademasterWeapon) return std::nullopt;
        // The weapon's bar: its class (from its model) picks the table, its own byte the bar in it.
        const std::uint32_t weapon = *region::mh_blademaster_weapons + memory.load16(player + kPlayerWeapon + 2) * kWeaponInfoSize;
        if (!memory.contains(weapon, kWeaponInfoSize)) return std::nullopt;
        const std::uint32_t weapon_class = memory.load8(*region::mh_weapon_model_classes + memory.load16(weapon));
        if (weapon_class >= kWeaponClasses) return std::nullopt;
        const std::uint32_t bars = memory.load32(*region::mh_sharpness_bars + weapon_class * 4);
        const std::uint32_t bar_at = bars + memory.load8(weapon + kWeaponSharpnessBar) * kSharpnessColours * 2;
        if (bars == 0 || !memory.contains(bar_at, kSharpnessColours * 2)) return std::nullopt;
        std::array<std::int16_t, kSharpnessColours> ends{};
        for (std::uint32_t i = 0; i < kSharpnessColours; ++i) ends[i] = static_cast<std::int16_t>(memory.load16(bar_at + i * 2));
        const auto most = static_cast<std::int16_t>(memory.load16(player + kPlayerSharpnessMost));
        const auto left = static_cast<std::int16_t>(memory.load16(player + kPlayerSharpness));
        if (most <= 0 || left < 0) return std::nullopt; // not in a quest: the blade is set up as one starts
        const std::optional<SharpnessLevel> level =
            sharpness_level(sharpness_bar_from_ends(ends, most), static_cast<std::uint32_t>(left));
        if (!level) return std::nullopt;
        overlay::SharpnessGauge gauge = kBlade;
        gauge.left = sharpness_steps(level->left);
        return gauge;
    }
}

} // namespace mhf::mhfu
