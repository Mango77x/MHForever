#pragma once

// RetroAchievements' notices over a PSP game in its window (docs/21-retroachievements.md), the same for every game: a
// progress indicator under the corner card, a card with a chime (as PPSSPP does) for the rest, and each card in the log.

#include "achievements/achievements.hpp"
#include "achievements/sounds.hpp"
#include "mhf/psp/achievements.hpp"
#include "psp_frontend.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace mhf::psp {

inline std::function<void(achievements::Notice)> achievement_window_notices(Frontend &frontend) {
    return [fe = &frontend, log = achievement_log_notices()](achievements::Notice n) {
        using Kind = achievements::Notice::Kind;
        if (n.kind == Kind::progress) {
            fe->set_indicator(Frontend::OverlayIndicator{std::move(n.detail), std::move(n.title), n.badge.size, std::move(n.badge.pixels)});
            return;
        }
        if (n.kind == Kind::progress_done) {
            fe->set_indicator(std::nullopt);
            return;
        }
        log(n);
        // Made once, shared by every play.
        static const auto unlock = std::make_shared<const std::vector<std::int16_t>>(achievements::unlock_sound());
        static const auto completion = std::make_shared<const std::vector<std::int16_t>>(achievements::completion_sound());
        if (n.kind == Kind::unlocked) fe->play_sound(unlock);
        if (n.kind == Kind::completed) fe->play_sound(completion);
        fe->post_notice({std::move(n.eyebrow), std::move(n.title), std::move(n.detail), n.badge.size, std::move(n.badge.pixels), n.seconds});
    };
}

} // namespace mhf::psp
