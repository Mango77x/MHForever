// SPDX-License-Identifier: GPL-3.0-or-later
// Read the hunter record on the way to the remote-monster exit. Neither
// observation changes game state or asks the game to run another function.
#pragma once
#include "contact_probe.hpp"
#include "calculation.hpp"
#include <optional>

namespace mhf::mhp3::damage {
// Ownership belongs to each monster and can change during a hunt. Only
// return a slot when both assignments are known and another client owns it.
inline std::optional<unsigned> remote_owner(const probe::Memory &m, probe::Address target) {
    if (!probe::Entry::readable(m,target,0x39fu) || m.load32(target+0x64) != 1) return {};
    const auto sys = m.load32(*psp::generated::mhp3_region_data::mh_game_sys);
    if (!probe::Entry::readable(m,sys,0x27)) return {};
    const unsigned local = m.load8(sys+0x26), owner = m.load8(target+0x39e);
    if (local >= 4 || owner >= 4 || local == owner) return {};
    return owner;
}

struct HunterResult {
    using Address = std::uint32_t;
    using Memory = probe::Memory;
    using Clock = probe::Clock;
    static constexpr Address continuation = psp::generated::mhp3_region_data::mh_damage_online_return.value_or(0);
    Address target{}, stack{}, slot{};
    unsigned amount{}, owner{};
    const psp::Context *thread{};
    Clock time{};

    // The hunter accounting call shares the scaling helper with the part
    // counter. Here v0 holds its result, before any later use of the value.
    void read(const Memory &m, const psp::Context &c, Clock now, const Calculation &frame) {
        *this = {};
        const Address sp = c.gpr[29];
        if (!continuation || !probe::Entry::readable(m,sp,32) || m.load32(sp+24) != continuation ||
            c.gpr[16] != 0 || c.gpr[19] >= 4 || !c.gpr[2] || c.gpr[2] > 32767 ||
            frame.thread != &c || frame.stack != sp+32 || now < frame.start || now-frame.start > 50'000) return;
        if (const auto remote = remote_owner(m,c.gpr[18]))
            *this = {c.gpr[18],sp+32,c.gpr[19],c.gpr[2],*remote,&c,now};
    }

    // Back in the original collision frame. The game takes the early return
    // only when its own skip flag is set. Also verify the live owner, so an
    // invalid or changing assignment cannot create a duplicate on the host.
    unsigned damage(const Memory &m, const psp::Context &c, Clock now, const probe::Entry &entry) const {
        if (!amount || thread != &c || now < time || now-time > 50'000 ||
            c.gpr[31] != continuation || stack != c.gpr[29] || target != c.gpr[19] ||
            remote_owner(m,target) != owner ||
            !probe::Entry::readable(m,c.gpr[20],0x68) || m.load16(c.gpr[20]+0x60) != slot ||
            entry.identity(m,c,now,probe::Entry::frame_bytes,probe::Entry::before_words,
                           *psp::generated::mhp3_region_data::mh_damage_return_pc) != probe::Result::contact)
            return 0;
        if (m.load32(entry.box+0x10) != 0) return 0; // only hunter attacks
        return amount;
    }
};
} // namespace mhf::mhp3::damage
