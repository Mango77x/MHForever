// SPDX-License-Identifier: GPL-3.0-or-later
// Match a confirmed HP loss to the contacts that produced it. See docs/06-mhfu-module.md.
#pragma once

#include "damage_display/display.hpp"
#include "mhfu_region_data.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

namespace mhf::mhfu::damage {
using psp::damage_display::Memory;
using psp::damage_display::Clock;
using psp::damage_display::Grade;
using psp::damage_display::Zone;
using psp::damage_display::Roll;
inline constexpr auto hit_return = psp::generated::mhfu_region_data::mh_damage_hit_return.value_or(0);
inline constexpr Clock max_delay = 250'000;
inline Grade classify(float hz, unsigned flags) {
    const auto zone = !std::isfinite(hz) || hz < 0.f || hz > 4.f ? Zone::unknown
                    : hz >= .45f ? Zone::weak : Zone::normal;
    // High bits at attack+0x2B. Never use the damage amount to infer a roll.
    switch (flags & 0xC0u) {
        case 0x00u: return {zone, Roll::none};
        case 0x80u: return {zone, Roll::positive};
        case 0x40u: return {zone, Roll::negative};
        default:    return {zone, Roll::unknown};
    }
}
inline bool in_ram(const Memory &m, std::uint32_t p, unsigned n) {
    return p >= Memory::kPhysicalBase && p < Memory::kPhysicalBase + 32u * 1024u * 1024u && m.contains(p, n);
}

// Compare the attacker at the combat call with the current local Player*.
// s4 is the attacker candidate at this specific call, not at the HP store.
// Never assume that slot 0 is ours or that slot 1 always holds the Felyne.
enum class Owner { unknown, mine, other, mixed };
inline Owner identify(const Memory &m, std::uint32_t local, std::uint32_t attacker) {
    if ((local & 3u) || (attacker & 3u) || !in_ram(m, local, 4u) ||
        !in_ram(m, attacker, 4u)) return Owner::unknown;
    return attacker == local ? Owner::mine : Owner::other;
}
inline bool is_monster(const Memory &m, std::uint32_t target) {
    return !(target & 3u) && in_ram(m, target, 0x6DCu) && m.load8(target + 0x1E9u) != 0;
}

struct Resolution {
    Grade grade{};
    Owner owner{Owner::unknown};
    int counted{}; // what the matched contacts take off the HP, whether or not they explain all of the loss
    bool visible(bool only_mine) const { return !only_mine || owner == Owner::mine; }
};

// One contact with all of its damage worked out.
struct Strike {
    std::uint32_t target{};
    unsigned part{};
    int total{}, hp{}, accumulated{};
    float multiplier{};
    Grade grade{};
    Owner owner{Owner::unknown};

    // What a part's sum takes off the HP: at least 1.
    static int loss(int sum, float multiplier) {
        return std::max(1, static_cast<int>(static_cast<float>(sum) * multiplier));
    }

    // Where the game reports the contact.
    static std::optional<Strike> read(const Memory &m, const psp::Context &c, std::uint32_t local) {
        if (c.gpr[4] != c.gpr[21] || c.gpr[5] != 0x20u) return {};
        return of(m, c, static_cast<std::int16_t>(c.gpr[17] & 0xFFFFu), local);
    }

