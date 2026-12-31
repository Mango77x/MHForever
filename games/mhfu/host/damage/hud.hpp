// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "poison.hpp"
#include "numbers.hpp"
#include "online.hpp"
#include "mhf/psp/runtime.hpp"
#include "damage_display/options.hpp"

namespace mhf::mhfu::damage {
namespace map = psp::generated::mhfu_region_data;

// All reads and menu changes run on the game thread. Publish immutable sprites
// to the overlay worker, keeping the normal 50 ms cadence of gathering hints.
class Hud : public Numbers {
    PoisonWrite poison_;
    HitCall call_;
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

    void clear() {
        poison_.clear();
        Numbers::clear();
    }
    void adjust(int Tuning::*member, int value) {
        poison_.clear();
        Numbers::adjust(member, value);
    }
    void poison(psp::Runtime &rt, const psp::Context &c, std::uint32_t actor, bool before) {
        if (!enabled || tuning.only_mine || !visible(rt)) {
            poison_.clear();
            return;
        }
        if (before) poison_.begin(rt.memory(), c, actor, rt.now_us());
        else if (auto hit = poison_.finish(rt.memory(), c, actor, rt.now_us())) submit(*hit);
    }
    void track_poison(const Memory &m) {
        follow_poison([&](std::uint32_t actor, unsigned kind) { return PoisonWrite::locate(m, actor, kind); });
    }

    // Before and after the game works out the damage of a hit in game_sub.ovl.
    void online_open(psp::Runtime &rt, psp::Context &c) {
        if (enabled && calculated && visible(rt)) call_.open(rt.memory(), c);
        else call_.clear();
    }
    void online_take(psp::Runtime &rt, psp::Context &c) {
        const auto &m = rt.memory();
        show(m, call_.take(m, c, filtered_hunter(m)), call_.point(c), rt.now_us());
    }

    void contact(psp::Runtime &rt, const psp::Context &ctx) {
        if (!enabled || ctx.gpr[31] != hit_return) return;
        // The flag check has unrelated callers. Attribute only the combat call
        // while its corresponding overlay occupies the caller's address.
        const auto *sub = rt.active_overlay_at(hit_return - 8u);
        if (sub && sub->name && std::string_view(sub->name) == "mhfu_ovl_game_sub")
            computed(rt.memory(), ctx, rt.now_us(), call_.point(ctx));
    }

    void set_hints(std::string text, std::vector<Sprite> sprites) {
        hint_ = std::move(text);
        icons_ = std::move(sprites);
    }

    void refresh(psp::Frontend &frontend, psp::Runtime &rt, Clock now) {
        auto sprites = icons_;
        if (mapped() && enabled && !frontend.game_input_blocked() && visible(rt)) {
            track_poison(rt.memory());
            append(sprites, rt.memory(), now, *map::mh_damage_camera, frontend.game_aspect(), rt.options().font_directory);
        } else {
            clear();
        }
        frontend.set_game_hint(hint_, std::move(sprites));
    }

    auto options() {
        auto rows = psp::damage_display::options_for(*this);
        rows.push_back({"damageCalculated", "Use the game's damage calculation (experimental)",
            "Show what the game works out for each hit. Online, also on monsters that another player's game runs.",
            false, calculated ? 1 : 0, 0, 1, 1, "damageNumbers", [this](int v) { calculate(v != 0); }});
        return rows;
    }
};

// The PSP runtime takes plain function pointers. Bind the host's HUD once
// and check the setting at each call so the player can toggle it mid-quest.
template<Hud &hud, unsigned reg = map::mh_damage_poison_reg.value_or(0)>
void register_hooks(psp::Runtime &rt) {
    if constexpr ((reg >= 2 && reg <= 25) || reg == 30) {
        rt.register_hook("mh_poison_before", [](psp::Runtime &runtime, psp::Context &ctx) {
            hud.poison(runtime, ctx, ctx.gpr[reg], true);
        });
        rt.register_hook("mh_poison_after", [](psp::Runtime &runtime, psp::Context &ctx) {
            hud.poison(runtime, ctx, ctx.gpr[reg], false);
        });
    }
    rt.register_hook("mh_damage_contact", [](psp::Runtime &runtime, psp::Context &ctx) {
        hud.contact(runtime, ctx);
    });
    rt.register_hook("mh_damage_online_open", [](psp::Runtime &runtime, psp::Context &ctx) {
        hud.online_open(runtime, ctx);
    });
    rt.register_hook("mh_damage_online_take", [](psp::Runtime &runtime, psp::Context &ctx) {
        hud.online_take(runtime, ctx);
    });
    rt.register_hook("mh_damage_write", [](psp::Runtime &runtime, psp::Context &ctx) {
        if (hud.enabled) hud.capture(runtime.memory(), ctx, runtime.now_us());
    });
}
} // namespace mhf::mhfu::damage
