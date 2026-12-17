#pragma once

// Monster Hunter 4 Ultimate's quest HUD as the PC sees it (docs/15-mh4u-plan.md, M9): which touch panels the quest
// shows and where, so that the window can show the map and the target camera beside the top screen without the whole
// touch screen, and the kick and the target camera, which only the touch screen has, on keys.
//
// Everything here reads or writes a few bytes of the title's memory between two frames; no code of the title is changed.
// Addresses are per release (addresses.hpp). The structures were read in the European 1.0's code and checked in its
// memory during quests (the sandship's deck, the Ancestral Steppe):
//   - hud+0x2a8 is the state of a machine of thirteen: 2 runs the panels, 3 and 4 the quest menu, 9 to 12 the two
//     ways a quest ends. hud+0x2a9 is the panels' own: 1 the small ones, 2 one opened to the whole screen, 3 back.
//   - panels+0x7a holds the kind of panel in each of the six slots, 16 bits each, one of eighteen; a table of the
//     game's gives each kind's shape. Kind 6, two slots high, is the map; 13, one slot, the target camera, which draws
//     the two monsters' marks that hud+0x274 and +0x275 turn on; 14 the kick, which sets bit 0 of the pad's +0x3f0.
//   - panels+0x58 counts the panels' updates: the game divides it to blink their pictures.
//   - hud+0x27e asks the target camera to change: read where a tap on its panel is, set by the game itself for a
//     button of the pad in a quest, and cleared at the end of each of the HUD's updates.

#include "addresses.hpp"
#include "guest_memory.hpp"

#include <array>
#include <cstdint>

namespace mhf::mh4u {

// The six slots of the quest's touch panels: two columns of three, under the touch screen's 36-pixel bar. A slot is
// 160 x 68 pixels; the map takes two slots, one over the other.
struct PanelRect {
    int x{}, y{}, width{}, height{};
};

inline PanelRect slot_rect(int slot, int slots_high) {
    return {160 * (slot / 3), 36 + 68 * (slot % 3), 160, 68 * slots_high};
}

class QuestHud {
public:
    // What the window should show of the touch screen this frame.
    enum class Show {
        Normal,  // whatever the layout shows: not in a quest, or the HUD has not been seen yet
        Panels,  // the quest's small panels: the map and the target camera alone will do
        Whole,   // the quest menu or a big panel: the whole touch screen, wherever the layout can put it
        None,    // a cutscene in a quest, whose touch screen is black: the top screen alone
    };

    struct State {
        Show show = Show::Normal;
        bool has_map{};
        PanelRect map{};
        bool has_target{};
        PanelRect target{};
        // What it was read from, for MHF_QUEST_HUD_TRACE: the HUD's and the panels' states, the game's mode (1 in a
        // quest), a cutscene playing, frames without a panel update.
        std::uint8_t hud_state{}, panel_state{}, game_mode{};
        bool cutscene{};
        std::uint32_t still{};
    };

    explicit QuestHud(const Addresses& at) : at_(at) {}

