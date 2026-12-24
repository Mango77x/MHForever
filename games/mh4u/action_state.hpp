#pragma once

// What the hunter is doing in Monster Hunter 4 Ultimate and 4G, for the advanced controls (core/host/actions.hpp). Read from
// a few bytes of the title's memory, as the quest HUD is (quest_hud.hpp); no code of the title is changed.
//   - sPlayer+0xa98 is the hunter of the player at this console, an object of a class of its weapon's (uWeapon00 to 14);
//     its +0x1531 is set while the weapon is out, also in the middle of a roll (+0xda0 is not).
//   - sGameControl+0xda starts the record of the weapon worn, by its kind of equipment: from 7 on the great sword, sword
//     and shield, hammer, lance, heavy bowgun, light bowgun, long sword, switch axe, gunlance, bow, dual blades, hunting
//     horn, insect glaive and charge blade. The game chooses the hunter's class by it (0xaf8de4 in the European 1.0), and
//     it stands in the village too.
//   - the village's touch screen is a list of buttons, 0x1150 past the quest HUD. Two bytes of the first say whether they
//     can be used: only while the hunter walks about, not in a menu nor talking.

#include "addresses.hpp"
#include "guest_memory.hpp"
#include "host/actions.hpp"
#include "quest_hud.hpp"

#include <cstdint>

namespace mhf::mh4u {

// The actions the pad has no button for, past its own twelve in ActionInfo::buttons.
inline constexpr std::uint32_t kActionKick = 1u << 16, kActionTarget = 1u << 17;

inline host::ActionState action_state(const ctr::GuestMemory& memory, const Addresses& at, const QuestHud::State& quest) {
    constexpr std::uint32_t kWeaponWorn = 0xda, kHunter = 0xa98, kWeaponOut = 0x1531, kVillageButtons = 0x1150;
    constexpr std::uint8_t kQuest = 1, kVillage = 2; // sGameControl's mode
    constexpr int kFirstKind = 7, kKinds = 14;
    constexpr std::uint32_t kStill = 6; // frames the quest's panels go without an update while someone talks
    host::ActionState state;
    try {
        const std::uint32_t control = memory.read32(at.game_control);
        if (control == 0) return state;
        const int weapon = memory.read8(control + kWeaponWorn) - kFirstKind;
        if (weapon >= 0 && weapon < kKinds) state.weapon = weapon;
        if (quest.game_mode == kVillage) {
            if (memory.read16(at.hud + kVillageButtons + 2) == 0x0101) state.now = host::when::kVillage;
        } else if (quest.game_mode == kQuest && quest.hud_state == 2 && quest.panel_state <= 1 && !quest.cutscene && quest.still < kStill) {
            const std::uint32_t player = memory.read32(at.player);
            const std::uint32_t hunter = player != 0 ? memory.read32(player + kHunter) : 0;
            if (hunter != 0) state.now = memory.read8(hunter + kWeaponOut) != 0 ? host::when::kDrawn : host::when::kSheathed;
        }
    } catch (const ctr::GuestFault&) {
        state.now = host::when::kMenu;
    }
    return state;
}

} // namespace mhf::mh4u
