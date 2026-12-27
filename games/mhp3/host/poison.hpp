// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "damage_display/display.hpp"
namespace mhf::psp::damage_display {

// Filtered hits are still HP losses. Account for them before attributing any
// remainder to a status. A rising buildup gauge never produces damage.
struct StatusSample {
    std::uint32_t actor{};
    unsigned species{}, area{}, maximum{}, hp{}, buildup{}, threshold{}, timer{}, counter{};
    bool active{};
    bool same(const StatusSample &b) const {
        return actor && actor == b.actor && species == b.species && maximum == b.maximum && area == b.area;
    }
};

struct StatusChange {
    StatusSample prev{}, cur{};
    unsigned taken{}, direct{}, poison{};
    bool boundary{};
};

class PoisonWatch {
    struct Track {
        StatusSample last{};
        Clock at{}, direct_at{};
        unsigned paid{};
    };
    std::array<Track,20> table_{};
public:
    void clear() { table_ = {}; }

    void account(std::uint32_t actor, unsigned damage, Clock now) {
        if (!actor || !damage) return;
        for (auto &t : table_) {
            if (actor != t.last.actor) continue;
            if (now < t.at || now - t.at > 200000) { t = {}; continue; }
            if (!t.paid) t.direct_at = now;
            t.paid = std::min(65535u, t.paid + std::min(32767u,damage));
        }
    }

    // Each title supplies its own clock test. Compare only consecutive samples
    // of a single monster and pay down known damage before measuring a tick.
    template<class Boundary>
    StatusChange sample(unsigned slot, StatusSample cur, Clock now, Boundary crosses_tick) {
        if (slot >= table_.size()) return {};
        auto &t = table_[slot];
        const auto old = t.last;
        if (!cur.actor || !cur.maximum || cur.maximum > 32767 || cur.hp > cur.maximum) {
            t = {};
            return {};
        }
        if (!old.same(cur) || now < t.at || now - t.at > 200000 || cur.hp > old.hp ||
            (t.paid && (now < t.direct_at || now - t.direct_at > 150000))) {
            t = {cur,now};
            return {};
        }
        StatusChange out{old,cur,old.hp-cur.hp};
        out.direct = std::min(out.taken,t.paid);
        t.paid -= out.direct;
        out.boundary = crosses_tick(old,cur);
        if (out.boundary) out.poison = out.taken - out.direct;
        t.last = cur;
        t.at = now;
        return out;
    }
};

inline std::optional<Point> status_anchor(const Memory &m, std::uint32_t actor, unsigned offset) {
    auto p = point_at(m,actor,offset);
    if (!p || *p == Point{}) return {};
    (*p)[1] += static_cast<float>(Tuning::lift);
    return p;
}
// Read a bounded live table from the game thread. Only the validated monster
// pointer, an anonymous slot, and numeric status values cross a sample boundary.
class StatusObserver {
    PoisonWatch watch_;
    using Address = std::uint32_t;
    static constexpr unsigned count = 20;
    template<class Panel>
    void emit(Panel &panel, const Memory &m, Clock now, StatusSample s, unsigned value) {
        if (!value) return;
        if (!panel.enabled || panel.tuning.only_mine) return;
        auto anchor = status_anchor(m,s.actor,Panel::body_offset);
        if (!anchor) return;
        typename Panel::StatusHit h{};
        h.born = now;
        h.point = anchor;
        h.amount = static_cast<int>(value);
        h.poison_actor = s.actor;
        h.poison_kind = s.species;
        panel.submit(std::move(h));
    }
public:
    void clear() { watch_.clear(); }
    void account(Address actor, unsigned damage, Clock now) { watch_.account(actor,damage,now); }
    template<class Panel>
    void poll(Panel &panel, const Memory &m, Clock now) {
        const Address list=Panel::monster_list;
        if (!panel.enabled || !list || !m.contains(list,count*4)) { clear(); return; }
        std::array<StatusSample,count> live{};
        for (unsigned i=0;i<count;++i) {
            auto s = panel.read_status(m,m.load32(list+4*i));
            if (s.actor) for (unsigned j=0; j<i; ++j) if (live[j].actor==s.actor) { s={}; break; }
            live[i]=s;
            const auto change = watch_.sample(i,s,now,Panel::poison_boundary);
            emit(panel,m,now,s,change.poison);
        }
        panel.follow_poison([&](Address actor, unsigned species) -> std::optional<Point> {
            for (const auto &s : live)
                if (s.actor==actor && s.species==species)
                    return status_anchor(m,actor,Panel::body_offset);
            return {};
        });
    }
};

} // namespace mhf::psp::damage_display
