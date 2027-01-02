// SPDX-License-Identifier: GPL-3.0-or-later
// Hits on a large monster that another player's game runs. See docs/06-mhfu-module.md.
#pragma once

#include "hit_grade.hpp"
#include <cstdint>
#include <optional>
#include <utility>

namespace mhf::mhfu::damage {
// Online, one game runs each large monster (+0x6DB there is not 0). The others drop their own hits on it before the
// damage is worked out, and only receive its HP. Hunters have 0 at +0x1E9 and no such owner.
inline bool runs_elsewhere(const Memory &m, std::uint32_t target) {
    return is_monster(m, target) && m.load8(target + 0x6DBu) == 0;
}

// Follows a hit through the game's hit function. For a hit that this game would drop, it lets the game work out the damage,
// then has it leave the way it does for a hit that is blocked: before it writes anything of the hit on the monster.
class HitCall {
    std::uint32_t target_{}, stack_{};
    std::optional<psp::damage_display::Point> point_{};
    bool dropped_{}, hidden_{};

    bool same(const psp::Context &c) const { return target_ && c.gpr[19] == target_ && c.gpr[29] == stack_; }

public:
    void clear() { *this = {}; }
    // A HUD reset can suppress the number, but an open call must still take
    // the blocked exit before the game applies any damage on this client.
    void hide() { hidden_ = true; }

    // Where it landed, for the hit that `c` is in.
    std::optional<psp::damage_display::Point> point(const psp::Context &c) const {
        return same(c) ? point_ : std::nullopt;
    }

    // Where the game has just asked whether the monster is run elsewhere: the answer is in v0, the hit zones in s0, the
    // box in s2, the target in s3, the attacker in s4 and the attack in s5. s1 still points at the contact's position.
    void open(Memory &m, psp::Context &c) {
        clear();
        const auto zones = c.gpr[16], box = c.gpr[18], target = c.gpr[19], attacker = c.gpr[20], attack = c.gpr[21];
        if ((c.gpr[2] & 0xFFu) != 1u || !runs_elsewhere(m, target) || !in_ram(m, attacker, 4u) ||
            !in_ram(m, attack, 0x78u) || !in_ram(m, zones, 10u) || !in_ram(m, box, 12u)) return;
        if (m.load8(attack + 0xFu) != 0) return; // a monster's attack
        // The one species with a bonus that the game only adds further on.
        if (m.load8(target + 0x1E8u) == 0x1Du) return;

        target_ = target;
        stack_ = c.gpr[29];
        point_ = psp::damage_display::point_at(m, c.gpr[17], 0u);
        // What the game does for a hit it drops: note the attack, and mark it if it stuns.
        m.store32(target + 0x2F0u, attack);
        const float share = static_cast<float>(m.load8(zones + 9u)) / 100.f;
        if (static_cast<int>(static_cast<float>(m.load8(attack + 0x30u)) * share) > 0) {
            const unsigned flags = m.load16(attack + 0x28u) & ~0x2000u;
            m.store16(attack + 0x28u, static_cast<std::uint16_t>(m.load8(box + 0xBu) & 8u ? flags | 0x2000u : flags));
        }
        dropped_ = true;
        c.gpr[2] = 0;
    }

    // Where the damage is in a0 and the game leaves if v1 is not 0, which it is for a blocked hit.
    std::optional<Strike> take(const Memory &m, psp::Context &c, std::uint32_t local) {
        if (!same(c) || !std::exchange(dropped_, false) || c.gpr[3] != 0) return {};
        c.gpr[3] = 1;
        if (hidden_ || !runs_elsewhere(m, target_)) return {};
        return Strike::of(m, c, static_cast<std::int16_t>(c.gpr[4] & 0xFFFFu), local);
    }
};
} // namespace mhf::mhfu::damage
