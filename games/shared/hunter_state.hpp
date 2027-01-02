#pragma once

// Where the hunter is and what weapon they have, for the advanced controls (core/host/actions.hpp), in the PSP games that
// share Freedom's engine: Freedom, Freedom 2 and Freedom Unite. Only reads the game's memory; each game says where.

#include "host/actions.hpp"
#include "mhf/psp/runtime.hpp"

#include <cstdint>

namespace mhf::shared {

struct HunterLayout {
    // The addresses of the pointers (symbols.toml, [data]).
    std::uint32_t game_sys{};       // GameSys*
    std::uint32_t player_manager{}; // PlayerManager*
    std::uint32_t cockpit{};        // Cockpit*: the quest's HUD and its menus
    std::uint32_t farm_control{};   // the village's control state
    // The tables that give a weapon's class: its record, the model id at the start of it, and the class of each model.
    std::uint32_t blade_weapons{}, gun_weapons{}, model_classes{};
    int weapon_classes{}; // how many the game has
    // Offsets that change from game to game.
    std::uint32_t cockpit_menu{};                // Cockpit: not 0 while a menu of the game is open (Cockpit_menu_chk)
    std::uint32_t control_busy{0x1A};            // the control state: 0 while the hunter can walk and act
    std::uint32_t stance{0x410}, weapon{0x4E8};  // Player: u8, 8 while the weapon is out; u8 type at +1 and u16 id at +2
    std::uint32_t blade_bytes{24}, gun_bytes{28}; // a weapon's record
    bool wide_model{true};                       // the model id is a u16 (else a u8)
    // Screens that set none of the game's menu flags. 0: not known for the game or its release, and not looked at.
    std::uint32_t box_flags{};             // Player: u32, the hunter is at the supply box or another box of a quest
    std::uint32_t box_open{0x202};         // its bits that make the game give the hunter none of the buttons
    std::uint32_t stage_manager{};         // the address of the StageManager*; the one of the quest's results is beside it
    std::uint32_t results_step{0xA0};      // the results: u32, the step they are at, 0 before and after them
    std::uint32_t results_steps{};         // how many there are
    std::uint32_t kitchen{};               // the address of the pointer to the Felyne Kitchen
    std::uint32_t kitchen_mode{0x6C};      // the kitchen: u32, 1 from its meal menu until the meal is being made
};

inline constexpr int kBowClass = 10; // a bow, in Freedom 2 and Freedom Unite; Freedom has none

[[nodiscard]] host::ActionState hunter_state(psp::Runtime &rt, const HunterLayout &at);

} // namespace mhf::shared
