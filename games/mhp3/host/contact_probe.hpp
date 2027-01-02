// SPDX-License-Identifier: GPL-3.0-or-later
// Read the Portable 3rd impact argument while its caller is still live.
#pragma once
#include "mhf/psp/runtime.hpp"
#include "mhp3_region_data.hpp"
#include "damage_display/display.hpp"
#include <cmath>
#include <cstdint>
#include <optional>

namespace mhf::mhp3::damage::probe {
namespace draw = psp::damage_display;
using draw::Clock;
using draw::Memory;
using draw::Point;
using Address = std::uint32_t;

struct Result {
    enum Status : unsigned {
        contact = 0, missing = 1, call = 2, actors = 3, buffer = 4,
        changed = 5, range = 6, outside = 7, shooter = 8
    };
    Status status{missing};
    std::optional<Point> point{};
};

struct Entry {
    // Offsets relative to the verified application call and the caller's SP.
    // At the frame observer the callee has not yet allocated its 144-byte frame.
    static constexpr unsigned frame_bytes = 144, before_words = 810, parent_words =
        *psp::generated::mhp3_region_data::mh_damage_parent_words;
    static constexpr unsigned buffer_offset = 16;
    const psp::Context *thread{};
    Clock time{};
    Address stack{}, ret{}, box{}, first{}, second{}, part_record{}, vector{};
    std::optional<Point> initial{};

    static bool readable(const Memory &m, Address a, unsigned bytes) {
        const Address end = Memory::kPhysicalBase + m.size();
        return a >= 0x08800000u && a < end && !(a & 3u) && bytes <= end-a && m.contains(a,bytes);
    }
    void enter(const Memory &m, const psp::Context &c, Clock now) {
        *this = {};
        if (!readable(m,c.gpr[29],buffer_offset+12)) return;
        thread=&c;
        time=now;
        stack=c.gpr[29];
        ret=c.gpr[31];
        box=c.gpr[4];
        first=c.gpr[5];
        second=c.gpr[6];
        part_record=c.gpr[8];
        vector=c.gpr[9];
        // Only read the identified stack slot. The fourth word is not XYZ.
        if (vector == stack+buffer_offset)
            initial=draw::point_at(m,vector,0);
    }

    // Check both actors and the collision record independently of XYZ. A bad
    // vector or an off-screen impact must not change who dealt the damage.
    Result::Status identity(const Memory &m, const psp::Context &c, Clock now, unsigned frame,
                            unsigned before, Address damage_return) const {
        if (!thread) return Result::missing;
        if (thread != &c || now < time || now-time > 50'000 ||
            before != before_words || frame != frame_bytes || stack-frame != c.gpr[29] ||
            std::int64_t{ret}-damage_return != 4*parent_words)
            return Result::call;
        const Address attacker=c.gpr[20], target=c.gpr[19];
        // After the earlier hunter call, a0 is scratch. Both observation sites
        // retain the same actors in the saved registers.
        if (!attacker || !target || attacker==target ||
            !((first==attacker && second==target) || (first==target && second==attacker)) ||
            box!=c.gpr[18] || !readable(m,box,0x18) || m.load32(box+0x14)!=attacker ||
            !part_record || part_record!=c.gpr[21])
            return Result::actors;
        return Result::contact;
    }

    Result resolve(const Memory &m, const psp::Context &c, Clock now, unsigned frame,
                   unsigned before, Address damage_return, bool projectile=false) const {
        const auto check = identity(m,c,now,frame,before,damage_return);
        if (check != Result::contact) return {check};
        const Address attacker=c.gpr[20], target=c.gpr[19];
        if (!initial || *initial==Point{} || vector!=stack+buffer_offset)
            return {Result::buffer};
        if (draw::point_at(m,vector,0)!=initial) return {Result::changed};
        // Check distance to the unlifted actor origins. A world axis can
        // legitimately be zero or almost zero, particularly on level terrain.
        const auto distance_to = [&](Address actor) {
            if (!readable(m,actor,0x8c)) return -1.f;
            const auto p=draw::point_at(m,actor,0x80);
            if (!p || *p==Point{}) return -1.f;
            return std::hypot((*initial)[0]-(*p)[0], (*initial)[1]-(*p)[1],
                              (*initial)[2]-(*p)[2]);
        };
        // A bullet can travel farther than a melee swing. Its point must
        // still be near this monster and distinct from both actor origins.
        const float from_target=distance_to(target), from_source=distance_to(attacker);
        if (from_target < .01f || from_target > 3200.f) return {Result::range};
        if (from_source < .01f || (!projectile && from_source > 1000.f))
            return {projectile ? Result::shooter : Result::range};
        return {Result::contact,initial};
    }
};
} // namespace mhf::mhp3::damage::probe
