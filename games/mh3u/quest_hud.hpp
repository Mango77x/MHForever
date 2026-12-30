#pragma once

// Monster Hunter 3 Ultimate's hunt as the PC sees it, the counterpart of games/mh4u/quest_hud.hpp and action_state.hpp:
// which touch panels a hunt shows and where, what the hunter is doing, and the kick and the target camera, which only the
// touch screen has, on keys. It reads a few bytes of the title's memory between two frames; no code of the title is changed.
//
// The structures were found by the names the engine registers its classes with, and checked in the European cartridge's
// memory in Moga Village and the Moga Woods:
//   - sID holds the parts of the interface there are now: +0x34 the hunt's (sID::IDCockpit), +0x3c the village's
//     (sID::IDLobby), +0x38 the touch panels' (sID::IDCustom), whose +0x82 is 3 while the hunter is the player's and
//     whose +0x18 is the first object of the panels, uIDPanelHunter. The objects of the interface are a list (+0xc the
//     next), and the one with the panels, uIDPanelModule, comes a few after it.
//   - uIDPanelModule has six panels (cIDPanelBody) at +0x460, 0x90 bytes each: +0x51 the kind of each, +0x58 and +0x5c
//     where it stands on the touch screen. The kinds are 4 Ultimate's: 6 is the map, two slots high, and 13 the target
//     camera. The module's +0x2b0 is the panel opened to the whole screen, 0xffff none.
//   - sPlayer+0x20 is the player's hunter (uPlayer): +0xdb8 is set while the weapon is out, in the middle of a roll too
//     (+0x147c is as well, but never for a bowgun), and +0x233b is the kind of weapon.
//   - the top right corner of the touch screen, in the bar over the panels, is the kick.
//   - sGame+0x271 is set while both screens show the loading picture. A hunt has its panels some 70 frames before that
//     ends, so what is under them until then is a piece of the picture.

#include "../mh4u/quest_hud.hpp"
#include "../mh4u/action_state.hpp"
#include "addresses.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <utility>

namespace mhf::mh3u {

class QuestHud {
public:
    using Show = mh4u::QuestHud::Show;
    using State = mh4u::QuestHud::State;

    // Reads the HUD once a frame. Never throws: memory the title has not set up yet reads as "not in a hunt".
    State update(const ctr::GuestMemory& memory) {
        State s;
        try {
            s = read(memory);
        } catch (const ctr::GuestFault&) {
            s = {};
        }
        if (s.game_mode != kHunt) {
            last_ = {};
        } else if (s.show == Show::Panels) {
            last_ = s;
        } else if (s.show != Show::Normal) {
            s.has_map = last_.has_map;
            s.map = last_.map;
            s.has_target = last_.has_target;
            s.target = last_.target;
        }
        return s;
    }

    // What the hunter is doing, for the advanced controls (core/host/actions.hpp).
    static host::ActionState action_state(const ctr::GuestMemory& memory, const State& quest) {
        host::ActionState state;
        try {
            const std::uint32_t players = memory.read32(kPlayers);
            const std::uint32_t hunter = players != 0 ? memory.read32(players + 0x20) : 0;
            if (hunter == 0) return state;
            if (const int weapon = weapon_of(memory.read8(hunter + 0x233b)); weapon >= 0) state.weapon = weapon;
            if (quest.hud_state != kFree || quest.cutscene) return state;
            if (quest.game_mode == kVillage) state.now = host::when::kVillage;
            if (quest.game_mode == kHunt && quest.show == Show::Panels) {
                state.now = memory.read8(hunter + 0xdb8) != 0 ? host::when::kDrawn : host::when::kSheathed;
            }
        } catch (const ctr::GuestFault&) {
            state.now = host::when::kMenu;
        }
        return state;
    }

