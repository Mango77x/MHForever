#include "action_state.hpp"

#include "../../shared/hunter_memory.hpp"
#include "mhp3_region_data.hpp"

namespace mhf::mhp3 {
namespace {

namespace region = psp::generated::mhp3_region_data;

constexpr std::uint32_t kGameSysMenu = 0x0E;
constexpr shared::PlayerSlots kPlayerSlots{.player_id = 0x26, .players = 0x08};
constexpr std::uint32_t kPlayerFlags = 0x27C;
constexpr std::uint8_t kWeaponOut = 0x08;
constexpr int kFirstWeaponType = 5, kWeaponClasses = 13; // of the game's kinds of equipment
constexpr std::uint32_t kQuestMenuOpen = 0x04, kQuestBoxOpen = 0x18;
constexpr std::uint32_t kVillageScreen = 0x00, kVillageTalk = 0x14; // u32 each: 0 while the hunter can walk and act
constexpr std::uint32_t kQuestRules = 0x10, kRulesStage = 0x20; // pointer; u32
constexpr std::uint32_t kUnderWay = 1;                          // 3 is the time left after the quest is done, 4 its results
constexpr std::uint32_t kLoadedArea = 0x3034;                   // pointer

// The results set none of the game's menu flags: the quest is over and no area is loaded. Between two areas none is either,
// but that is no menu: it would end what the player has switched on (ActionMapper::release).
bool results_open(const psprecomp::GuestMemory &m) {
    if (!region::mh_quest || !region::mh_area_owner || !m.contains(m.load32(*region::mh_area_owner), kLoadedArea + 4)) return false;
    const std::uint32_t rules = shared::object_word(m, *region::mh_quest, kQuestRules);
    if (!m.contains(rules, kRulesStage + 4) || m.load32(rules + kRulesStage) <= kUnderWay) return false;
    return shared::object_word(m, *region::mh_area_owner, kLoadedArea) == 0;
}

} // namespace

host::ActionState action_state(psp::Runtime &rt) {
    host::ActionState state;
    if (!region::mh_game_sys || !region::mh_player_manager || !region::mh_quest_menu || !region::mh_village_control || !region::mh_player_weapon_type) return state;
    const std::uint32_t weapon_type = *region::mh_player_weapon_type;
    const auto &m = rt.memory();
    const std::uint32_t sys = m.load32(*region::mh_game_sys), manager = m.load32(*region::mh_player_manager);
    const std::uint32_t player = shared::local_player(m, sys, manager, kPlayerSlots, weapon_type + 1);
    if (player == 0) return state;
    const int weapon = m.load8(player + weapon_type) - kFirstWeaponType;
    if (weapon >= 0 && weapon < kWeaponClasses) state.weapon = weapon;
    if (m.load8(sys + kGameSysMenu) != 0) return state;
    if (rt.overlay_active("_ovl_game_task")) {
        const std::uint32_t menu = m.load32(*region::mh_quest_menu);
        if (!m.contains(menu, kQuestBoxOpen + 1) || m.load8(menu + kQuestMenuOpen) != 0 || m.load8(menu + kQuestBoxOpen) != 0) return state;
        if (results_open(m)) return state;
        state.now = (m.load8(player + kPlayerFlags) & kWeaponOut) != 0 ? host::when::kDrawn : host::when::kSheathed;
    } else if (rt.overlay_active("_ovl_lobby_task")) {
        const std::uint32_t control = m.load32(*region::mh_village_control);
        if (!m.contains(control, kVillageTalk + 4)) return state;
        if (m.load32(control + kVillageScreen) == 0 && m.load32(control + kVillageTalk) == 0) state.now = host::when::kVillage;
    }
    return state;
}

} // namespace mhf::mhp3
