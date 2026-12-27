// SPDX-License-Identifier: GPL-3.0-or-later
// Read-only combat samples. Validate each reading against its own calculation frame.
#pragma once
#include "mhf/psp/runtime.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mhf::mhp3::damage {
struct Site {
    unsigned kind{}, a{}, b{}, before{};
    constexpr bool operator==(const Site &) const = default;
};
inline constexpr std::array<Site, 14> damage_sites{{
#include "damage_sites.inc"
}};
struct Operand {
    bool seen{};
    int a{-1}, b{-1};
    bool repeated{};
};

constexpr unsigned unique_site(const std::array<Site,14> &layout, Site want) {
    unsigned found = 0;
    for (unsigned i = 1; i < layout.size(); ++i) {
        if (layout[i] != want) continue;
        if (found) return 0u;
        found = i;
    }
    return found;
}

// Identify the ULJM05800 physical calculation by operation, operands and word
// distance to the verified call. Slot 0 is reserved for the stack frame.
struct MeleeSites {
    unsigned product{}, raw{}, converted{}, cut{}, blunt{}, compare{}, adjusted{}, part{};
    unsigned affinity{}, final_value{};
    static constexpr Site affinity_site{1,20,0,131};
    static constexpr MeleeSites find(const std::array<Site,14> &layout) {
        const auto one = [&](Site want) { return unique_site(layout,want); };
        return {one({1,21,20,627}), one({7,2,0,468}), one({3,0,0,454}),
                one({1,25,2,446}), one({1,24,1,445}), one({2,1,0,444}),
                one({2,0,21,410}), one({7,5,8,4}), one(affinity_site), one({4,21,0,6})};
    }
    constexpr bool ready() const {
        return product && raw && converted && cut && blunt && compare && adjusted && part;
    }
    constexpr bool affinity_ready() const {
        return affinity && product && final_value && part;
    }
    constexpr bool uses(unsigned i) const {
        return !i || i==product || i==raw || i==converted || i==cut || i==blunt ||
               i==compare || i==adjusted || i==part || i==affinity || i==final_value;
    }
};
inline constexpr auto melee_sites = MeleeSites::find(damage_sites);

// Use the physical product, part and final conversion shared with the melee
// calculation. Identify the additional operands by site, never by log column.
struct ShotSites {
    unsigned scale{}, extra{}, compare{};
    static constexpr ShotSites find(const std::array<Site,14> &layout) {
        return {unique_site(layout,{1,26,0,626}), unique_site(layout,{3,0,0,621}),
                unique_site(layout,{2,1,0,620})};
    }
    constexpr bool ready(const MeleeSites &m) const {
        return m.ready() && m.final_value && scale && extra && compare;
    }
    constexpr bool uses(unsigned i) const { return i==scale || i==extra || i==compare; }
};
inline constexpr auto shot_sites = ShotSites::find(damage_sites);

struct ShotReading {
    enum ZoneCheck { good, layout, frame, incomplete, mixed, coefficient, calculation };
    enum RollCheck { absent, confirmed, mismatch, unavailable, ambiguous };
    ZoneCheck check{layout};
    RollCheck roll{unavailable};
    int percent{-1}, sign{};
};