    // Reads the HUD once a frame. Never throws: memory the title has not set up yet reads as "not in a quest".
    State update(const ctr::GuestMemory& memory) {
        State s;
        std::uint8_t hud_state = 0;
        std::uint8_t panel_state = 0;
        std::uint8_t game_mode = 0;
        bool cutscene = false;
        try {
            hud_state = memory.read8(at_.hud + 0x2a8);
            panel_state = memory.read8(at_.hud + 0x2a9);
            const std::uint32_t counter = memory.read32(at_.panels + 0x58);
            // The panels count their updates: still for a few frames means a change of area, someone talking, a
            // cutscene, or no quest.
            if (counter != last_counter_) {
                last_counter_ = counter;
                still_ = 0;
            } else if (still_ < 100000) {
                ++still_;
            }
            const std::uint32_t control = memory.read32(at_.game_control);
            game_mode = control != 0 ? memory.read8(control + 0x2b) : 0;
            // A cutscene films the top screen with a camera of its own instead of the hunt's.
            const std::uint32_t camera = memory.read32(at_.camera);
            cutscene = camera != 0 && memory.read32(camera + kViewport0Camera) != memory.read32(camera + kPlayCamera);
            s = read(memory, hud_state, panel_state, game_mode == kQuestMode, cutscene);
        } catch (const ctr::GuestFault&) {
            s = {};
        }
        s.hud_state = hud_state;
        s.panel_state = panel_state;
        s.game_mode = game_mode;
        s.cutscene = cutscene;
        s.still = still_;
        return s;
    }

private:
    State read(const ctr::GuestMemory& memory, std::uint8_t hud_state, std::uint8_t panel_state, bool in_quest, bool cutscene) {
        const bool alive = still_ < kStillFrames;
        // The end of a quest (HUD states 9 to 12, read in the code and not seen in a run yet): the touch screen's kick
        // button reads Skip, cutscene or not, so the whole touch screen shows for the mouse to tap it.
        if (in_quest && hud_state >= 9 && hud_state <= 12) {
            State s = last_;
            s.show = Show::Whole;
            return s;
        }
        if (in_quest && cutscene) {
            State s = last_;
            s.show = Show::None; // and what was shown before comes back after it
            return s;
        }
        if (!alive) {
            // In a quest the panels stand still while someone talks or the area changes, the touch screen showing them
            // all the while: keep them. Elsewhere (a mode this does not know), keep them for 5 s.
            if (in_quest) return last_;
            const State s = still_ < kForgetFrames ? last_ : State{};
            if (still_ >= kForgetFrames) last_ = {};
            return s;
        }
        State s;
        if (hud_state == 3 || hud_state == 4 || panel_state == 2) {
            s.show = Show::Whole;
        } else if (hud_state == 2 && panel_state <= 1) {
            s.show = Show::Panels;
            std::array<std::uint16_t, 6> types{};
            for (int i = 0; i < 6; ++i) types[i] = memory.read16(at_.panels + 0x7a + 2 * i);
            for (int slot = 0; slot < 6; ++slot) {
                if (types[slot] == kMapType && !s.has_map) {
                    s.has_map = true;
                    s.map = slot_rect(slot, 2);
                } else if (types[slot] == kTargetType && !s.has_target) {
                    s.has_target = true;
                    s.target = slot_rect(slot, 1);
                }
            }
        } else {
            s = last_;
        }
        last_ = s;
        return s;
    }

public:
    // Asks for a kick: the action bit no button gives, which the pad mixes in at its next update. Call it every frame
    // the key is held.
    static void kick(ctr::GuestMemory& memory, const Addresses& at) {
        try {
            const std::uint32_t pad = memory.read32(at.pad);
            if (pad == 0) return;
            memory.write32(pad + 0x3f0, memory.read32(pad + 0x3f0) | 1u);
        } catch (const ctr::GuestFault&) {
        }
    }

    // Asks the target camera to change, as a tap on its panel does: on and off with one large monster, the first,
    // the second and off with two. Call it once per press. The HUD reads the request at its next update.
    static void target(ctr::GuestMemory& memory, const Addresses& at) {
        try {
            memory.write8(at.hud + 0x27e, 1);
        } catch (const ctr::GuestFault&) {
        }
    }

private:
    static constexpr std::uint8_t kQuestMode = 1;                    // sGameControl's mode (+0x2b) in a quest; 2 in the village
    static constexpr std::uint32_t kViewport0Camera = 0x18 + 0x04;   // the top screen's sCamera::Viewport's camera
    static constexpr std::uint32_t kPlayCamera = 0xe0c;              // the hunt's camera, which the game puts there
    static constexpr std::uint16_t kMapType = 6;
    static constexpr std::uint16_t kTargetType = 13;
    static constexpr std::uint32_t kStillFrames = 4;    // the panels missed this many updates: they are not running
    static constexpr std::uint32_t kForgetFrames = 300; // and after this many (5 s) outside a known quest, it is over

    Addresses at_;
    std::uint32_t last_counter_{};
    std::uint32_t still_{kForgetFrames};
    State last_{};
};

// The renderer's settings word, which the game reads every frame. sLtRender registers each bit as a property with its
// name: mULCDEnableEdit 0x40, mDitherDisplay0 0x100000, mDitherDisplay1 0x200000. Without the dither bits the game draws
// no dither pattern, which a picture drawn larger than the console's shows as a grid; without the stereo bit it draws the
// top screen once instead of once per eye.
struct RenderSettings {
    bool dither = false;
    bool stereo = false;
    std::uint32_t also_clear = 0; // more bits to clear, for developers (MHF_RENDER_CLEAR)

    void apply(ctr::GuestMemory& memory, const Addresses& at) const {
        const std::uint32_t clear = (dither ? 0 : kDither) | (stereo ? 0 : kStereo) | also_clear;
        if (clear == 0) return;
        try {
            const std::uint32_t render = memory.read32(at.render);
            if (render == 0) return;
            const std::uint32_t flags = memory.read32(render + kFlags);
            if ((flags & clear) != 0) memory.write32(render + kFlags, flags & ~clear);
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kFlags = 0x6ba8;
    static constexpr std::uint32_t kDither = 0x300000;
    static constexpr std::uint32_t kStereo = 0x40;
};

} // namespace mhf::mh4u
