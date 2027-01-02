// SPDX-License-Identifier: GPL-3.0-or-later
// The player, two companions, a collision box and targets are synthetic.
#include "damage.hpp"
#include "check.hpp"
#include <bit>

namespace {
using namespace mhf::mhp3::damage;
constexpr bool hd = *map::mh_damage_observe >= 0x0a000000u;
constexpr Address monster=hd ? 0x0a310000 : 0x09010000, human=0x09012000, cat=0x09013000, cat2=0x09014000;
constexpr Address box=0x09015000, sp=hd ? 0x0bf00000 : 0x09300000, hp=monster+0x246;
constexpr Address sys=0x09040000, manager=0x09041000, remote=0x09044000;
constexpr Address list=*map::mh_damage_monsters;
static_assert(shot_sites.ready(melee_sites));

void actor(Memory &m, Address a, unsigned slot, unsigned kind) {
    m.store32(a,0x08831000);
    m.store32(0x088310a8,0x08872000);
    m.store16(a+0x60,static_cast<std::uint16_t>(slot));
    m.store8(a+0x62,static_cast<std::uint8_t>(kind));
    m.store8(a+0xd6,3);
    m.store16(a+0x246,100);
    m.store16(a+0x288,150);
    m.store32(a+0x88,std::bit_cast<unsigned>(-300.f));
}

void init(Memory &m) {
    m.store32(*map::mh_game_sys,sys);
    m.store32(*map::mh_player_manager,manager);
    m.store8(sys+0x26,2);
    m.store32(manager+0x10,human);
    m.store32(manager+0x08,remote);
    actor(m,remote,0,6);
    m.store8(*map::mh_damage_area,3);
    m.store32(list,monster);
    actor(m,monster,5,16);
    actor(m,human,2,6);
    actor(m,cat,4,6);
    actor(m,cat2,5,6);
    m.store32(cat+0x64,3);
    m.store32(cat2+0x64,3);
    m.store32(monster+0x64,1);
    m.store32(sp+16,std::bit_cast<unsigned>(120.f));
    m.store32(sp+24,std::bit_cast<unsigned>(-450.f));
}

struct Attack {
    Address source{human};
    bool wrong_box{}, wrong_part{}, no_frame{}, noncombat{};
    bool melee{}, critical{}, wrong_call{};
    unsigned zone{50}, part{};
    int amount{24};
    unsigned kind{16};
    bool early{}, not_skipped{}, bad_return{}, wrong_thread{}, delayed{}, toggle{}, wrong_slot{}, wrong_stack{};
    bool handoff{};
};

// Exercise the actual HUD entry, per-part counter and notification. Test the
// same data first without filtering and then with it.
std::optional<Hit> land(Hud &hud, Memory &m, Attack a, Clock now=100) {
    Context c{};
    m.store8(monster+0x62,static_cast<std::uint8_t>(a.kind));
    m.store16(hp,100);
    const Address part_counter=monster+0x1ec+2*a.part;
    m.store16(part_counter,0);
    m.store32(box+0x14,a.wrong_box ? cat2 : a.source);
    c.gpr[4]=c.gpr[18]=box;
    c.gpr[5]=c.gpr[19]=monster;
    c.gpr[6]=c.gpr[20]=a.source;
    c.gpr[8]=c.gpr[21]=0x09022000;
    c.gpr[9]=sp+16;
    c.gpr[29]=sp;
    c.gpr[31]=*map::mh_damage_return_pc+probe::Entry::parent_words*4+(a.wrong_call?4:0);
    if (!a.no_frame) hud.sample(m,c,now,0);
    c.gpr[29]-=probe::Entry::frame_bytes;
    c.gpr[31]=*map::mh_damage_return_pc;
    c.gpr[4]=monster;
    const auto sample=[&](unsigned slot){ if (!a.no_frame) hud.sample(m,c,now+1,slot); };
    c.fpr[20]=37.8f;
    if (a.critical) {
        c.fpr[0]=1.25f;
        sample(melee_sites.affinity);
        c.fpr[20]*=1.25f;
    }
    if (a.melee) {
        c.gpr[2]=42;
        sample(melee_sites.raw);
        c.set_fpr_bits(0,42);
        sample(melee_sites.converted);
        c.fpr[25]=0.f;
        c.fpr[2]=.42f;
        c.fpr[24]=1.f;
        c.fpr[1]=.50f;
        sample(melee_sites.cut);
        sample(melee_sites.blunt);
        c.fpr[0]=0.f;
        sample(melee_sites.compare);
        c.fpr[23]=.7f;
        c.fpr[21]=.35f;
        sample(melee_sites.adjusted);
        sample(melee_sites.product);
        c.fpr[21]=.35f*c.fpr[20];
    } else {
        c.fpr[21]=static_cast<float>(a.zone)/100.f;
        sample(melee_sites.product);
        c.fpr[0]=c.fpr[20]*c.fpr[21];
        c.fpr[26]=1.3f;
        sample(shot_sites.scale);
        c.fpr[21]=c.fpr[0]*c.fpr[26];
        c.set_fpr_bits(0,0);
        sample(shot_sites.extra);
        sample(shot_sites.compare);
    }
    // The guest takes this return before the normal application. Deliberately
    // clobber a0 and v0 on return. Only the earlier scaled result is usable.
    if (a.early) {
        const auto base = c.gpr[29];
        m.store32(base+4,!a.not_skipped);
        m.store8(c.gpr[21]+8,static_cast<std::uint8_t>(a.part));
        c.gpr[29]-=32;
        m.store32(c.gpr[29]+24,HunterResult::continuation+(a.bad_return ? 4 : 0));
        c.gpr[16]=0;
        c.gpr[18]=monster;
        c.gpr[19]=m.load16(a.source+0x60)+(a.wrong_slot ? 1 : 0);
        c.gpr[2]=static_cast<unsigned>(a.amount);
        hud.online_value(m,c,now+2);
        MHF_CHECK(c.gpr[2]==static_cast<unsigned>(a.amount) && c.gpr[18]==monster);
        c.gpr[29]=base+(a.wrong_stack ? 4 : 0);
        c.gpr[31]=HunterResult::continuation;
        c.gpr[18]=box;
        c.gpr[19]=monster;
        c.gpr[4]=0;
        c.gpr[2]=712;
        if (a.wrong_part) c.gpr[21]+=16;
        if (a.toggle) {
            auto rows=hud.options();
            rows[0].changed(0);
            rows[0].changed(1);
        }
        const auto owner=m.load8(monster+0x39e);
        if (a.handoff) m.store8(monster+0x39e,1);
        auto other=c;
        auto hit=hud.online_exit(m,a.wrong_thread ? other : c,now+(a.delayed ? 50001 : 3));
        if (a.handoff) m.store8(monster+0x39e,owner);
        MHF_CHECK(!hud.online_exit(m,c,now+4)); // a result can be consumed only once
        MHF_CHECK(!m.load16(part_counter) && m.load16(hp)==100 && m.load32(base+4)==!a.not_skipped);
        MHF_CHECK(c.gpr[2]==712 && !c.gpr[4] && c.gpr[19]==monster && c.gpr[20]==a.source);
        return hit;
    }
    sample(melee_sites.final_value);
    c.gpr[5]=a.part;
    sample(melee_sites.part);
    if (a.wrong_part) c.gpr[21]+=16;
    hud.begin(m,c,now+2,!a.noncombat);
    m.store16(part_counter,static_cast<std::uint16_t>(a.amount));
    auto hit=hud.number(m,c,now+3);
    MHF_CHECK(m.load16(part_counter)==a.amount && m.load16(hp)==100 && c.gpr[20]==a.source);
    return hit;
}

void solo(Memory &m) {
    Hud hud;
    auto settings=hud.options();
    settings[0].changed(1);
    settings[1].changed(0);
    const auto normal=land(hud,m,{});
    MHF_CHECK(normal && normal->amount==24 && normal->impact.point && normal->grade.zone==Zone::weak);
    MHF_CHECK(land(hud,m,{cat}));
    MHF_CHECK(land(hud,m,{cat2}));
    settings[1].changed(1);
    // The first contact is a cat. Slot zero is a different hunter.
    MHF_CHECK(!land(hud,m,{cat}));
    MHF_CHECK(!land(hud,m,{cat2}));
    auto hit=land(hud,m,{});
    MHF_CHECK(hit && normal && hit->impact.point==normal->impact.point && hit->grade==normal->grade);
    Attack tail;
    tail.zone=40; tail.part=5; tail.critical=true;
    hit=land(hud,m,tail);
    MHF_CHECK(hit && hit->projectile && hit->grade.zone==Zone::normal && hit->grade.roll==Roll::positive);
    Attack hammer;
    hammer.melee=true;
    m.store8(human+0x62,2);
    hit=land(hud,m,hammer);
    MHF_CHECK(hit && !hit->projectile && hit->impact.point && hit->grade.zone==Zone::weak);
    m.store8(human+0x62,6);
    for (auto flag : {&Attack::wrong_box,&Attack::noncombat}) {
        Attack bad;
        bad.*flag=true;
        MHF_CHECK(!land(hud,m,bad));
    }
    // A missing or unrecognised impact argument cannot override a known local slot.
    for (auto flag : {&Attack::no_frame,&Attack::wrong_part,&Attack::wrong_call}) {
        Attack a;
        a.*flag=true;
        auto partial=land(hud,m,a);
        MHF_CHECK(partial && !partial->impact.point);
    }
    m.store32(list+4,human);
    MHF_CHECK(!land(hud,m,{}));
    m.store32(list+4,0);
    MHF_CHECK(!land(hud,m,{0xfffffffcu}));
    MHF_CHECK(!land(hud,m,{monster}));
    // Losing a projectile coordinate does not change the attacker.
    m.store32(sp+16,0x7fc00000u);
    hit=land(hud,m,{});
    MHF_CHECK(hit && !hit->impact.point);
    m.store32(sp+16,std::bit_cast<unsigned>(120.f));
    settings[1].changed(0);
    MHF_CHECK(land(hud,m,{cat}));
    settings[1].changed(1);
    MHF_CHECK(!land(hud,m,{cat}));
    MHF_CHECK(land(hud,m,{}));
}

void ownership(Memory &m) {
    Hud hud;
    hud.enabled=true;
    hud.tuning.only_mine=1;
    MHF_CHECK(land(hud,m,{}));
    MHF_CHECK(!land(hud,m,{remote}));
    m.store8(sys+0x26,0);
    MHF_CHECK(!land(hud,m,{}));
    MHF_CHECK(land(hud,m,{remote}));
    m.store8(sys+0x26,6);
    MHF_CHECK(!land(hud,m,{}));
    m.store8(sys+0x26,2);
    m.store32(*map::mh_player_manager,0);
    MHF_CHECK(!land(hud,m,{}));
    m.store32(*map::mh_player_manager,manager);
    m.store32(manager+0x10,cat);
    MHF_CHECK(!land(hud,m,{cat}));
    MHF_CHECK(!land(hud,m,{}));
    m.store32(manager+0x10,human);
}

void online(Memory &m) {
    Hud h;
    auto rows = h.options();
    MHF_CHECK(rows.size()==6 && rows.back().setting=="damageSpread");
    Attack hit;
    hit.early=true;
    hit.critical=true;
    hit.part=3;
    hit.amount=19;
    m.store8(monster+0x39e,0);
    MHF_CHECK(!land(h,m,hit));
    rows[0].changed(1);
    auto shot=land(h,m,hit);
    MHF_CHECK(shot && shot->amount==19 && shot->projectile && shot->impact.point &&
              shot->grade.zone==Zone::weak && shot->grade.roll==Roll::positive);
    auto peer=hit;
    peer.source=remote;
    MHF_CHECK(land(h,m,peer));
    rows[1].changed(1);
    MHF_CHECK(!land(h,m,peer));
    MHF_CHECK(land(h,m,hit));
    // Every hunter index can be local, including when a different hunter
    // controls this monster. Ownership can change without a menu change.
    for (unsigned i=0; i<4; ++i) {
        m.store8(sys+0x26,static_cast<std::uint8_t>(i));
        m.store16(human+0x60,static_cast<std::uint16_t>(i));
        m.store32(manager+8+4*i,human);
        for (unsigned owner=0; owner<4; ++owner) {
            m.store8(monster+0x39e,static_cast<std::uint8_t>(owner));
            MHF_CHECK(land(h,m,hit).has_value()==(i!=owner));
            MHF_CHECK(land(h,m,{}));
        }
        m.store32(manager+8+4*i,0);
    }
    init(m);
    m.store8(monster+0x39e,0);
    rows[1].changed(0);
    auto hammer=hit;
    hammer.melee=true;
    m.store8(human+0x62,2);
    auto melee=land(h,m,hammer);
    MHF_CHECK(melee && !melee->projectile && melee->impact.point && melee->grade.zone==Zone::weak);
    m.store8(human+0x62,6);
    for (auto flag : {&Attack::wrong_box,&Attack::wrong_part,&Attack::no_frame,&Attack::wrong_call,
                      &Attack::not_skipped,&Attack::bad_return,&Attack::wrong_thread,&Attack::delayed,&Attack::toggle,
                      &Attack::wrong_slot,&Attack::wrong_stack,&Attack::handoff}) {
        Attack bad=hit;
        bad.*flag=true;
        MHF_CHECK(!land(h,m,bad));
    }
    for (int amount : {0,-1,32768}) {
        auto bad=hit;
        bad.amount=amount;
        MHF_CHECK(!land(h,m,bad));
    }
    hit.amount=128;
    const auto capped=land(h,m,hit);
    MHF_CHECK(capped && capped->amount==100);
    for (const Address who : {cat,cat2}) {
        peer.source=who;
        MHF_CHECK(!land(h,m,peer));
    }
    m.store32(box+0x10,3);
    MHF_CHECK(!land(h,m,hit));
    m.store32(box+0x10,0);
    m.store8(monster+0x39e,255);
    MHF_CHECK(!land(h,m,hit));
    m.store8(monster+0x39e,0);
    m.store32(monster+0x64,2);
    MHF_CHECK(!land(h,m,hit));
    m.store32(monster+0x64,1);
    m.store8(monster+0xd6,4);
    MHF_CHECK(!land(h,m,hit));
    m.store8(monster+0xd6,3);
    m.store32(list,0);
    MHF_CHECK(!land(h,m,hit));
    m.store32(list,monster);
    rows[0].changed(0);
    MHF_CHECK(!land(h,m,hit));
}

void repeated_contacts(Memory &m) {
    Hud h;
    h.enabled=true;
    h.tuning.only_mine=1;
    for (unsigned i=0; i<248; ++i) {
        const Address a=i%2 ? cat : human;
        MHF_CHECK(land(h,m,{a},100+i*1000).has_value()==(a==human));
    }
}
} // namespace

int main() {
    mhf::psp::RuntimeOptions options;
    if (hd) options.ram_size = 64u * 1024u * 1024u;
    mhf::psp::Runtime rt(options);
    MHF_CHECK(valid(rt.memory(),0x0a100000,16) == hd);
    MHF_CHECK(!valid(rt.memory(),0x0bfffffc,8));
    MHF_CHECK(!probe::Entry::readable(rt.memory(),0x0bfffffc,8));
    init(rt.memory());
    solo(rt.memory());
    ownership(rt.memory());
    online(rt.memory());
    repeated_contacts(rt.memory());
    return mhf::test::finish("mhp3_filter");
}