struct Calculation {
    using Tick = std::uint64_t;
    const psp::Context *thread{};
    std::uint32_t stack{};
    Tick start{};
    std::array<Operand,14> sample{};
    int sign{};
    int exact_hammer_power{};
    // A float is only a candidate. Keep four decimal places and suppress
    // pointers, tiny denormals, coordinates outside the range and NaN.
    static int scaled(float n) {
        return std::isfinite(n) && n >= .001f && n <= 4.f ? int(std::lround(n * 10000.f)) : -1;
    }
    static int small(std::uint32_t n) { return n <= 255 ? static_cast<int>(n) : -1; }
    bool matches(const psp::Context &c, Tick now) const {
        return thread == &c && stack == c.gpr[29] && now >= start && now - start <= 50'000;
    }
    // Whole percentage, or -1 when this attack cannot be classified. A
    // part-counter index checks association only. It never determines colour.
    int melee_zone(const psp::Context &c, Tick now, unsigned part, const MeleeSites &s) const {
        if (!s.ready() || !matches(c,now)) return -1;
        for (auto index : {s.product,s.raw,s.converted,s.cut,s.blunt,s.compare,s.adjusted,s.part})
            if (index >= sample.size() || !sample[index].seen) return -1;
        const auto &cut = sample[s.cut], &blunt = sample[s.blunt], &cmp = sample[s.compare];
        const auto physical = [](int v) { return v > 0 && v <= 10000 && v % 100 == 0; };
        if (sample[s.part].a != static_cast<int>(part) || !physical(cut.b) || !physical(blunt.b) ||
            sample[s.raw].a != cut.b/100 || sample[s.converted].a != cut.b/100) return -1;

        const int factor = scaled(c.fpr[23]);
        const int adjusted = sample[s.adjusted].b;
        if (factor <= 0 || adjusted <= 0 || adjusted != sample[s.product].a) return -1;
        // The weapon coefficient can change mid-combo. Check both products
        // with one unit of tolerance for rounding the four-decimal samples.
        // Only the original physical percentage determines the colour.
        const auto product = [](int x, int y) {
            return static_cast<int>((std::int64_t{x} * y + 5000) / 10000);
        };
        const auto agrees = [&](const Operand &input, int result) {
            return input.a > 0 && input.a <= 40000 && result > 0 && result <= 40000 &&
                   std::abs(product(input.a,input.b) - result) <= 1 &&
                   std::abs(product(result,factor) - adjusted) <= 1;
        };
        const bool cutting = agrees(cut,cmp.b), impact = agrees(blunt,cmp.a);
        if (cutting == impact) return -1;
        // When the colour depends on the column, require an exact zero
        // coefficient and product on the unused side. A missing sample,
        // mixed attack or stale product cannot decide a split hit zone.
        if ((cut.b >= 4500) != (blunt.b >= 4500)) {
            const int otherWeight = cutting ? blunt.a : cut.a;
            const int otherProduct = cutting ? cmp.a : cmp.b;
            if (otherWeight != 0 || otherProduct != 0) return -1;
        }
        return (cutting ? cut.b : blunt.b)/100;
    }
    // Only the identified multiply inside this hit can mark affinity. A spare
    // register often holds 0.75 even on positive criticals. The HP loss already
    // includes the game's calculation, so the marker never changes the amount.
    int affinity_sign(const psp::Context &c, Tick now, unsigned part, const MeleeSites &s) const {
        if (!sign || !s.affinity_ready() || !matches(c,now)) return 0;
        for (auto index : {s.product,s.affinity,s.final_value,s.part})
            if (index >= sample.size() || !sample[index].seen) return 0;
        if (sample[s.part].a != static_cast<int>(part) || sample[s.product].a <= 0 ||
            sample[s.product].b <= 0 || sample[s.final_value].a <= 0) return 0;
        return sample[s.affinity].b == (sign > 0 ? 12500 : 7500) ? sign : 0;
    }
    // Keep the previous exact fractional cases. The HD English capture also
    // showed 15 on two *different* swings, one neutral and one reduced.
    // Only consider the observed local group/action pairs. Never use HP.
    bool hammer_candidate(int group, int action) const {
        if (exact_hammer_power == 315000 || exact_hammer_power == 112500) return true;
        if (group != 4) return false;
        switch (action) {
        case 3: case 6: return exact_hammer_power == 150000;         // 20 x .75
        // The combo upswing and the finishing upswing after a spin
        // both use 90. Each finisher can roll independently of the spin.
        case 4: case 19: return exact_hammer_power == 675000;        // 90 x .75
        case 14: return exact_hammer_power == 300000;                // 40 x .75
        // The stationary charge starts at a normal 15. Only its heavy
        // follow-through has base power 76. The spin uses 20 then 10.
        case 16: return exact_hammer_power == 570000;                // 76 x .75
        case 18: return exact_hammer_power == 150000 || exact_hammer_power == 75000;
        default: return false;
        }
    }
    bool hammer_penalty(const psp::Context &c, Tick now, unsigned part, int weapon,
                        const MeleeSites &m, const ShotSites &s, int group=-1, int action=-1) const {
        if (weapon != 2 || !hammer_candidate(group,action) || !matches(c,now) || !m.ready() ||
            !m.affinity_ready() || !s.scale || sample[m.affinity].seen || sign) return false;
        for (const auto i : {m.product,m.cut,m.blunt,m.compare,m.adjusted,m.final_value,m.part,s.scale})
            if (i >= sample.size() || !sample[i].seen || sample[i].repeated) return false;
        const auto p = sample[m.product];
        if (p.b != exact_hammer_power || p.a <= 0 || sample[m.adjusted].b != p.a ||
            sample[m.part].a != static_cast<int>(part) || sample[m.final_value].a <= 0 ||
            sample[m.cut].a != 0 || sample[m.blunt].a != 10000 || sample[m.blunt].b <= 0 ||
            sample[m.compare].b != 0 || sample[m.compare].a != sample[m.blunt].b) return false;
        const auto applied = (std::int64_t{p.a} * p.b + 5000)/10000;
        return std::abs(applied - sample[s.scale].b) <= 1;
    }
    bool bowgun_path(int weapon, const MeleeSites &m) const {
        // The light bowgun was observed as 6. Heavy (4) is provisional.
        // A gun used for a melee strike must still take the original path.
        if (weapon != 6 && weapon != 4) return false;
        for (auto i : {m.raw,m.converted,m.cut,m.blunt,m.compare,m.adjusted})
            if (i && sample[i].seen) return false;
        return true;
    }
    // Test 3.7 Normal S Lv2 used f21 directly as a hit-zone fraction here.
    // Never infer that fraction from the part index or rounded HP loss.
    ShotReading shot(const psp::Context &c, Tick now, unsigned part, const MeleeSites &m,
                     const ShotSites &s) const {
        ShotReading result;
        const auto once = [&](unsigned i) {
            return i && i < sample.size() && sample[i].seen && !sample[i].repeated;
        };
        if (!m.product || !m.final_value || !m.part) return result;
        result.check = ShotReading::frame;
        if (!matches(c,now) || !once(m.part) || sample[m.part].a != static_cast<int>(part))
            return result;
        result.check = ShotReading::incomplete;
        if (!once(m.product) || !once(m.final_value)) return result;
        const auto &product = sample[m.product];
        const int end = sample[m.final_value].a;
        if (product.b <= 0 || product.b > 40960000 || end <= 0 || end > 40960000) return result;

        // Independent from zone colour. Confirm that this exact multiplier
        // actually produced the power consumed by the physical calculation.
        if (m.affinity_ready()) {
            const auto &roll = sample[m.affinity];
            result.roll = !roll.seen ? ShotReading::absent : ShotReading::ambiguous;
            const int direction = affinity_sign(c,now,part,m);
            if (direction && once(m.affinity) && roll.a > 0) {
                const auto power = (std::int64_t{roll.a} * roll.b + 5000) / 10000;
                result.roll = ShotReading::mismatch;
                if (std::abs(power-product.b) <= 2) {
                    result.roll = ShotReading::confirmed;
                    result.sign = direction;
                }
            }
        }
        result.check = ShotReading::layout;
        if (!s.ready(m)) return result;
        result.check = ShotReading::incomplete;
        if (!once(s.scale) || !once(s.extra) || !once(s.compare)) return result;
        result.check = ShotReading::mixed;
        if (sample[s.extra].a != 0 || sample[s.compare].b != 0) return result;
        result.check = ShotReading::coefficient;
        const int zone = product.a, scale = sample[s.scale].a;
        if (zone <= 0 || zone > 10000 || zone % 100 || scale <= 0 || scale > 40000)
            return result;
        // Four-decimal operands. Permit the half-unit scale rounding error
        // propagated through the subtotal, plus rounding at the other sites.
        result.check = ShotReading::calculation;
        const auto subtotal = std::int64_t{zone} * product.b;
        const auto expected = (subtotal * scale + 50000000) / 100000000;
        const auto tolerance = 2 + (subtotal + 199999999) / 200000000;
        if (std::abs(expected-end) > tolerance) return result;
        result.percent = zone/100;
        result.check = ShotReading::good;
        return result;
    }
    void observe(const psp::Context &c, Tick now, unsigned slot, Site s) {
        if (!slot) {
            *this = {};
            if (!s.b || c.gpr[29] < s.b) return;
            thread = &c;
            stack = c.gpr[29] - s.b;
            start = now;
            return;
        }
        if (!matches(c, now) || slot >= sample.size() || s.a >= 32) return;
        Operand out{true};
        out.repeated = sample[slot].seen;
        switch (s.kind) {
        case 1: case 2: // product, comparison
            if (s.b >= 32) return;
            // A zero weapon coefficient is informative. Retain exact zero
            // separately from out-of-range, missing or non-finite inputs.
            out.a = c.fpr[s.a] == 0.f ? 0 : scaled(c.fpr[s.a]);
            out.b = c.fpr[s.b] == 0.f ? 0 : scaled(c.fpr[s.b]);
            // Retain larger powers and subtotals for the bowgun comparison.
            if (s.kind == 1 && (s.before == 627 || s.before == 626) &&
                c.fpr[s.b] > 4.f && c.fpr[s.b] <= 4096.f)
                out.b = int(std::lround(c.fpr[s.b] * 10000.f));
            if (s == Site{1,21,20,627}) {
                // Compare before rounding. Neighbouring floats can quantize to the same log value.
                const float power = c.fpr[20];
                const bool exact = power == 31.5f || power == 11.25f || power == 15.f ||
                                   power == 30.f || power == 67.5f || power == 57.f ||
                                   power == 7.5f;
                exact_hammer_power = !out.repeated && exact ? out.b : 0;
            }
            if (s == MeleeSites::affinity_site) {
                // Compare the original binary-exact constants before rounding
                // the inputs. A repeated sample makes the hit ambiguous.
                const float multiplier = c.fpr[s.b];
                sign = sample[slot].seen ? 0 : multiplier == 1.25f ? 1 : multiplier == .75f ? -1 : 0;
                if (c.fpr[s.a] > 4.f && c.fpr[s.a] <= 4096.f)
                    out.a = int(std::lround(c.fpr[s.a] * 10000.f));
            }
            break;
        case 3: out.a = small(c.fpr_bits(s.a)); break; // convert from integer
        case 4: // capture the final pre-rounding value even for hits above four
            out.a = scaled(c.fpr[s.a]);
            if (s.before == 6 && c.fpr[s.a] > 4.f && c.fpr[s.a] <= 4096.f)
                out.a = int(std::lround(c.fpr[s.a] * 10000.f));
            break;
        case 7: out.a = small(c.gpr[s.a]); break;
        default: return;
        }
        sample[slot] = out;
    }
};

} // namespace mhf::mhp3::damage
