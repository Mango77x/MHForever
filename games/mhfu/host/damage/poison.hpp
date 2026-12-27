// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "numbers.hpp"
#include <optional>
#include <utility>

namespace mhf::mhfu::damage {
// Observe only the two adjacent instructions selected during preparation.
// The timer counts down even when no HP is lost. No frame-based damage estimate.
class PoisonWrite {
    struct Monster {
        std::uint32_t actor{};
        unsigned kind{}, area{}, maximum{}, hp{};
    };
    struct Pending {
        Monster target;
        const psp::Context *thread{};
        std::uint32_t stack{};
        Clock at{};
    } pending_{};

    static Monster read(const Memory &m, std::uint32_t actor) {
        using namespace psp::generated::mhfu_region_data;
        constexpr auto list = mh_damage_monsters.value_or(0);
        constexpr unsigned slots = 20;
        if (!mh_game_sys || (actor & 3u) || !in_ram(m, actor, 0x524) || !in_ram(m, list, 4 * slots)) return {};
        const auto sys = m.load32(*mh_game_sys);
        if ((sys & 3u) || !in_ram(m, sys, 0x6af10)) return {};
        const auto area = m.load16(actor + 0x29a);
        if (m.load16(sys + 0x6af0e) != area) return {};
        const auto maximum = m.load16(actor + 0x41e);
        const auto hp = m.load16(actor + 0x2e4);
        if (!maximum || maximum > 32767 || hp > maximum) return {};
        for (unsigned i = 0; i < slots; ++i)
            if (m.load32(list + 4 * i) == actor) return {actor, m.load8(actor + 0x1e8), area, maximum, hp};
        return {};
    }
    static std::optional<Point> anchor(const Memory &m, std::uint32_t actor) {
        auto p = point_at(m, actor, 0x200);
        if (!p || *p == Point{}) return {};
        (*p)[1] += static_cast<float>(Tuning::lift);
        return p;
    }
public:
    void clear() { pending_ = {}; }
    void begin(const Memory &m, const psp::Context &c, std::uint32_t actor, Clock now) {
        clear();
        const auto s = read(m, actor);
        // Poison buildup alone, or another status, must never colour a hit.
        if (s.hp && (m.load16(actor + 0x522) & 4u))
            pending_ = {s, &c, c.gpr[29], now};
    }
    std::optional<Hit> finish(const Memory &m, const psp::Context &c, std::uint32_t actor, Clock now) {
        const auto p = std::exchange(pending_, {});
        const auto &old = p.target;
        if (p.thread != &c || p.stack != c.gpr[29] || actor != old.actor ||
            now < p.at || now - p.at > 50'000) return {};
        const auto s = read(m, actor);
        if (s.actor != old.actor || s.kind != old.kind || s.area != old.area ||
            s.maximum != old.maximum || s.hp >= old.hp) return {};
        auto point = anchor(m, actor);
        if (!point) return {};
        Hit hit{};
        hit.born = now;
        hit.amount = static_cast<int>(old.hp - s.hp);
        hit.point = point;
        hit.poison_actor = actor;
        hit.poison_kind = s.kind;
        return hit;
    }
    static std::optional<Point> locate(const Memory &m, std::uint32_t actor, unsigned kind) {
        const auto s = read(m, actor);
        if (!s.actor || kind != s.kind) return {};
        return anchor(m, actor);
    }
};
} // namespace mhf::mhfu::damage
