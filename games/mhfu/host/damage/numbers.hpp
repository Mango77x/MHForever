// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "hit_grade.hpp"
#include "damage_display/display.hpp"

namespace mhf::mhfu::damage {
using psp::damage_display::Display;
using psp::damage_display::Tuning;
using psp::damage_display::Point;
using psp::damage_display::Hit;
using psp::damage_display::Sprite;
using psp::damage_display::point_at;
using psp::damage_display::Footprint;
using psp::damage_display::place;
using psp::damage_display::rise_motion;
using psp::damage_display::Pose;
using psp::damage_display::Offset;
namespace classic = psp::damage_display::classic;
namespace modern_spacing = psp::damage_display::modern_spacing;

// Where to draw a hit: the point given if it is near the monster, else its body.
inline std::optional<Point> anchor(const Memory &m, std::uint32_t actor, std::optional<Point> point) {
    const auto body = point_at(m, actor, 0x200u);
    if (point && *point == Point{}) point.reset();
    if (body && point) {
        float dist2 = 0.0f;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = (*body)[i] - (*point)[i];
            dist2 += d * d;
        }
        if (dist2 > 2500.0f * 2500.0f) point.reset();
    }
    if (!point) point = body;
    if (point) (*point)[1] += static_cast<float>(Tuning::lift);
    return point;
}

// Called immediately before the normal health write. Use the actual HP loss,
// capped at the remaining HP on a killing hit. Attribution is checked separately.
inline std::optional<Hit> observe(const Memory &m, const psp::Context &ctx, Clock now) {
    const auto actor = ctx.gpr[21]; // s5
    if (!actor || (actor & 3u) || !m.contains(actor, 0x2E6u)) return {};
    const int before = static_cast<std::int16_t>(m.load16(actor + 0x2E4u));
    const int next = static_cast<std::int16_t>(ctx.gpr[2] & 0xffffu); // v0, low half
    const int loss = before - std::max(0, next);
    if (before <= 0 || loss <= 0) return {};
    return Hit{now, loss, anchor(m, actor, point_at(m, ctx.gpr[8], 0x30u)), std::nullopt}; // original Japanese PSP position candidate
}

// What the game worked out for one hit, with the quest's multiplier and at most the HP known here.
inline Hit calculated_hit(const Memory &m, const Strike &strike, std::optional<Point> landed, Clock now) {
    return Hit{now, std::min(strike.hp, Strike::loss(strike.total, strike.multiplier)), anchor(m, strike.target, landed),
               std::nullopt, strike.grade};
}

struct Camera {
    static std::optional<psp::damage_display::Camera> read(const Memory &m, std::uint32_t base) {
        if (!base || !m.contains(base, 0xC40u)) return {};
        return psp::damage_display::Camera::read(m, base + 0xB80u, base + 0xC00u);
    }
};

class Numbers : public Display {
    Pending pending_;
public:
    using LocalHunter = std::uint32_t (*)(const Memory &);
    LocalHunter local_hunter{};
    // Experimental: a number for each hit as the game worked it out, not for the HP lost. The only one there can be for a
    // monster that another player's game runs.
    bool calculated{};
    void calculate(bool on) {
        pending_.clear();
        calculated = on;
    }
    void clear() { pending_.clear(); Display::clear(); }
    void adjust(int Tuning::*member, int value) {
        pending_.clear();
        Display::adjust(member, value);
    }
    void computed(const Memory &m, const psp::Context &ctx, Clock now, std::optional<Point> landed = {}) {
        if (!enabled) return;
        const auto player = filtered_hunter(m);
        if (calculated && is_monster(m, ctx.gpr[19])) show(m, Strike::read(m, ctx, player), landed, now);
        pending_.read(m, ctx, now, player);
    }
    // The hunter to tell apart from the others, only looked for with the filter on.
    std::uint32_t filtered_hunter(const Memory &m) const {
        return local_hunter && tuning.only_mine ? local_hunter(m) : 0u;
    }
    void show(const Memory &m, const std::optional<Strike> &strike, std::optional<Point> landed, Clock now) {
        if (enabled && strike && Resolution{strike->grade, strike->owner}.visible(tuning.only_mine != 0))
            submit(calculated_hit(m, *strike, landed, now));
    }
    void capture(const Memory &m, const psp::Context &ctx, Clock now) {
        if (!enabled) return;
        auto hit = observe(m, ctx, now);
        auto result = pending_.consume(m, ctx, now, hit ? hit->amount : 0);
        if (calculated && hit) {
            // The hits have their numbers. What is left was lost to something else.
            hit->amount -= result.counted;
            result = {};
        }
        if (hit && result.visible(tuning.only_mine != 0)) {
            hit->grade = result.grade;
            submit(*hit);
        }
    }
    void append(std::vector<Sprite> &out, const Memory &m, Clock now, std::uint32_t camera_address,
                float aspect, const std::filesystem::path &font_dir) {
        paint(out, Camera::read(m, camera_address), now, aspect, font_dir);
    }
};
} // namespace mhf::mhfu::damage
