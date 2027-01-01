#pragma once

// What the hunter is doing in Monster Hunter 3 Ultimate for Wii U, for the advanced controls (core/host/actions.hpp): the
// counterpart of the 3DS version's (games/mh3u/quest_hud.hpp). It reads a few bytes of the game's memory and changes none.
//
// The structures were found by the names the engine registers its classes with. They stand at the same addresses in the
// European and the American copy, and were checked in both, in Moga Village, the Moga Woods and a quest:
//   - sPlayer+0x40 is the player's hunter (uPlayer): +0xe98 is set while the weapon is out, in the middle of a roll too, and
//     +0xe42 is the kind of weapon, in the 3DS version's numbers.
//   - sID holds the parts of the interface there are now: +0x44 the hunt's (sID::IDCockpit), +0x4c the village's
//     (sID::IDLobby), and +0x3c those of both, whose +0xb8 is uIDCommonHunterNote. The elements are a list (+0x14 the next),
//     and the one after it is uIDPanelHunter, the GamePad's panels.
//   - uIDPanelHunter+0x56c is 0x0101 while the panels take touches, which is while the hunter is the player's: not in a
//     menu, a talk or the supply box. (The picture that loads the village from the title counts as the village; the game
//     takes no button then.)
//   - sMenu+0x52 is the question over the game, as the one at the gate to the Moga Woods, which leaves the panels as they
//     are; +0x4c is set while the start menu is open.
//   - sGameCamera+0x34 is the game's camera and sCamera+0x54 the one the television shows: another one in a cutscene.

#include "../mh3u/weapons.hpp"
#include "host/actions.hpp"

#include <cstdint>

namespace mhf::mh3u_wiiu {

// `read32` and `read8` give what is at an address of the game's.
template <typename Read32, typename Read8>
host::ActionState action_state(const Read32& read32, const Read8& read8) {
    constexpr std::uint32_t kInterface = 0x1024bbf4, kPlayers = 0x1024bd10, kCameras = 0x1024b994, kScreens = 0x102eb428, kMenus = 0x1024bcc8;
    constexpr std::uint32_t kPanels = 0x1007cb4c; // uIDPanelHunter's table of functions
    // Only what can be an object: the game frees some of these between two places.
    const auto object = [&](std::uint32_t at) -> std::uint32_t {
        const std::uint32_t to = read32(at);
        return to >= 0x10000000 && to < 0x4fff0000 && (to & 3) == 0 ? to : 0;
    };
    host::ActionState state;
    const std::uint32_t players = object(kPlayers), interface = object(kInterface);
    const std::uint32_t hunter = players != 0 ? object(players + 0x40) : 0;
    if (hunter == 0 || interface == 0) return state;
    if (const int weapon = mh3u::weapon_of(read8(hunter + 0xe42)); weapon >= 0) state.weapon = weapon;

    const std::uint32_t cameras = object(kCameras), screens = object(kScreens);
    if (cameras == 0 || screens == 0 || read32(screens + 0x54) != read32(cameras + 0x34)) return state;
    if (const std::uint32_t menus = object(kMenus); menus == 0 || read8(menus + 0x4c) != 0 || read8(menus + 0x52) != 0) return state;
    const std::uint32_t both = object(interface + 0x3c);
    std::uint32_t panels = both != 0 ? object(both + 0xb8) : 0;
    for (int i = 0; i < 16 && panels != 0 && read32(panels) != kPanels; ++i) panels = object(panels + 0x14);
    if (panels == 0 || read32(panels) != kPanels || read8(panels + 0x56c) != 1 || read8(panels + 0x56d) != 1) return state;

    if (object(interface + 0x44) != 0) state.now = read8(hunter + 0xe98) != 0 ? host::when::kDrawn : host::when::kSheathed;
    else if (object(interface + 0x4c) != 0) state.now = host::when::kVillage;
    return state;
}

} // namespace mhf::mh3u_wiiu
