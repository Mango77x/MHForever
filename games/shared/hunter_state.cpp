#include "hunter_state.hpp"

#include "hunter_memory.hpp"

namespace mhf::shared {
namespace {

// Struct offsets that are the same in the three games (games/mhfu/host: gathering.cpp, horn_songs.cpp).
constexpr std::uint32_t kGameSysMenu = 0x10;
constexpr PlayerSlots kPlayerSlots{.player_id = 0x28, .players = 0x0C};
constexpr std::uint8_t kWeaponDrawn = 0x08;
constexpr std::uint8_t kBlademasterWeapon = 5; // a gunner's is another type
constexpr std::uint32_t kWeaponModels = 0x1000;
constexpr std::uint32_t kBoxOpen = 0x202;    // while either bit is set the game gives the hunter none of the buttons
constexpr std::uint32_t kQuestResults = 0x38; // from the StageManager's pointer to that of the results, in every release
constexpr std::uint32_t kKitchenOrdering = 1;

int weapon_class(const psprecomp::GuestMemory &m, std::uint32_t player, const HunterLayout &at) {
    const bool blade = m.load8(player + at.weapon + 1) == kBlademasterWeapon;
    const std::uint32_t id = m.load16(player + at.weapon + 2);
    const std::uint32_t record = blade ? at.blade_weapons + id * at.blade_bytes : at.gun_weapons + id * at.gun_bytes;
    if (!m.contains(record, 2)) return host::kAnyWeapon;
    const std::uint32_t model = at.wide_model ? m.load16(record) : m.load8(record);
    if (model >= kWeaponModels) return host::kAnyWeapon;
    const int type = m.load8(at.model_classes + model);
    return type < at.weapon_classes ? type : host::kAnyWeapon;
}

// The game has flags for an open menu (kGameSysMenu, cockpit_menu), but these two screens set neither. Without a check of
// their own the hunter would seem to be walking, and the movement keys would press the stick, which no menu reads.

// The supply box, or another box of a quest. While one is open the game ignores the hunter's buttons, and it keeps that in
// a flag of the Player.
bool box_open(const psprecomp::GuestMemory &m, std::uint32_t player, const HunterLayout &at) {
    if (at.box_flags == 0 || !m.contains(player, at.box_flags + 4)) return false;
    return (m.load32(player + at.box_flags) & kBoxOpen) != 0;
}

// The results after a quest: the rewards, and selling them. They go through numbered steps, and the step is 0 when they are
// closed. A number past the last step is not one of theirs, so it does not count as open.
bool results_open(const psprecomp::GuestMemory &m, const HunterLayout &at) {
    if (at.stage_manager == 0) return false;
    const std::uint32_t step = object_word(m, at.stage_manager + kQuestResults, at.results_step);
    return step != 0 && step < at.results_steps;
}

} // namespace

host::ActionState hunter_state(psp::Runtime &rt, const HunterLayout &at) {
    host::ActionState state;
    const auto &m = rt.memory();
    const std::uint32_t sys = m.load32(at.game_sys), manager = m.load32(at.player_manager), cockpit = m.load32(at.cockpit);
    const std::uint32_t player = local_player(m, sys, manager, kPlayerSlots, at.weapon + 4);
    if (player == 0) return state;
    state.weapon = weapon_class(m, player, at);
    if (m.load8(sys + kGameSysMenu) != 0) return state;
    if (rt.overlay_active("_ovl_game_task")) {
        if (!m.contains(cockpit, at.cockpit_menu + 1) || m.load8(cockpit + at.cockpit_menu) != 0) return state;
        if (box_open(m, player, at) || results_open(m, at)) return state;
        state.now = (m.load8(player + at.stance) & kWeaponDrawn) != 0 ? host::when::kDrawn : host::when::kSheathed;
    } else if (rt.overlay_active("_ovl_lobby_task")) {
        const std::uint32_t control = m.load32(at.farm_control);
        if (!m.contains(control, at.control_busy + 2)) return state;
        if (object_word(m, at.kitchen, at.kitchen_mode) == kKitchenOrdering) return state; // the village's state stays free
        if (m.load32(control) == 0 && m.load16(control + at.control_busy) == 0) state.now = host::when::kVillage;
    }
    return state;
}

} // namespace mhf::shared
