#pragma once

// The sharpness gauge (docs/06-mhfu-module.md section 9) of the PSP games that share Freedom's engine: how much of the
// current sharpness colour the hunter's blademaster weapon has left, read from the game on every host poll and shown on
// the game's own gauge (Frontend::set_sharpness: the renderer darkens the blade the game draws). The logic is in
// sharpness_logic.hpp; each game says where it keeps what is read.

#include "mhf/psp/runtime.hpp"

#include <cstdint>
#include <optional>

namespace mhf::shared {

struct SharpnessLayout {
    // Addresses (symbols.toml, [data]); 0 when the release does not map them.
    std::uint32_t game_sys{};       // GameSys*
    std::uint32_t player_manager{}; // PlayerManager*
    std::uint32_t cockpit{};        // Cockpit*: the quest's HUD and its menus (0: not looked at)
    std::uint32_t weapons{};        // a record per blademaster weapon: its model (at +0) and its bar (u8 at weapon_bar)
    std::uint32_t model_classes{};  // u8 per weapon model: its class
    std::uint32_t bars{};           // a pointer per weapon class: its bars, `colours` s16 each (where each colour ends)
    // Offsets that change from game to game.
    std::uint32_t cockpit_menu{};     // Cockpit: not 0 while a menu of the game is open
    std::uint32_t cockpit_window = 0x52F; // Cockpit: not 0 while a window is open over the HUD
    std::uint32_t most{}, left{};     // Player: s16, the most the blade holds and what is left of it
    std::uint32_t colours = 7;        // how many colours a bar has: Freedom and Freedom 2 have no purple (6)
    std::uint32_t weapon = 0x4E8;     // Player: the weapon carried, its kind (u8 at +1) and its id (u16 at +2)
    std::uint32_t weapon_bytes = 24, weapon_bar = 8; // the size of a weapon's record, and where its bar is in it
    std::uint32_t weapon_classes = 11;               // a table of bars per weapon class
    bool wide_model = true;                          // the model is a u16 (else a u8)
    [[nodiscard]] constexpr bool mapped() const {
        return game_sys != 0 && player_manager != 0 && weapons != 0 && model_classes != 0 && bars != 0;
    }
};

// How much of the current colour is left, 0..1 in steps of kSharpnessStep. std::nullopt outside quests, with a gunner's
// weapon, while one of the game's menus is open, or when the release does not map what it reads.
[[nodiscard]] std::optional<float> sharpness_left(psp::Runtime &rt, const SharpnessLayout &at);

} // namespace mhf::shared
