#include "action_state.hpp"

#include "mhp3_region_data.hpp"

namespace mhf::mhp3 {
namespace {

namespace region = psp::generated::mhp3_region_data;

constexpr std::uint32_t kGameSysMenu = 0x0E, kGameSysPlayerId = 0x26;
constexpr std::uint32_t kPlayers = 0x08, kPlayerSlots = 6; // PlayerManager
constexpr std::uint32_t kPlayerFlags = 0x27C;
constexpr std::uint8_t kWeaponOut = 0x08;
constexpr int kFirstWeaponType = 5, kWeaponClasses = 13; // of the game's kinds of equipment
constexpr std::uint32_t kQuestMenuOpen = 0x04, kQuestBoxOpen = 0x18;
constexpr std::uint32_t kVillageScreen = 0x00, kVillageTalk = 0x14; // u32 each: 0 while the hunter can walk and act

} // namespace

host::ActionState action_state(psp::Runtime &rt) {
    host::ActionState state;
    if (!region::mh_game_sys || !region::mh_player_manager || !region::mh_quest_menu || !region::mh_village_control || !region::mh_player_weapon_type) return state;
    const std::uint32_t weapon_type = *region::mh_player_weapon_type;
    const auto &m = rt.memory();
    const std::uint32_t sys = m.load32(*region::mh_game_sys), manager = m.load32(*region::mh_player_manager);
    if (!m.contains(sys, kGameSysPlayerId + 1) || !m.contains(manager, kPlayers + kPlayerSlots * 4)) return state;
    const std::uint32_t slot = m.load8(sys + kGameSysPlayerId);
    if (slot >= kPlayerSlots) return state;
    const std::uint32_t player = m.load32(manager + kPlayers + slot * 4);
    if (!m.contains(player, weapon_type + 1)) return state;
    const int weapon = m.load8(player + weapon_type) - kFirstWeaponType;
    if (weapon >= 0 && weapon < kWeaponClasses) state.weapon = weapon;
    if (m.load8(sys + kGameSysMenu) != 0) return state;
    if (rt.overlay_active("_ovl_game_task")) {
        const std::uint32_t menu = m.load32(*region::mh_quest_menu);
        if (!m.contains(menu, kQuestBoxOpen + 1) || m.load8(menu + kQuestMenuOpen) != 0 || m.load8(menu + kQuestBoxOpen) != 0) return state;
        state.now = (m.load8(player + kPlayerFlags) & kWeaponOut) != 0 ? host::when::kDrawn : host::when::kSheathed;
    } else if (rt.overlay_active("_ovl_lobby_task")) {
        const std::uint32_t control = m.load32(*region::mh_village_control);
        if (!m.contains(control, kVillageTalk + 4)) return state;
        if (m.load32(control + kVillageScreen) == 0 && m.load32(control + kVillageTalk) == 0) state.now = host::when::kVillage;
    }
    return state;
}

} // namespace mhf::mhp3
