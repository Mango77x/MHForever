#pragma once

// Hold to gather (--hold-to-gather) of the PSP games that share Freedom's engine (docs/06-mhfu-module.md section 9): while
// the button that started a gathering stays held, the game gets a new press of it each time the action has ended, until
// the spot is used up (GatheringRepeat). Circle gathers and carves, Square uses the pickaxe or bug net selected in the
// item bar, and Square gathers at Pokke Farm. Each game says where it keeps what is read here.

#include "gathering_logic.hpp"
#include "mhf/psp/runtime.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>

namespace mhf::shared {

struct HoldLayout {
    // Addresses (symbols.toml, [data]); 0 when the release does not map them.
    std::uint32_t game_sys{};       // GameSys*
    std::uint32_t player_manager{}; // PlayerManager*
    std::uint32_t cockpit{};        // Cockpit*: the quest's HUD and its menus
    std::uint32_t pad_pressed{};    // u32: the buttons pressed this frame
    std::uint32_t stage_manager{};  // StageManager*
    std::uint32_t stage_nodes{};    // function (StageManager*, area) -> the area's gathering spots
    std::uint32_t dynamic_nodes{};  // pointer: the spots that come and go (carcasses, tails)
    std::uint32_t farm_control{};   // the village's control state
    // Offsets that change from game to game.
    std::uint32_t cockpit_menu{};      // Cockpit: not 0 while a menu of the game is open
    std::uint32_t inventory{};         // GameSys: the item pouch, {u16 item, u16 count} per slot
    std::uint32_t selected_item{};     // Player: u16, the pouch slot selected in the item bar
    bool wide_area = true;             // Player and the dynamic spots keep the area as a u16 (else a u8)
    std::uint32_t dynamic_node_size{}; // bytes per dynamic spot
    std::uint32_t farm{};              // GameSys: Pokke Farm's state
    std::uint32_t farm_spot{};         // Player: the farm spot the hunter stands at, 0 none
    FarmLists farm_lists{};
    // The items each kind of spot takes.
    std::array<std::uint16_t, 4> pickaxes{}, bug_nets{};

    [[nodiscard]] constexpr bool quest_mapped() const {
        return game_sys != 0 && player_manager != 0 && cockpit != 0 && pad_pressed != 0 && stage_manager != 0 &&
               stage_nodes != 0 && dynamic_nodes != 0;
    }
    [[nodiscard]] constexpr bool farm_mapped() const {
        return game_sys != 0 && player_manager != 0 && pad_pressed != 0 && farm_control != 0 && farm != 0;
    }
};

class HoldToGather {
public:
    explicit HoldToGather(const HoldLayout &layout) : at_(layout) {}
    bool on = false;
    bool circle = true; // false: the game's own aid holds Circle (Freedom Unite's gathering.cpp)
    std::function<bool()> input_blocked; // the frontend's menu or a dialog has the input
    // Hook right after the game has read the pad (mh_pad_updated): adds the press the hold asks for to this frame's.
    void pad_updated(psp::Runtime &rt, const psp::Context &ctx);

private:
    [[nodiscard]] std::optional<std::uint32_t> player(const psprecomp::GuestMemory &memory, std::uint32_t size) const;
    std::uint32_t quest_press(psp::Runtime &rt, const psp::Context &ctx, std::uint32_t held, std::uint32_t pressed);
    std::uint32_t farm_press(psp::Runtime &rt, std::uint32_t held, std::uint32_t pressed);

    HoldLayout at_;
    GatheringRepeat gather_, tool_, farm_;
    std::uint32_t held_ = 0;
};

} // namespace mhf::shared