    // Where on the touch screen a tap kicks, or changes the target camera, if it can be asked for now.
    static std::optional<std::pair<int, int>> kick_at(const State& quest) {
        if (quest.game_mode != kHunt || quest.show != Show::Panels) return std::nullopt;
        return std::pair{305, 18};
    }
    static std::optional<std::pair<int, int>> target_at(const State& quest) {
        if (quest.game_mode != kHunt || quest.show != Show::Panels || !quest.has_target) return std::nullopt;
        return std::pair{quest.target.x + quest.target.width / 2, quest.target.y + quest.target.height / 2};
    }

private:
    static constexpr std::uint32_t kInterface = 0x00c406a0; // sID's instance
    static constexpr std::uint32_t kPlayers = 0x00c40738;   // sPlayer's
    static constexpr std::uint32_t kCameras = 0x00c3b9cc;   // sGameCamera's: +0x14 is the hunt's camera
    static constexpr std::uint32_t kScreens = 0x00ca8914;   // sCamera's: +0x2c is the camera the top screen shows
    static constexpr std::uint32_t kGame = 0x00c3b978;      // sGame's
    static constexpr std::uint32_t kPanels = 0x00b56ccc;    // uIDPanelModule's table of functions
    static constexpr std::uint8_t kHunt = 1, kVillage = 2;  // State::game_mode, as 4 Ultimate's
    static constexpr std::uint8_t kFree = 3;

    static State read(const ctr::GuestMemory& memory) {
        State s;
        const std::uint32_t interface = memory.read32(kInterface);
        if (interface == 0) return s;
        const bool hunt = memory.read32(interface + 0x34) != 0;
        s.game_mode = hunt ? kHunt : memory.read32(interface + 0x3c) != 0 ? kVillage : 0;
        const std::uint32_t custom = memory.read32(interface + 0x38);
        if (s.game_mode == 0 || custom == 0) return s;
        s.hud_state = memory.read8(custom + 0x82);
        const std::uint32_t cameras = memory.read32(kCameras);
        const std::uint32_t screens = memory.read32(kScreens);
        s.cutscene = cameras != 0 && screens != 0 && memory.read32(screens + 0x2c) != memory.read32(cameras + 0x14);
        if (!hunt) return s;
        if (const std::uint32_t game = memory.read32(kGame); game != 0 && memory.read8(game + 0x271) != 0) return s; // loading
        if (s.cutscene) {
            s.show = Show::None;
            return s;
        }
        std::uint32_t panels = memory.read32(custom + 0x18);
        for (int i = 0; i < 16 && panels != 0 && memory.read32(panels) != kPanels; ++i) panels = memory.read32(panels + 0xc);
        if (panels == 0 || memory.read32(panels) != kPanels) return s;
        const bool opened = memory.read16(panels + 0x2b0) != 0xffff;
        s.panel_state = opened ? 2 : 1;
        if (opened || s.hud_state != kFree) {
            s.show = Show::Whole;
            return s;
        }
        s.show = Show::Panels;
        for (std::uint32_t i = 0; i < 6; ++i) {
            const std::uint32_t body = panels + 0x460 + 0x90 * i;
            const std::uint8_t kind = memory.read8(body + 0x51);
            if (kind != kMap && kind != kTarget) continue;
            const float x = std::bit_cast<float>(memory.read32(body + 0x58)), y = std::bit_cast<float>(memory.read32(body + 0x5c));
            if (!(x >= 0 && x < 320 && y >= 36 && y < 240)) continue;
            const int slot = (x >= 100 ? 3 : 0) + static_cast<int>(y - 36) / 68;
            if (kind == kMap) {
                s.has_map = true;
                s.map = mh4u::slot_rect(slot, 2);
            } else {
                s.has_target = true;
                s.target = mh4u::slot_rect(slot, 1);
            }
        }
        return s;
    }

    static constexpr std::uint8_t kMap = 6, kTarget = 13;

    // The game's kinds in 4 Ultimate's order, which the advanced controls have: great sword, sword and shield, hammer,
    // lance, heavy bowgun, light bowgun, long sword, switch axe, gunlance, bow, dual blades, hunting horn. The game has a
    // medium bowgun between its two others.
    static int weapon_of(std::uint8_t kind) {
        constexpr std::array<int, 13> kWeapons{0, 1, 2, 3, 4, 4, 5, 6, 7, 8, 9, 10, 11};
        return kind < kWeapons.size() ? kWeapons[kind] : -1;
    }

    State last_{};
};

} // namespace mhf::mh3u
