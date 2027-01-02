// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "display.hpp"
#include "psp_frontend.hpp"

namespace mhf::psp::damage_display {
template<class Hud>
std::vector<psp::Frontend::GameOption> options_for(Hud &hud) {
    std::vector<psp::Frontend::GameOption> rows;
    rows.push_back({"damageNumbers", "Damage numbers", "Show damage per hit in solo and online quests.",
        false, hud.enabled ? 1 : 0, 0, 1, 1, "", [&hud](int v) { hud.clear(); hud.enabled = v != 0; }});
    rows.push_back({"damageOnlyMine", "Only my damage",
        "Hide Felyne hits, other hunters' hits and hits with no confirmed source.",
        false, hud.tuning.only_mine, 0, 1, 1, "damageNumbers", [&hud](int v) { hud.adjust(&Tuning::only_mine, v); }});
    rows.push_back({"damageStyle", "Number style", "",
        true, hud.tuning.style, 0, 1, 1, "damageNumbers", [&hud](int v) { hud.adjust(&Tuning::style, v); },
        {{Tuning::classic_mode, "Classic"}, {Tuning::modern, "Modern"}}});
    const auto slider = [&](const char *key, const char *label, const char *detail,
                            int Tuning::*member, int lo, int hi, int step, const char *unit = "%") {
        rows.push_back({key, label, detail, true, hud.tuning.*member, lo, hi, step, "damageNumbers",
                                  [&hud, member](int v) { hud.adjust(member, v); }});
        rows.back().unit = unit;
    };
    slider("damageSize", "Number size", "Scale both styles.",
           &Tuning::size, Tuning::min_size, Tuning::max_size, Tuning::size_step);
    slider("damageDuration", "Duration", "How long each hit stays visible.",
           &Tuning::duration_ms, 400, 2000, 100, " ms");
    slider("damageSpread", "Spread", "Separate nearby hits. At 0 they can overlap.",
           &Tuning::spread, 0, 200, 10);
    return rows;
}
} // namespace mhf::psp::damage_display
