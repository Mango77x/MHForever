#pragma once

// Monster Hunter 4 Ultimate's quest HUD as the PC sees it (docs/15-mh4u-plan.md, M9): which touch panels the quest
// shows and where, so that the window can show the map and the target camera beside the top screen without the whole
// touch screen, and the kick and the target camera, which only the touch screen has, on keys.
//
// Everything here reads or writes a few bytes of the title's memory between two frames; no code of the title is changed.
// Addresses are the European 1.0's (CTR-P-BFGP), the same in the North American 1.0 (addresses.hpp). The structures were described by MH4UltimateDC (GPL-3.0, research
// notes for USA 1.3.0, docs/research/second-screen.md), whose objects sit 8 bytes further on: read again and checked on
// the European 1.0 in a run of the sandship's deck (the pad's touch block follows the mouse; the HUD's panel types
// match the touch screen's picture).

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
    };

    struct State {
        Show show = Show::Normal;
        bool has_map{};
        PanelRect map{};
        bool has_target{};
        PanelRect target{};
        // What it was read from, for MHF_QUEST_HUD_TRACE: the HUD's and the panels' states, frames without a panel update.
        std::uint8_t hud_state{}, panel_state{};
        std::uint32_t still{};
    };

    // Reads the HUD once a frame. Never throws: memory the title has not set up yet reads as "not in a quest".
    State update(const ctr::GuestMemory& memory) {
        State s = read(memory);
        s.hud_state = raw_hud_;
        s.panel_state = raw_panel_;
        s.still = still_;
        return s;
    }

private:
    State read(const ctr::GuestMemory& memory) {
        State s;
        try {
            const std::uint8_t hud_state = memory.read8(kHud + 0x2a8);
            const std::uint8_t panel_state = memory.read8(kHud + 0x2a9);
            const std::uint32_t counter = memory.read32(kPanels + 0x58);
            // The panels count their updates: still for a few frames means no quest (or a change of area, a cutscene).
            if (counter != last_counter_) {
                last_counter_ = counter;
                still_ = 0;
            } else if (still_ < 100000) {
                ++still_;
            }
            const bool alive = still_ < kStillFrames;
            raw_hud_ = hud_state;
            raw_panel_ = panel_state;
            if (!alive) {
                // A change of area or a talk stops the panels for a moment; keep what was shown until it lasts.
                s = still_ < kForgetFrames ? last_ : State{};
                if (still_ >= kForgetFrames) last_ = {};
                return s;
            }
            if (hud_state == 3 || hud_state == 4 || panel_state == 2) {
                s.show = Show::Whole;
            } else if (hud_state == 2 && panel_state <= 1) {
                s.show = Show::Panels;
                std::array<std::uint16_t, 6> types{};
                for (int i = 0; i < 6; ++i) types[i] = memory.read16(kPanels + 0x7a + 2 * i);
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
        } catch (const ctr::GuestFault&) {
            s = {};
        }
        return s;
    }

public:
    // Asks for a kick: the action bit no button gives, which the pad mixes in at its next update. Call it every frame
    // the key is held.
    static void kick(ctr::GuestMemory& memory) {
        try {
            const std::uint32_t pad = memory.read32(kPadPointer);
            if (pad == 0) return;
            memory.write32(pad + 0x3f0, memory.read32(pad + 0x3f0) | 1u);
        } catch (const ctr::GuestFault&) {
        }
    }

    // Asks the target camera to change, as a tap on its panel does: on and off with one large monster, the first,
    // the second and off with two. Call it once per press. The HUD reads the request at its next update.
    static void target(ctr::GuestMemory& memory) {
        try {
            memory.write8(kHud + 0x27e, 1);
        } catch (const ctr::GuestFault&) {
        }
    }

private:
    static constexpr std::uint32_t kPadPointer = 0x010572d8; // sMhPad's instance (USA 1.3.0: 0x010572e0)
    static constexpr std::uint32_t kHud = 0x01082604;        // the quest HUD (USA 1.3.0: 0x0108260c)
    static constexpr std::uint32_t kPanels = 0x01082ce4;     // its panel block: types per slot at +0x7a (USA 1.3.0: 0x01082cec)
    static constexpr std::uint16_t kMapType = 6;
    static constexpr std::uint16_t kTargetType = 13;
    static constexpr std::uint32_t kStillFrames = 4;    // the panels missed this many updates: they are not running
    static constexpr std::uint32_t kForgetFrames = 300; // and after this many (5 s), the quest is over

    std::uint32_t last_counter_{};
    std::uint32_t still_{kForgetFrames};
    State last_{};
    std::uint8_t raw_hud_{}, raw_panel_{};
};

// The renderer's settings word, which the game reads every frame (sLtRender's mDitherDisplay0/1, mULCDEnableEdit...;
// the community's "dither off" and "3D off" cheats write the same word). Without the dither bits the game draws no
// dither pattern, which a picture drawn larger than the console's shows as a grid; without the stereo bit it draws the
// top screen once instead of once per eye.
struct RenderSettings {
    bool dither = false;
    bool stereo = false;
    std::uint32_t also_clear = 0; // more bits to clear, for developers (MHF_RENDER_CLEAR)

    void apply(ctr::GuestMemory& memory) const {
        const std::uint32_t clear = (dither ? 0 : kDither) | (stereo ? 0 : kStereo) | also_clear;
        if (clear == 0) return;
        try {
            const std::uint32_t render = memory.read32(kRenderPointer);
            if (render == 0) return;
            const std::uint32_t flags = memory.read32(render + kFlags);
            if ((flags & clear) != 0) memory.write32(render + kFlags, flags & ~clear);
        } catch (const ctr::GuestFault&) {
        }
    }

    static constexpr std::uint32_t kRenderPointer = 0x010572c4; // sLtRender's instance (USA 1.3.0: 0x010572cc)
    static constexpr std::uint32_t kFlags = 0x6ba8;
    static constexpr std::uint32_t kDither = 0x300000;
    static constexpr std::uint32_t kStereo = 0x40;
};

} // namespace mhf::mh4u