    // Anywhere in the game's hit function once `total`, the hit's damage, is known.
    static std::optional<Strike> of(const Memory &m, const psp::Context &c, int total, std::uint32_t local) {
        const auto target = c.gpr[19], attack = c.gpr[21], box = c.gpr[18];
        const bool ptrs_ok = !(target & 3u) && in_ram(m, target, 0x3C8u) &&
                             in_ram(m, attack, 0x2Cu) && in_ram(m, box, 8u);
        if (!ptrs_ok || total <= 0) return {};
        const int hp = static_cast<std::int16_t>(m.load16(target + 0x2E4u));
        const float mult = std::bit_cast<float>(m.load32(target + 0x384u));
        if (hp <= 0 || !std::isfinite(mult) || mult < 0.f || mult > 16.f) return {};
        const auto part = m.load16(box + 6u) & 7u;
        return Strike{target, part, total, hp, m.load16(target + 0x3B8u + part * 2u), mult,
                      classify(c.fpr[29], m.load8(attack + 0x2Bu) & 0xC0u), identify(m, local, c.gpr[20])};
    }
};

// The game sums raw damage by body part before applying the quest multiplier.
// Keep the original single HP-loss number. When several strikes resolve in one
// write, keep only properties on which all of the contributing strikes agree.
class Pending {
    struct Batch {
        std::uint32_t target{};
        Clock start{};
        int hp{};
        float multiplier{};
        std::array<int, 8> sums{};
        int raw_total{};
        unsigned contacts{};
        Grade common{};
        Owner owner{Owner::unknown};
        bool suspect{};
        int expected() const {
            int total = 0;
            for (int sum : sums) if (sum > 0)
                total += Strike::loss(sum, multiplier);
            return total;
        }
    };
    std::array<Batch, 24> live_{};
    Batch *find(std::uint32_t address, Clock now) {
        for (auto &b : live_) {
            if (b.target && (b.start > now || now - b.start > max_delay)) b = {};
            if (address && b.target == address) return &b;
        }
        return nullptr;
    }
public:
    void clear() { live_ = {}; }
    void read(const Memory &m, const psp::Context &c, Clock now, std::uint32_t local = 0) {
        if (!hit_return || c.gpr[31] != hit_return) return;
        const auto strike = Strike::read(m, c, local);
        if (!strike) {
            if (auto *b = find(c.gpr[19], now)) *b = {};
            return;
        }
        const auto &[target, part, total, hp, accumulated, mult, g, source] = *strike;
        auto *b = find(target, now);
        if (!b) {
            for (auto &row : live_) if (!row.target) { b = &row; break; }
            if (!b) return;
        }
        if (!b->target || b->hp != hp || b->multiplier != mult) {
            *b = {};
            b->target = target;
            b->start = now;
            b->hp = hp;
            b->multiplier = mult;
            b->common = g;
            b->owner = source;
        }
        // Never claim a combined loss as the hunter's if another or an
        // unknown source contributed. Keep every contact in the HP check.
        if (b->owner != source) b->owner = Owner::mixed;
        if (b->common.zone != g.zone) b->common.zone = Zone::unknown;
        if (b->common.roll != g.roll) b->common.roll = Roll::unknown;
        if (b->contacts >= 64 || b->sums[part] + total > 32767) {
            b->suspect = true;
            return;
        }
        ++b->contacts;
        b->sums[part] += total;
        b->raw_total += total;
        if (accumulated != b->sums[part]) b->suspect = true;
    }

    Resolution consume(const Memory &m, const psp::Context &c, Clock now, int loss) {
        const auto target = c.gpr[21];
        auto *found = find(target, now);
        if (!found) return {};
        const Batch b = *found;
        *found = {}; // Never carry a rejected or no-loss event into the next hit.
        if (loss <= 0 || !in_ram(m, target, 0x2E6u)) return {};
        const int hp = static_cast<std::int16_t>(m.load16(target + 0x2E4u));
        const int next = static_cast<std::int16_t>(c.gpr[2] & 0xFFFFu);
        const int t2 = static_cast<std::int16_t>(c.gpr[10] & 0xFFFFu);
        const int expected = b.expected(), counted = std::min(hp, expected);
        // A single contact can leave the unscaled part value in t2, even when
        // the HP store applies the quest multiplier. Check each in its own
        // units. Never infer a grade from t2 alone or change the visible loss.
        const bool scaled = t2 == expected;
        const bool raw = b.contacts == 1 && t2 == b.raw_total;
        const bool delta = t2 <= 0 && hp - next == expected;
        const bool amount = (scaled || raw || delta) &&
                            hp - std::max(0, next) == loss && counted == loss;
        return !b.suspect && b.hp == hp && amount ? Resolution{b.common, b.owner, counted} : Resolution{{}, Owner::unknown, counted};
    }
};
} // namespace mhf::mhfu::damage
