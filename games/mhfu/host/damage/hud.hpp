// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "numbers.hpp"
#include "mhf/psp/runtime.hpp"
#include "damage_display/options.hpp"

namespace mhf::mhfu::damage {
namespace map = psp::generated::mhfu_region_data;

// All reads and menu changes run on the game thread. Publish immutable sprites
// to the overlay worker, keeping the normal 50 ms cadence of gathering hints.
class Hud : public Numbers {
    std::string hint_;
    std::vector<Sprite> icons_;

    static bool visible(psp::Runtime &rt) {
        const auto *active = rt.active_overlay_at(*map::mh_gathering_probe);
        if (!active || !active->name || std::string_view(active->name) != "mhfu_ovl_game_task") return false;
        const auto &m = rt.memory();
        const auto sys = m.load32(*map::mh_game_sys);
        const auto hud = m.load32(*map::mh_cockpit);
        return m.contains(sys, 0x11) && !m.load8(sys + 0x10) &&
               (!m.contains(hud, 0x605) || (!m.load8(hud + 0x604) && !m.load8(hud + 0x52F)));
    }
public:
    static constexpr bool mapped() {
        return map::mh_damage_camera && hit_return && map::mh_gathering_probe &&
               map::mh_game_sys && map::mh_cockpit && map::mh_player_manager;
    }

    void contact(psp::Runtime &rt, const psp::Context &ctx) {
        if (!enabled || ctx.gpr[31] != hit_return) return;
        // The flag check has unrelated callers. Attribute only the combat call
        // while its corresponding overlay occupies the caller's address.
        const auto *sub = rt.active_overlay_at(hit_return - 8u);
        if (sub && sub->name && std::string_view(sub->name) == "mhfu_ovl_game_sub")
            computed(rt.memory(), ctx, rt.now_us());
    }

    void set_hints(std::string text, std::vector<Sprite> sprites) {
        hint_ = std::move(text);
        icons_ = std::move(sprites);
    }

    void refresh(psp::Frontend &frontend, psp::Runtime &rt, Clock now) {
        auto sprites = icons_;
        if (mapped() && enabled && !frontend.game_input_blocked() && visible(rt)) {
            append(sprites, rt.memory(), now, *map::mh_damage_camera, frontend.game_aspect(), rt.options().font_directory);
        } else {
            clear();
        }
        frontend.set_game_hint(hint_, std::move(sprites));
    }

    auto options() { return psp::damage_display::options_for(*this); }
};

// The PSP runtime takes plain function pointers. Bind the host's HUD once
// and check the setting at each call so the player can toggle it mid-quest.
template<Hud &hud>
void register_hooks(psp::Runtime &rt) {
    rt.register_hook("mh_damage_contact", [](psp::Runtime &runtime, psp::Context &ctx) {
        hud.contact(runtime, ctx);
    });
    rt.register_hook("mh_damage_write", [](psp::Runtime &runtime, psp::Context &ctx) {
        if (hud.enabled) hud.capture(runtime.memory(), ctx, runtime.now_us());
    });
}
} // namespace mhf::mhfu::damage
