// SPDX-License-Identifier: GPL-3.0-or-later
// Test both copies' single HUD with synthetic actor records and dispatch calls.
#include "damage.hpp"
#include "check.hpp"
#include "overlay/menu.hpp"
#include <bit>

namespace {
using namespace mhf::mhp3::damage;
Hud hud;
constexpr bool hd = *map::mh_damage_observe >= 0x0a000000u;
constexpr Address target = hd ? 0x0a310000 : 0x09010000, hunter = 0x09012000, cat = 0x09013000, box = 0x09014000;
constexpr Address counter = target + 0x1ec + 3 * 2, hp = target + 0x246;
constexpr Address view = *map::mh_damage_view, area = *map::mh_damage_area;
Context fixture(Memory &m) {
    m.store32(*map::mh_game_sys,0x09040000);
    m.store32(*map::mh_player_manager,0x09041000);
    m.store8(0x09040026,0);
    m.store32(0x09041008,hunter);
    m.store8(area,3);
    m.store8(target+0xd6,3);
    m.store16(hp,100);
    m.store16(target+0x288,300);
    m.store32(*map::mh_damage_monsters,target);
    m.store32(target+4,0);
    m.store8(target+0x62,24);
    m.store16(counter,0);
    m.store32(0x088310a8,0x08872000);
    m.store32(0x088320a8,0x08873000);
    m.store32(hunter,0x08831000);
    m.store32(cat,0x08832000);
    m.store16(cat+0x60,1);
    m.store32(box+0x14,hunter);
    const auto put = [&](Address p, float f) { m.store32(p,std::bit_cast<std::uint32_t>(f)); };
    put(target+0x88,-500.f);
    for (auto j : {0u,5u,10u,15u}) put(view+4*j,1.f);
    put(view+0x80,1.f);
    put(view+0x94,1.75f);
    put(view+0xac,-1.f);
    Context c{};
    c.gpr[2]=37;
    c.gpr[4]=c.gpr[19]=target;
    c.gpr[5]=3;
    c.gpr[18]=box;
    c.gpr[20]=hunter;
    c.gpr[29]=0x09300000;
    c.gpr[31]=*map::mh_damage_return_pc;
    return c;
}

void calculation_fields() {
    Calculation frame;
    Context c{};
    c.gpr[29]=1024;
    frame.observe(c,100,0,{0,0,16});
    MHF_CHECK(!frame.matches(c,102));
    c.gpr[29]-=16;
    MHF_CHECK(frame.matches(c,102) && !frame.matches(c,99) && !frame.matches(c,50101));
    Context other=c;
    MHF_CHECK(!frame.matches(other,102));
    c.fpr[5]=.45f;
    c.fpr[6]=1.25f;
    c.set_fpr_bits(7,45);
    c.gpr[8]=0x08800001;
    frame.observe(c,104,1,{1,5,6});
    frame.observe(c,105,2,{3,7,0});
    frame.observe(c,106,3,{5,8,45});
    frame.observe(other,107,4,{1,5,6});
    MHF_CHECK(frame.sample[1].a==4500 && frame.sample[1].b==12500);
    MHF_CHECK(frame.sample[2].a==45 && frame.sample[3].a==-1 && !frame.sample[4].seen);
    MHF_CHECK(c.fpr[5]==.45f && c.gpr[8]==0x08800001);
    frame.observe(c,110,0,{0,0,16});
    MHF_CHECK(!frame.sample[1].seen && !frame.sample[2].seen);
}

void melee_observations() {
    // A different slot order must still resolve. A similar but displaced or
    // duplicate instruction cannot be substituted when the mapping is built.
    std::array<Site,14> layout{{{0,0,16}, {7,5,8,4}, {3,0,0,454},
                                    {7,2,0,468}, {1,21,20,627}, {2,1,0,444},
                                    {2,0,21,410}, {1,25,2,446}, {1,24,1,445}}};
    const auto sites = MeleeSites::find(layout);
    MHF_CHECK(sites.ready() && sites.raw == 3 && sites.blunt == 8);
    layout[9] = layout[8];
    MHF_CHECK(!MeleeSites::find(layout).ready());
    layout[9] = {};
    ++layout[8].before;
    MHF_CHECK(!MeleeSites::find(layout).ready());
    --layout[8].before;

    Context c{};
    c.gpr[29]=0x09300010;
    Calculation f;
    f.observe(c,100,0,layout[0]);
    c.gpr[29]-=16;
    c.gpr[5]=2;
    f.observe(c,110,1,layout[1]);
    const auto attack = [&](unsigned cut, unsigned blunt, float scale, bool hammer=false, float weight=1.f) {
        c.set_fpr_bits(0,cut);
        f.observe(c,115,2,layout[2]);
        c.gpr[2] = cut;
        f.observe(c,116,3,layout[3]);
        c.fpr[25]=hammer ? 0.f : weight;
        c.fpr[24]=hammer ? weight : 0.f;
        c.fpr[2]=static_cast<float>(cut)/100.f;
        c.fpr[1]=static_cast<float>(blunt)/100.f;
        f.observe(c,117,7,layout[7]);
        f.observe(c,118,8,layout[8]);
        c.fpr[0]=c.fpr[25]*c.fpr[2];
        c.fpr[1]*=c.fpr[24];
        f.observe(c,119,5,layout[5]);
        c.fpr[23]=scale;
        c.fpr[21]=scale*std::max(c.fpr[0],c.fpr[1]);
        f.observe(c,120,6,layout[6]);
        f.observe(c,121,4,layout[4]);
        return f.melee_zone(c,130,2,sites);
    };
    MHF_CHECK(attack(60,60,.6f) == 60 && f.sample[8].a == 0);
    MHF_CHECK(attack(33,35,1.05f) == 33);
    MHF_CHECK(attack(33,35,1.f,true) == 35);
    MHF_CHECK(attack(44,42,1.2f) == 44);
    MHF_CHECK(attack(45,45,.7f) == 45);
    MHF_CHECK(attack(45,44,1.f) == 45 && attack(44,45,1.f,true) == 45);
    // Royal Ludroth head and sponge. Two hits from the hammer trace
    // had adjusted products of 0.3500 and 0.2520 respectively.
    MHF_CHECK(attack(42,50,.7f,true) == 50 && f.sample[sites.adjusted].b == 3500);
    MHF_CHECK(attack(45,42,.6f,true) == 42 && f.sample[sites.adjusted].b == 2520);
    MHF_CHECK(attack(42,50,.7f) == 42 && attack(45,42,.6f) == 45);
    f.sample[sites.blunt].a = 1000;
    f.sample[sites.compare].a = 420;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
    f.sample[sites.blunt].a = 0;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
    MHF_CHECK(attack(42,50,.75f,true) == 50);
    f.sample[sites.cut].a = -1;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
    f.sample[sites.cut].a = 0;
    f.sample[sites.compare].b = -1;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
    MHF_CHECK(attack(0,0,1.f) == -1 && attack(80,80,0.f) == -1);
    MHF_CHECK(attack(50,50,1.f) == 50);
    MHF_CHECK(attack(50,50,1.f,false,1.13f) == 50 && f.sample[sites.compare].b == 5650);
    MHF_CHECK(attack(33,35,.7875f,false,1.13f) == 33);
    MHF_CHECK(attack(33,35,.7875f,true,1.13f) == 35);
    MHF_CHECK(attack(44,44,1.f,false,1.13f) == 44);
    MHF_CHECK(attack(45,45,1.f,false,.8f) == 45);
    MHF_CHECK(attack(45,44,1.f,false,1.13f) == 45);
    MHF_CHECK(attack(42,50,1.f,false,1.13f) == 42);
    MHF_CHECK(attack(50,50,1.f,false,0.f) == -1);
    MHF_CHECK(attack(50,50,1.f,false,1.13f) == 50);
    f.sample[sites.cut].a = 10000;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
    f.sample[sites.cut].a = 11300;
    f.sample[sites.blunt].a = 11300;
    f.sample[sites.compare].a = 5650;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
    MHF_CHECK(attack(60,60,.6f) == 60);
    MHF_CHECK(f.melee_zone(c,130,3,sites) == -1 && f.melee_zone(c,50101,2,sites) == -1);
    const auto other = c;
    MHF_CHECK(f.melee_zone(other,130,2,sites) == -1);
    for (unsigned j=1;j<=8;++j) {
        auto altered=f;
        altered.sample[j]={};
        MHF_CHECK(altered.melee_zone(c,130,2,sites) == -1);
    }
    f.sample[sites.adjusted].b+=10;
    MHF_CHECK(f.melee_zone(c,130,2,sites) == -1);
}

void hammer_evidence() {
    std::array<Site,14> layout{{{0,0,144,810},{7,5,8,4},{1,26,0,626},{3,0,0,621},
        {2,1,0,620},{1,21,20,627},{7,2,0,468},{3,0,0,454},{1,25,2,446},{1,24,1,445},
        {2,1,0,444},{2,0,21,410},{1,20,0,131},{4,21,0,6}}};
    const auto ms=MeleeSites::find(layout);
    const auto ss=ShotSites::find(layout);
    Context c{};
    const auto run=[&](float power, int weapon, int bad, int group=-1, int action=-1) {
        c.gpr[29]=512;
        Calculation f;
        f.observe(c,10,0,layout[0]);
        c.gpr[29]-=144;
        c.gpr[5]=1;
        c.fpr[21]=.504f;
        c.fpr[20]=power;
        f.observe(c,11,5,layout[5]);
        c.fpr[0]=.504f*power;
        c.fpr[26]=2.2f;
        f.observe(c,12,2,layout[2]);
        f.sample[1]={true,1,-1};
        f.sample[8]={true,0,4500};
        f.sample[9]={true,10000,4200};
        f.sample[10]={true,4200,0};
        f.sample[11]={true,10000,5040};
        f.sample[13]={true,389116,-1};
        if (bad==1) f.sample[5].repeated=true;
        if (bad==2) f.sample[12].seen=true;
        if (bad==3) f.sample[1].a=0;
        if (bad==4) f.sample[2].b+=50;
        if (bad==5) f.sample[8].a=10000;
        return f.hammer_penalty(c,bad==6 ? 51000 : 14,1,weapon,ms,ss,group,action);
    };
    MHF_CHECK(run(31.5f,2,0) && run(11.25f,2,0));
    for (const float n : {15.f,20.f,42.f,31.50001f,11.24999f}) MHF_CHECK(!run(n,2,0));
    for (int i=1;i<=6;++i) MHF_CHECK(!run(31.5f,2,i));
    for (int i : {1,4,6}) MHF_CHECK(!run(31.5f,i,0));
    for (const int action : {3,6,18,4,14,19}) {
        const float power = (action==4 || action==19) ? 67.5f : action==14 ? 30.f : 15.f;
        MHF_CHECK(run(power,2,0,4,action));
        MHF_CHECK(!run(power,2,0,3,action));
        MHF_CHECK(!run(power,2,0,4,0));
        MHF_CHECK(!run(power,6,0,4,action));
        MHF_CHECK(!run(std::nextafter(power,0.f),2,0,4,action));
        MHF_CHECK(!run(std::nextafter(power,100.f),2,0,4,action));
        for (int bad=1;bad<=6;++bad) MHF_CHECK(!run(power,2,bad,4,action));
        for (float normal : {10.f,20.f,40.f,42.f,90.f}) MHF_CHECK(!run(normal,2,0,4,action));
    }
    MHF_CHECK(!run(15.f,2,0,4,4) && !run(30.f,2,0,4,3) && !run(67.5f,2,0,4,14));
    // A spin and its upswing can have opposite outcomes. Use only the
    // current contact. 67.5 on a spin and 7.5 on an upswing cannot match.
    MHF_CHECK(!run(67.5f,2,0,4,18) && !run(7.5f,2,0,4,19));
    MHF_CHECK(!run(15.f,2,0,4,19) && !run(57.f,2,0,4,19));
    MHF_CHECK(!run(67.5f,2,0,-1,19) && !run(67.5f,2,0,4,20));
    // HD English, two hunts. Normal spin follow-ups and the heavy
    // stationary charge gave powers 10 and 76 in the 0% control.
    for (const int action : {16,18}) {
        const float reduced = action == 16 ? 57.f : 7.5f;
        MHF_CHECK(run(reduced,2,0,4,action));
        for (int other : {-1,0,1,3,4,6,14,16,18,19,46,53})
            if (other != action) MHF_CHECK(!run(reduced,2,0,4,other));
        MHF_CHECK(!run(reduced,2,0,-1,action) && !run(reduced,2,0,3,action));
        MHF_CHECK(!run(reduced,6,0,4,action));
        for (int bad=1;bad<=6;++bad) MHF_CHECK(!run(reduced,2,bad,4,action));
        for (float n : {10.f,20.f,76.f,std::nextafter(reduced,0.f),std::nextafter(reduced,100.f)})
            MHF_CHECK(!run(n,2,0,4,action));
    }
    MHF_CHECK(!run(15.f,2,0,4,16) && run(15.f,2,0,4,18));
}

void status_checks(Memory &m) {
    using namespace mhf::psp::damage_display;
    fixture(m);
    Hud panel;
    panel.enabled=true;
    m.store16(target+0x252,180);
    auto sample=[&](unsigned decay,unsigned elapsed,unsigned hp_now,Clock now) {
        m.store16(target+0x254,static_cast<std::uint16_t>(decay));
        m.store16(target+0x256,static_cast<std::uint16_t>(elapsed));
        m.store16(hp,static_cast<std::uint16_t>(hp_now));
        panel.poll_status(m,now);
    };
    auto draw=[&](Clock now) {
        std::vector<Sprite> sprites;
        panel.paint(sprites,camera(m,1.8f),now,1.8f,MHF_FONT_DIR);
        return sprites;
    };
    for (int style : {Tuning::classic_mode,Tuning::modern}) {
        panel.adjust(&Tuning::style,style);
        const auto before=panel.poison_painted();
        m.store16(target+0x23c,173);
        sample(283,0,117,10000);
        m.store16(target+0x23c,0);
        sample(300,1,100,43000);
        MHF_CHECK(draw(43000).empty());
        sample(300,2,95,76000);
        auto spr=draw(76000);
        MHF_CHECK(spr.size()==1 && panel.poison_painted()==before+1);
        if (spr.size()!=1) continue;
        if (style==Tuning::classic_mode) MHF_CHECK(spr[0].pixels==classic::art().digits[2][5]);
        else MHF_CHECK(std::any_of(spr[0].pixels->begin(),spr[0].pixels->end(),
            [](std::uint32_t px){ return (px>>24)>220 && ((px>>16)&255)>230 && ((px>>8)&255)<170; }));
        auto dim=draw(251500);
        MHF_CHECK(dim.size()==1 && dim[0].alpha<spr[0].alpha && dim[0].alpha>.4f);
        auto lit=draw(427000);
        MHF_CHECK(lit.size()==1 && lit[0].alpha>.95f);
        MHF_CHECK(panel.poison_painted()==before+1);
        m.store8(target+0xd6,4);
        sample(300,13,95,448000);
        MHF_CHECK(draw(448000).empty());
        m.store8(target+0xd6,3);
    }
    panel.clear();
    sample(300,60,100,10000);
    sample(300,61,100,43000);
    sample(300,62,95,76000);
    sample(300,62,95,78000);
    MHF_CHECK(draw(78000).size()==1); // repeated polls of one drop do not duplicate it
    panel.adjust(&Tuning::only_mine,1);
    sample(300,61,80,100000);
    sample(300,62,75,133000);
    MHF_CHECK(draw(133000).empty());
    panel.adjust(&Tuning::only_mine,0);
    sample(1,0,60,200000);
    sample(300,0,55,233000); // buildup decay reset, not poisoned
    sample(300,1,50,266000);
    sample(300,2,50,299000); // a counter boundary cannot create damage
    sample(300,3,45,332000); // unrelated HP loss outside the boundary
    MHF_CHECK(draw(332000).empty());
    sample(300,61,40,365000);
    sample(300,62,35,699000); // stale interval
    MHF_CHECK(draw(699000).empty());
    panel.clear();
    sample(300,1801,30,750000);
    m.store16(target+0x252,300);
    sample(300,0,25,783000);
    MHF_CHECK(draw(783000).size()==1);
    panel.clear();
    sample(300,61,25,810000);
    sample(300,62,20,843000);
    auto painted=panel.poison_painted();
    std::vector<Sprite> sprites;
    panel.paint(sprites,{},843000,1.8f,MHF_FONT_DIR);
    MHF_CHECK(sprites.empty() && panel.poison_painted()==painted);
    MHF_CHECK(draw(876000).size()==1 && panel.poison_painted()==painted+1);
    m.store16(target+0x254,0); m.store16(target+0x256,0);
    m.store16(target+0x23c,0); m.store16(target+0x252,0);
    PoisonWatch w;
    StatusSample s{target,16,3,300,100,0,180,300,61,true};
    const auto observe=[&](Clock time) { return w.sample(0,s,time,Hud::poison_boundary); };
    observe(33000);
    w.account(target,21,34000);
    s.hp=72; s.counter=62;
    auto delta=observe(66000);
    MHF_CHECK(delta.poison==7 && delta.direct==21 && delta.taken==28);
    MHF_CHECK(!observe(66001).poison);
    s.counter=121;
    observe(99000);
    w.account(target,5,100000);
    s.hp=67; s.counter=122;
    MHF_CHECK(!observe(132000).poison); // a direct hit accounts for all the loss
    s.counter=181;
    observe(165000);
    s.hp=62; s.counter=182; s.species++;
    MHF_CHECK(!observe(198000).poison);
    s.counter=240;
    observe(231000);
    s.hp=59; s.counter=243;
    MHF_CHECK(observe(264000).poison==3); // short polling gap across 241->242
    s.hp=54; s.counter=302;
    MHF_CHECK(!observe(297000).poison); // discontinuity
    s.hp=50; s.counter=0; s.active=false;
    MHF_CHECK(!observe(330000).poison); // end away from any tick
    s.counter=2; s.hp=45; s.active=true;
    MHF_CHECK(observe(363000).poison==5);
    // Dose replay with 120 Hz polling, including identical intermediate samples.
    // The last reduction clears the status. No synthetic timer or backfill.
    w.clear();
    s={target,16,3,1800,1406,173,180,283,0,false};
    constexpr Clock start=1000000;
    observe(start);
    unsigned ticks=0, paid=0;
    for (unsigned i=1; i<=1802; ++i) {
        const auto time=start+i*33333u;
        s.counter=i==1802 ? 0 : i;
        s.buildup=0;
        s.timer=300;
        s.active=i!=1802;
        if (i==1802) s.threshold=300;
        if (i==1 || i==1155 || i==1202) {
            w.account(target,17,time-100);
            s.hp-=17;
        }
        if (i%60==2) s.hp-=5;
        for (unsigned j=0; j<4; ++j) {
            const auto change=observe(time+j*8333u);
            ticks+=unsigned(change.poison>0);
            paid+=change.poison;
        }
    }
    MHF_CHECK(ticks==31 && paid==155);
}
void affinity_observations() {
    // No hit-zone selector is required for the marker.
    std::array<Site,14> layout{{{0,0,16}, {7,5,8,4}, {1,21,20,627},
                                    {1,20,0,131}, {4,21,0,6}}};
    const auto sites = MeleeSites::find(layout);
    MHF_CHECK(sites.affinity_ready() && !sites.ready() && sites.uses(3) && sites.uses(4));
    layout[5] = layout[3];
    MHF_CHECK(!MeleeSites::find(layout).affinity_ready());
    layout[5] = {};
    Context c{};
    Calculation f;
    const auto sample = [&](float multiplier) {
        c.gpr[29] = 0x09300010;
        f.observe(c,100,0,layout[0]);
        c.gpr[29] -= 16;
        c.fpr[27] = .75f;
        c.fpr[21] = .261f;
        c.fpr[20] = 35.f;
        f.observe(c,101,2,layout[2]);
        c.fpr[20] = 28.f;
        c.fpr[0] = multiplier;
        f.observe(c,102,3,layout[3]);
        c.fpr[21] = 4.568f;
        f.observe(c,103,4,layout[4]);
        c.gpr[5] = 2;
        f.observe(c,104,1,layout[1]);
        return f.affinity_sign(c,105,2,sites);
    };
    MHF_CHECK(sample(1.25f) == 1 && f.sample[3].a == 280000);
    MHF_CHECK(f.affinity_sign(c,105,3,sites) == 0 && f.affinity_sign(c,50101,2,sites) == 0);
    const auto other = c;
    MHF_CHECK(f.affinity_sign(other,105,2,sites) == 0);
    for (unsigned i=1;i<=4;++i) {
        auto altered = f;
        altered.sample[i] = {};
        MHF_CHECK(altered.affinity_sign(c,105,2,sites) == 0);
        auto missing = layout;
        missing[i] = {};
        MHF_CHECK(!MeleeSites::find(missing).affinity_ready());
    }
    f.observe(c,106,3,layout[3]);
    MHF_CHECK(f.affinity_sign(c,107,2,sites) == 0);
    MHF_CHECK(sample(.75f) == -1);
    MHF_CHECK(sample(1.f) == 0);
    MHF_CHECK(sample(1.24999f) == 0 && f.sample[3].b == 12500);
    MHF_CHECK(sample(.75001f) == 0 && f.sample[3].b == 7500);
    MHF_CHECK(sample(1.25f) == 1);
    ++c.gpr[29];
    MHF_CHECK(f.affinity_sign(c,108,2,sites) == 0);
    c.gpr[29] = 0x09300010;
    f.observe(c,110,0,layout[0]);
    c.gpr[29] -= 16;
    MHF_CHECK(f.sign == 0 && f.affinity_sign(c,111,2,sites) == 0);
}

void shot_observations() {
    // Reject ambiguous operands, including duplicate readings of the shot multiplier.
    constexpr std::array<Site,14> layout{{{0,0,144,810},{7,5,8,4},{1,26,0,626},
        {3,0,0,621},{2,1,0,620},{1,21,20,627},{7,2,0,468},{3,0,0,454},
        {1,25,2,446},{1,24,1,445},{2,1,0,444},{2,0,21,410},{1,20,0,131},{4,21,0,6}}};
    constexpr auto m=MeleeSites::find(layout);
    constexpr auto s=ShotSites::find(layout);
    static_assert(s.ready(m) && s.uses(2) && s.uses(3) && s.uses(4));
    auto repeated=layout;
    repeated[6]=layout[s.scale];
    MHF_CHECK(!ShotSites::find(repeated).ready(m));
    Context c{};
    Calculation frame;
    const auto read=[&] { return frame.shot(c,130,1,m,s); };
    const auto fire=[&](float fraction, float power, float scale, float roll=0.f) {
        c.gpr[29]=0x09300000;
        frame.observe(c,100,0,layout[0]);
        c.gpr[29]-=144;
        const auto observe=[&](unsigned slot) { frame.observe(c,110,slot,layout[slot]); };
        c.fpr[20]=power;
        c.fpr[27]=.75f;  // an unrelated value is never a negative marker
        if (roll!=0.f) {
            c.fpr[0]=roll;
            observe(m.affinity);
            c.fpr[20]*=roll;
        }
        c.fpr[21]=fraction;
        observe(m.product);
        c.fpr[0]=c.fpr[20]*fraction;
        c.fpr[26]=scale;
        observe(s.scale);
        c.fpr[21]=c.fpr[0]*scale;
        c.set_fpr_bits(0,0);
        observe(s.extra);
        observe(s.compare);
        observe(m.final_value);
        c.gpr[5]=1;
        observe(m.part);
        return read();
    };
    // Same displayed 5 on head and mane, distinct percentages. No dependence
    // on monster species, slot, hunter power, or a particular quest multiplier.
    for (int value : {25,30,40,44,45,50,95,100}) {
        const auto r=fire(static_cast<float>(value)/100.f,9.f,1.3f);
        MHF_CHECK(r.check==ShotReading::good && r.percent==value && r.sign==0);
        MHF_CHECK(r.roll==ShotReading::absent);
    }
    MHF_CHECK(fire(.5f,9.f,1.3f).percent==50 && frame.sample[s.scale].b==45000);
    MHF_CHECK(frame.sample[m.final_value].a==58500);
    MHF_CHECK(fire(.45f,9.f,1.3f).percent==45 && frame.sample[m.final_value].a==52650);
    MHF_CHECK(frame.bowgun_path(6,m) && frame.bowgun_path(4,m));
    MHF_CHECK(!frame.bowgun_path(7,m) && !frame.bowgun_path(2,m));
    for (unsigned i : {m.raw,m.converted,m.cut,m.blunt,m.compare,m.adjusted}) {
        auto other=frame;
        other.sample[i].seen=true;
        MHF_CHECK(!other.bowgun_path(6,m));
    }
    for (unsigned i : {m.part,m.product,m.final_value,s.scale,s.extra,s.compare}) {
        auto other=frame;
        other.sample[i]={};
        MHF_CHECK(other.shot(c,130,1,m,s).percent==-1);
        other=frame;
        other.sample[i].repeated=true;
        MHF_CHECK(other.shot(c,130,1,m,s).percent==-1);
    }
    MHF_CHECK(fire(.44f,36.f,.6f,1.25f).sign==1 && read().percent==44);
    MHF_CHECK(fire(.45f,36.f,1.3f,.75f).sign==-1 && read().percent==45);
    MHF_CHECK(fire(.45f,36.f,1.f,1.24999f).sign==0);
    MHF_CHECK(fire(.5f,9.f,1.3f,1.25f).sign==1);
    MHF_CHECK(frame.shot(c,130,2,m,s).sign==0 && frame.shot(c,50101,1,m,s).percent==-1);
    const auto copy=c;
    MHF_CHECK(frame.shot(copy,130,1,m,s).sign==0);
    frame.sample[m.affinity].a+=5000;
    MHF_CHECK(read().roll==ShotReading::mismatch && read().sign==0 && read().percent==50);
    frame.sample[m.affinity].repeated=true;
    MHF_CHECK(read().roll==ShotReading::ambiguous && read().sign==0);
    MHF_CHECK(fire(.5f,9.f,1.3f,1.25f).roll==ShotReading::confirmed);
    frame.sample[s.extra].a=3;
    MHF_CHECK(read().percent==-1 && read().sign==1 && read().check==ShotReading::mixed);
    frame.sample[s.extra].a=0;
    frame.sample[m.final_value].a+=100;
    MHF_CHECK(read().percent==-1 && read().check==ShotReading::calculation);
    MHF_CHECK(fire(.449f,9.f,1.3f).percent==-1);
    MHF_CHECK(fire(1.2f,9.f,1.3f).percent==-1);
    MHF_CHECK(fire(.5f,0.f,1.3f).percent==-1);
    MHF_CHECK(fire(.5f,9.f,1.3f).sign==0);
}

void events(Memory &m) {
    Hud h;
    auto c=fixture(m);
    MHF_CHECK(!h.number(m,c,100));
    h.enabled=true;
    auto a=h.number(m,c,100);
    MHF_CHECK(a && a->amount==37 && a->grade==Grade{} && a->point && a->point->at(1)==100.f);
    m.store32(*map::mh_damage_monsters,0);
    for (unsigned kind : {0u,1u,64u,65u,74u,75u,255u}) {
        m.store8(target+0x62,static_cast<std::uint8_t>(kind));
        MHF_CHECK(h.number(m,c,101).has_value()==(kind>=1 && kind<=64));
    }
    m.store32(*map::mh_damage_monsters,target);
    m.store8(target+0x62,67);
    MHF_CHECK(h.number(m,c,102));
    m.store8(target+0x62,75);
    MHF_CHECK(!h.number(m,c,103));
    m.store8(target+0x62,24);
    c.gpr[2]=0;
    MHF_CHECK(!h.number(m,c,101));
    c.gpr[2]=0xffffffff;
    MHF_CHECK(!h.number(m,c,101));
    c.gpr[2]=90;
    h.begin(m,c,200,true);
    m.store16(counter,32);
    m.store16(hp,82);
    a=h.number(m,c,210);
    MHF_CHECK(a && a->amount==18);
    h.begin(m,c,220,true);
    m.store16(counter,40);
    a=h.number(m,c,230);
    MHF_CHECK(a && a->amount==8);
    h.begin(m,c,240,true);
    MHF_CHECK(!h.number(m,c,250));
    m.store16(counter,65534);
    h.begin(m,c,260,true);
    m.store16(counter,3);
    a=h.number(m,c,270);
    MHF_CHECK(a && a->amount==5);
    h.begin(m,c,280,true);
    m.store16(hp,0xfffe);
    a=h.number(m,c,290);
    MHF_CHECK(a && a->amount==82);
    m.store16(hp,100);
    h.begin(m,c,300,true);
    m.store16(hp,90);
    MHF_CHECK(!h.number(m,c,60000));
    h.begin(m,c,60010,true);
    m.store8(area,4);
    m.store8(target+0xd6,4);
    MHF_CHECK(!h.number(m,c,60020));
    m.store8(area,5);
    MHF_CHECK(!h.number(m,c,60030));
    c.gpr[4]=0xfffffff0;
    MHF_CHECK(!h.number(m,c,60040));
    c=fixture(m);
    h.clear();
    h.tuning.only_mine=1;
    MHF_CHECK(!h.number(m,c,70));
    const auto run = [&](bool combat) {
        m.store16(hp,100);
        h.begin(m,c,100,combat);
        m.store16(hp,63);
        return h.number(m,c,110);
    };
    MHF_CHECK(run(true));
    MHF_CHECK(!run(false));
    m.store32(*map::mh_damage_monsters,0);
    MHF_CHECK(!run(true));
    m.store32(*map::mh_damage_monsters,target);
    m.store32(target+4,4);
    MHF_CHECK(!run(true));
    m.store32(target+4,0);
    m.store32(0x088310a8,0);
    MHF_CHECK(!run(true));
    m.store32(0x088310a8,0x08872000);
    h.begin(m,c,200,true);
    auto changed=c;
    m.store16(hp,50);
    MHF_CHECK(!h.number(m,changed,202));
    c.gpr[5]=8;
    MHF_CHECK(!run(true));
    c.gpr[5]=3;
    h.begin(m,c,200,true);
    m.store16(hp,51);
    c.gpr[29]+=512;
    MHF_CHECK(!h.number(m,c,202));
    c.gpr[29]-=512;
    h.clear();
    MHF_CHECK(run(true));
    m.store8(0x09040026,1);
    MHF_CHECK(!run(true)); // nobody in slot one
    m.store8(0x09040026,0);
    m.store32(box+0x14,cat);
    MHF_CHECK(!run(true));
    c.gpr[20]=cat;
    MHF_CHECK(!run(true));
    m.store16(cat+0x60,0);
    MHF_CHECK(!run(true));
    c=fixture(m);
    h.sample(m,c,2,0);
    c.gpr[29]+=16;
    a=run(true);
    MHF_CHECK(a && a->grade==Grade{});
    h.sample(m,c,900,0);
    h.begin(m,c,19000,true);
    m.store16(hp,33);
    a=h.number(m,c,19010);
    MHF_CHECK(a && a->grade==Grade{});
    MHF_CHECK(camera(m,1.8f));
    m.store32(view+0x80,0);
    MHF_CHECK(camera(m,1.8f));
    m.store32(view+60,0);
    MHF_CHECK(!camera(m,1.8f));
}

// A counter change on its own must make a visible number, even when none
// of the optional observations for ownership, hit zone or affinity ran.
void neutral_counter(Memory &m) {
    mhf::overlay::MenuRenderer renderer(MHF_FONT_DIR);
    for (int style : {Tuning::classic_mode, Tuning::modern}) {
        auto c = fixture(m);
        c.gpr[20] = 0;
        Hud h;
        h.enabled = true;
        h.tuning.style = style;
        h.begin(m, c, 100, true);
        m.store16(counter, 9);
        auto hit = h.number(m, c, 110);
        MHF_CHECK(hit && hit->amount == 9 && hit->grade == Grade{});
        if (!hit) continue;
        h.submit(*hit);
        mhf::overlay::SongPanel panel;
        h.paint(panel.hint_sprites, camera(m, 0.f), 60'110, 0.f, MHF_FONT_DIR);
        MHF_CHECK(panel.hint_sprites.size() == 1);
        std::vector<std::uint32_t> pixels;
        MHF_CHECK(renderer.render_song_panel(panel, 0, 0, 0, 0, 960, 544, pixels));
        MHF_CHECK(std::any_of(pixels.begin(), pixels.end(), [](std::uint32_t px) {
            return (px >> 24u) >= 128 && (px & 0xffffffu) != 0;
        }));
        panel.hint_sprites.clear();
        h.paint(panel.hint_sprites, camera(m, 0.f), hit->born + h.tuning.lifetime(), 0.f, MHF_FONT_DIR);
        MHF_CHECK(panel.hint_sprites.empty());
    }
}

void contact_probe(Memory &m) {
    auto c=fixture(m);
    const auto put = [&](Address at, Point p) {
        for (unsigned i=0;i<3;++i) m.store32(at+4*i,std::bit_cast<unsigned>(p[i]));
    };
    const auto sp=c.gpr[29], buf=sp+16u;
    const Address part_rec=0x09021000, pc=*map::mh_damage_return_pc;
    const Point candidate{180.f,70.f,-490.f};
    put(hunter+0x80,{90.f,0.f,-500.f});
    put(target+0x80,{700.f,0.f,-500.f});
    put(buf,candidate);
    // The measured layout passes the vector through t1 at entry only.
    auto incoming=c;
    incoming.gpr[4]=box;
    incoming.gpr[5]=target;
    incoming.gpr[6]=hunter;
    incoming.gpr[8]=incoming.gpr[21]=part_rec;
    incoming.gpr[9]=buf;
    incoming.gpr[31]=pc+6530u*4;
    probe::Entry entry;
    const auto capture=[&](const Context &in) {
        c=in;
        entry.enter(m,c,100);
        c.gpr[29]-=144;
        c.gpr[31]=pc;
        c.gpr[4]=target;
        c.gpr[5]=3;
        c.gpr[9]=0;
    };
    const auto result=[&] { return entry.resolve(m,c,110,144,810,pc); };
    using Status=probe::Result;
    MHF_CHECK(result().status==Status::missing);
    capture(incoming);
    MHF_CHECK(result().point==candidate);
    m.store32(buf+12,0x7fc00000u);
    MHF_CHECK(result().point==candidate);
    auto other=c;
    MHF_CHECK(!entry.resolve(m,other,110,144,810,pc).point);
    MHF_CHECK(!entry.resolve(m,c,99,144,810,pc).point);
    MHF_CHECK(!entry.resolve(m,c,50101,144,810,pc).point);
    MHF_CHECK(!entry.resolve(m,c,110,160,810,pc).point);
    MHF_CHECK(!entry.resolve(m,c,110,144,809,pc).point);
    ++c.gpr[29];
    MHF_CHECK(result().status==Status::call);
    --c.gpr[29];
    ++c.gpr[21];
    MHF_CHECK(result().status==Status::actors);
    --c.gpr[21];
    m.store32(box+0x14,cat);
    MHF_CHECK(result().status==Status::actors);
    m.store32(box+0x14,hunter);
    put(buf,{101.f,0.f,-500.f});
    MHF_CHECK(result().status==Status::changed);
    put(buf,{5000.f,0.f,-500.f});
    capture(incoming);
    MHF_CHECK(result().status==Status::range);
    put(buf,{});
    capture(incoming);
    MHF_CHECK(result().status==Status::buffer);
    m.store32(buf,0x7fc00000u);
    capture(incoming);
    MHF_CHECK(!result().point);
    put(buf,candidate);
    for (unsigned reg : {4u,5u,6u,8u,9u,29u,31u}) {
        auto bad=incoming;
        bad.gpr[reg]+=4;
        capture(bad);
        MHF_CHECK(!result().point);
    }
    auto bad=incoming;
    bad.gpr[29]=0xfffffffcu;
    capture(bad);
    MHF_CHECK(result().status==Status::missing);
    std::swap(incoming.gpr[5],incoming.gpr[6]);
    put(target+0x80,{700.f,.00001f,-500.f});
    capture(incoming);
    MHF_CHECK(result().point==candidate);
    // Scoped shots can originate well outside melee reach.
    put(hunter+0x80,{-3100.f,0.f,-500.f});
    const auto bullet=[&] { return entry.resolve(m,c,110,144,810,pc,true); };
    MHF_CHECK(result().status==Status::range && bullet().point==candidate);
    put(target+0x80,{7000.f,0.f,-500.f});
    MHF_CHECK(bullet().status==Status::range);
    put(target+0x80,{700.f,0.f,-500.f});
    put(buf,{0.f,20.f,-500.f});
    MHF_CHECK(bullet().status==Status::changed);
    put(buf,candidate);
    m.store32(box+0x14,cat);
    MHF_CHECK(bullet().status==Status::actors);
    m.store32(box+0x14,hunter);
    put(hunter+0x80,{});
    MHF_CHECK(bullet().status==Status::shooter);
    put(target+0x80,{0.f,0.f,-500.f});
}

void shot_placement(Memory &m) {
    fixture(m);
    const auto cam=camera(m,1.8f);
    MHF_CHECK(cam);
    if (!cam) return;
    // Impact at the reticle and lifted body approximately 1/4 screen apart.
    const Point center{0.f,0.f,-500.f}, root{265.f,0.f,-500.f};
    {
        Hit h{{100,5,root,{},{}},{},{probe::Result::contact,center},false,true};
        MHF_CHECK(h.project(*cam,240.f,110)==cam->screen(center,240.f));
        auto pan=*cam;
        pan.view[12]=-600.f;
        MHF_CHECK(!h.project(pan,240.f,120));
        MHF_CHECK(h.project(*cam,240.f,130)==cam->screen(center,240.f));
        h.projected=false;
        h.impact={probe::Result::contact,Point{700.f,0.f,-500.f}};
        MHF_CHECK(h.project(*cam,240.f,150)==cam->screen(root,240.f));
        MHF_CHECK(h.impact.status==probe::Result::outside);
        MHF_CHECK(h.project(pan,240.f,160)==pan.screen(root,240.f));
        h.melee_origin=center;
        h.impact={probe::Result::missing};
        MHF_CHECK(h.project(*cam,240.f,170)==cam->screen(root,240.f));
        h.point.reset();
        MHF_CHECK(!h.project(*cam,240.f,180));
    }
}

void melee_placement(Memory &m) {
    fixture(m);
    const auto cam = camera(m, 1.8f);
    MHF_CHECK(cam);
    if (!cam) return;
    const Point source{0.f, 0.f, -500.f};
    Hit h{{100, 5, Point{40.f, 0.f, -500.f}, {}, {}}, source};
    MHF_CHECK(h.project(*cam,240.f,100) == cam->screen(*h.point,240.f));
    // High and lateral contacts use the unlifted world point. A pan cannot
    // make an existing number jump back to the visible hunter or body.
    for (const Point pos : {Point{260.f,0.f,-500.f}, Point{0.f,181.f,-500.f}}) {
        Hit measured=h;
        measured.impact={probe::Result::contact,pos};
        MHF_CHECK(measured.project(*cam,240.f,100)==cam->screen(pos,240.f));
        Camera away=*cam;
        away.view[12]=1200.f;
        MHF_CHECK(!measured.project(away,240.f,110));
        MHF_CHECK(measured.project(*cam,240.f,120)==cam->screen(pos,240.f));
    }
    // If already off-screen on arrival, choose the old estimate for life.
    Hit fallback=h;
    fallback.impact={probe::Result::contact,Point{520.f,0.f,-500.f}};
    MHF_CHECK(fallback.project(*cam,240.f,100)==cam->screen(*h.point,240.f));
    MHF_CHECK(fallback.impact.status==probe::Result::outside);
    Camera back=*cam;
    back.view[12]=-40.f;
    MHF_CHECK(fallback.project(back,240.f,120)==back.screen(*h.point,240.f));
    // Royal Ludroth turning away. At x=400 the root is at 90% of the
    // picture. As the camera pans through x=500 it leaves the picture.
    for (float x : {400.f, 499.f, 500.f, 501.f, 1000.f, -900.f}) {
        h.point = Point{x, 0.f, -500.f};
        auto p = h.project(*cam,240.f,100);
        MHF_CHECK(p && std::abs((*p)[0] - (x > 0.f ? 288.f : 192.f)) < .01f);
        MHF_CHECK(p && (*p)[1] == 136.f);
    }
    // No hunter evidence, or both snapshots off-screen. No edge labels.
    h.melee_origin.reset();
    MHF_CHECK(!h.project(*cam,240.f,100));
    h.melee_origin = Point{-720.f, 0.f, -500.f};
    MHF_CHECK(!h.project(*cam,240.f,100));
    h.point = source;
    MHF_CHECK(h.project(*cam,240.f,100) == cam->screen(source,240.f));
    h.point = Point{0.f, 0.f, 100.f};
    h.melee_origin = source;
    auto p = h.project(*cam,240.f,100);
    MHF_CHECK(p && (*p)[0] == 240.f && (*p)[1] < 136.f);
    h.point = Point{500.f, 0.f, -500.f};
    Camera pan = *cam;
    pan.view[12] = 8.f;
    p = h.project(pan,240.f,100);
    MHF_CHECK(p && (*p)[0] > 288.f && (*p)[0] < 293.f);

    mhf::overlay::MenuRenderer renderer(MHF_FONT_DIR);
    for (const int style : {Tuning::classic_mode, Tuning::modern}) {
        Hud overlay_test;
        overlay_test.enabled = true;
        overlay_test.tuning.style = style;
        for (const int width : {960, 1280}) {
            const float aspect = static_cast<float>(width) / 544.f;
            for (const int size : {30,100,300}) {
                for (const Roll roll : {Roll::positive,Roll::negative}) {
                    overlay_test.clear();
                    overlay_test.tuning.size = size;
                    h.grade = {Zone::normal, roll};
                    h.amount = 108;
                    h.point = Point{860.f, 0.f, -500.f};
                    overlay_test.submit(h);
                    mhf::overlay::SongPanel panel;
                    overlay_test.paint(panel.hint_sprites,cam,60'100,aspect,MHF_FONT_DIR);
                    MHF_CHECK(panel.hint_sprites.size() == 4);
                    std::vector<std::uint32_t> pixels;
                    MHF_CHECK(renderer.render_song_panel(panel,0,0,0,0,width,544,pixels));
                    bool ink = false, clipped = false;
                    for (std::size_t i = 0; i < pixels.size(); ++i) {
                        if ((pixels[i] >> 24u) < 64) continue;
                        ink = true;
                        const auto col = i % static_cast<unsigned>(width);
                        clipped |= col == 0 || col+1 == static_cast<unsigned>(width) ||
                                   i < static_cast<unsigned>(width) || i + static_cast<unsigned>(width) >= pixels.size();
                    }
                    MHF_CHECK(ink && !clipped);
                }
            }
        }
        // Two consecutive one-damage blows in a tail combo need separate slots.
        overlay_test.clear();
        overlay_test.tuning.size = 100;
        h.amount = 1;
        h.grade = {};
        overlay_test.submit(h);
        h.born = 300'100;
        overlay_test.submit(h);
        std::vector<Sprite> pair;
        overlay_test.paint(pair,cam,360'100,1.8f,MHF_FONT_DIR);
        MHF_CHECK(pair.size() == 2);
        if (pair.size() == 2) {
            const auto mid = [](const Sprite &s) { return ScreenPoint{s.x + .5f*s.size, s.y + .5f*s.size}; };
            const auto a = mid(pair[0]), b = mid(pair[1]);
            MHF_CHECK(std::hypot(a[0]-b[0], a[1]-b[1]) > 6.f);
        }
        h.born = 100;
    }
}

Context poison_store(Memory &m) {
    auto c=fixture(m);
    c.gpr[16]=target;
    c.gpr[17]=0x09024002; // halfword-aligned poison profile
    c.gpr[2]=5;
    c.gpr[4]=60;
    c.gpr[5]=1;
    c.gpr[6]=61;
    m.store16(c.gpr[17]+6,1800);
    m.store16(c.gpr[17]+12,5);
    m.store16(c.gpr[17]+14,60);
    m.store8(0x09040026,1);
    m.store32(target+0x64,1);
    m.store8(target+0x39d,0);
    m.store8(target+0x39e,0);
    m.store16(target+0x252,180);
    m.store16(target+0x256,61);
    m.store16(target+0xc4e,5);
    m.store8(target+0xc50,0);
    m.store8(target+0xc70,2);
    return c;
}

void guest_poison(Memory &m) {
    Hud panel;
    auto c=poison_store(m);
    panel.poison_tick(m,c,100);
    MHF_CHECK(panel.hits().empty());
    panel.enabled=true;
    Clock time=200;
    const auto try_tick=[&](const Context &ctx) {
        panel.poison_tick(m,ctx,time++);
        MHF_CHECK(panel.hits().empty());
    };
    for (auto reg : {2,4,5,6,16,17}) {
        auto bad=c;
        bad.gpr[reg]=0xffffffffu;
        try_tick(bad);
    }
    m.store8(target+0x39d,1); try_tick(c);
    m.store8(target+0x39d,0);
    m.store8(target+0x39e,4); try_tick(c);
    m.store8(target+0x39e,0);
    m.store8(target+0xc70,0); try_tick(c);
    m.store8(target+0xc70,2);
    m.store16(target+0xc4e,3); try_tick(c);
    m.store16(target+0xc4e,5);
    m.store32(*map::mh_damage_monsters,0); try_tick(c);
    m.store32(*map::mh_damage_monsters,target);
    m.store8(area,4); try_tick(c);
    m.store8(area,3);
    panel.poll_status(m,300);
    panel.poison_tick(m,c,400);
    MHF_CHECK(m.load16(hp)==100 && m.load16(target+0x256)==61 && m.load16(target+0xc4e)==5);
    MHF_CHECK(panel.hits().size()==1 && panel.hits()[0].amount==5 && panel.hits()[0].poison_actor==target);
    m.store16(hp,69); // aggregate HP update includes other damage
    m.store16(target+0x256,62);
    panel.poll_status(m,33000);
    std::vector<Sprite> out;
    panel.paint(out,camera(m,1.8f),43000,1.8f,MHF_FONT_DIR);
    MHF_CHECK(out.size()==1 && panel.poison_painted()==1 && panel.hits().size()==1);
    // A delayed status clear can leave this same store running every frame.
    panel.adjust(&Tuning::only_mine,1);
    c.gpr[6]=1801;
    m.store16(target+0x256,1801);
    panel.poison_tick(m,c,50000);
    MHF_CHECK(panel.hits().empty());
    panel.adjust(&Tuning::only_mine,0);
    time=51000;
    for (int i=0;i<6;++i) try_tick(c);
    // New application, different native period and a low-HP cap.
    m.store8(target+0xc50,1);
    m.store16(target+0x252,0); // remote status with no local buildup threshold
    m.store16(target+0x256,31);
    c.gpr[6]=31;
    m.store16(c.gpr[17]+14,30);
    c.gpr[4]=30;
    m.store16(hp,3);
    panel.poison_tick(m,c,83000);
    panel.poll_status(m,83500);
    panel.poison_tick(m,c,84000);
    MHF_CHECK(panel.hits().size()==1 && panel.hits()[0].amount==3);
    // After a handoff, only the actual measured loss counts on the owner.
    panel.clear();
    c=poison_store(m);
    m.store8(target+0x39e,1);
    m.store8(target+0x39d,1);
    panel.poll_status(m,100000);
    panel.poison_tick(m,c,100001);
    MHF_CHECK(panel.hits().empty());
    m.store16(hp,97);
    m.store16(target+0x256,62);
    panel.poll_status(m,133000);
    MHF_CHECK(panel.hits().size()==1 && panel.hits()[0].amount==3);

    // Change ownership twice between polls. Only the guest's scheduled
    // amount is known for this tick, even if a larger HP update arrives.
    m.store16(target+0x256,121);
    panel.poll_status(m,166000);
    m.store8(target+0x39e,0);
    m.store8(target+0x39d,0);
    c.gpr[6]=121;
    panel.poison_tick(m,c,167000);
    MHF_CHECK(panel.hits().size()==2 && panel.hits()[1].amount==5);
    m.store8(target+0x39e,1);
    m.store8(target+0x39d,1);
    m.store16(hp,60);
    m.store16(target+0x256,122);
    panel.poll_status(m,199000);
    MHF_CHECK(panel.hits().size()==2);
    m.store16(target+0x256,181);
    panel.poll_status(m,232000);
    m.store16(hp,56);
    m.store16(target+0x256,182);
    panel.poll_status(m,265000);
    MHF_CHECK(panel.hits().size()==3 && panel.hits()[2].amount==4);
}

void dispatch(mhf::psp::Runtime &rt) {
    using mhf::psp::Program;
    const Address p=*map::mh_damage_observe, q=*map::mh_damage_return_pc;
    const Program task{"mhp3_ovl_game_task",0,0,{},{},p-256,p+256,1};
    const Program sub{"mhp3_ovl_game_sub",0,0,{},{},q-512,q+256,2};
    const Program other{"other_scene",0,0,{},{},p-256,p+256,3};
    rt.add_overlay(task); rt.add_overlay(sub); rt.add_overlay(other);
    MHF_CHECK(rt.activate_overlay(task.overlay_id) && rt.activate_overlay(sub.overlay_id));
    register_hooks<hud>(rt);
    auto &m=rt.memory();
    auto c=fixture(m);
    auto options=hud.options();
    MHF_CHECK(options.size()==6 && !options[0].value && !options[1].value);
    MHF_CHECK(options[2].label=="Number style" && options[2].detail.empty());
    MHF_CHECK(options[2].choices[0].label=="Classic" && options[2].choice_index()==0);
    MHF_CHECK(options[2].choices[1].label=="Modern" && options[3].value==100);
    MHF_CHECK(options[3].min==30 && options[3].max==300 && options[4].value==900 && options[5].value==80);
    for (std::size_t i=1;i<options.size();++i) MHF_CHECK(options[i].shown_with==options[0].setting);
    const auto call = [&](const char *name) {
        const auto f=rt.find_hook(name);
        MHF_CHECK(f);
        if (f) f(rt,c);
    };
    const auto draw = [&](bool positive, bool correct=true) {
        hud.clear();
        m.store16(hp,100);
        const auto read = [&](unsigned slot) {
            call(("mh_p3_read_"+std::to_string(slot)).c_str());
        };
        c.gpr[29]=0x09300000;
        read(0);
        c.gpr[29]-=probe::Entry::frame_bytes;
        c.gpr[2]=40;
        read(melee_sites.raw);
        c.set_fpr_bits(0,40);
        read(melee_sites.converted);
        c.fpr[2]=.40f;
        c.fpr[1]=positive ? .50f : .40f;
        c.fpr[25]=0.f;
        c.fpr[24]=1.f;
        read(melee_sites.cut);
        read(melee_sites.blunt);
        c.fpr[0]=0.f;
        read(melee_sites.compare);
        c.fpr[23]=1.f;
        c.fpr[21]=c.fpr[1];
        read(melee_sites.adjusted);
        c.fpr[20]=50.f;
        read(melee_sites.product);
        c.fpr[0]=correct ? (positive ? 1.25f : .75f) : 1.f;
        read(melee_sites.affinity);
        c.fpr[21]=37.f;
        read(melee_sites.final_value);
        read(melee_sites.part);
        c.gpr[2]=37;
        call("mh_p3_begin");
        m.store16(hp,63);
        call("mh_p3_number");
        MHF_CHECK(m.load16(hp)==63 && c.gpr[2]==37 && c.gpr[4]==target);
        std::vector<Sprite> out;
        hud.paint(out,camera(m,1.8f),rt.now_us()+40'000,1.8f,MHF_FONT_DIR);
        return out;
    };
    MHF_CHECK(draw(true).empty());
    options[0].changed(1);
    for (int style : {Tuning::classic_mode,Tuning::modern}) {
        options[2].changed(style);
        const auto pos=draw(true), neg=draw(false);
        MHF_CHECK(pos.size()==3 && neg.size()==3);
        if (pos.size()==3 && neg.size()==3) {
            const auto center=[](const Sprite &v){return v.y+.5f*v.size;};
            MHF_CHECK(center(pos[0])<center(pos[1]) && center(neg[0])>center(neg[1]));
            MHF_CHECK(pos[1].pixels!=neg[1].pixels && pos[0].pixels!=neg[0].pixels);
        }
        MHF_CHECK(draw(false,false).size()==2);
    }
    options[0].changed(0); options[0].changed(1);
    MHF_CHECK(hud.options()[2].choice_index()==1);
    options[1].changed(1);
    MHF_CHECK(draw(true).size()==3);
    c.gpr[31]+=4;
    MHF_CHECK(draw(true).empty());
    options[1].changed(0);
    MHF_CHECK(draw(true).size()==2);
    // Exercise both installed observers in sequence. A game that owns
    // the monster reaches the original notification and must get one number.
    const auto online = [&](bool owner) {
        hud.clear();
        c = fixture(m);
        m.store32(target+0x64,1);
        m.store8(target+0x39e,owner ? 0 : 1);
        c.gpr[4]=box;
        c.gpr[5]=hunter;
        c.gpr[6]=target;
        c.gpr[8]=c.gpr[21]=0x09022002;
        m.store8(c.gpr[21]+8,3);
        c.gpr[9]=c.gpr[29]+16;
        c.gpr[31]=q+4*probe::Entry::parent_words;
        call("mh_p3_read_0");
        c.gpr[29]-=probe::Entry::frame_bytes;
        m.store32(c.gpr[29]+4,owner ? 0 : 1);
        c.gpr[29]-=32;
        m.store32(c.gpr[29]+24,HunterResult::continuation);
        c.gpr[18]=target;
        c.gpr[19]=0;
        c.gpr[2]=17;
        call("mh_p3_online_value");
        c.gpr[29]+=32;
        c.gpr[31]=HunterResult::continuation;
        c.gpr[18]=box;
        c.gpr[19]=target;
        c.gpr[2]=0;
        call("mh_p3_online_exit");
        if (owner) {
            MHF_CHECK(hud.hits().empty());
            c.gpr[31]=q;
            c.gpr[4]=target;
            c.gpr[5]=3;
            call("mh_p3_begin");
            m.store16(counter,17);
            m.store16(hp,63); // a larger simultaneous loss
            c.gpr[18]=17;
            call("mh_p3_number");
        }
        std::vector<Sprite> out;
        hud.paint(out,camera(m,1.8f),rt.now_us()+40'000,1.8f,MHF_FONT_DIR);
        MHF_CHECK(out.size()==2*hud.hits().size());
        return hud.hits().size()==1 ? hud.hits()[0].amount : 0;
    };
    options[1].changed(1);
    // Prefer measured HP when this client runs the monster, even if the
    // scaled result and part counter agree. Only a verified skip predicts.
    MHF_CHECK(online(true)==37);
    MHF_CHECK(online(false)==17);
    MHF_CHECK(online(true)==37);
    hud.clear();
    c=poison_store(m);
    call("mh_p3_poison_tick");
    MHF_CHECK(hud.hits().empty()); // strict filter is still enabled
    options[1].changed(0);
    call("mh_p3_poison_tick");
    MHF_CHECK(hud.hits().empty()); // no replay when the filter changes
    c.gpr[6]=121;
    m.store16(target+0x256,121);
    call("mh_p3_poison_tick");
    MHF_CHECK(hud.hits().size()==1 && hud.hits()[0].amount==5 && c.gpr[6]==121);
    options[0].changed(0);
    MHF_CHECK(hud.hits().empty());
    options[0].changed(1);
    c=fixture(m);
    MHF_CHECK(rt.activate_overlay(other.overlay_id));
    MHF_CHECK(draw(false).empty());
    hud.report();
}
}
int main() {
    mhf::psp::RuntimeOptions options;
    if (hd) options.ram_size = 64u * 1024u * 1024u;
    mhf::psp::Runtime rt(options);
    MHF_CHECK(valid(rt.memory(),0x0a100000,16) == hd);
    MHF_CHECK(!valid(rt.memory(),0x0bfffffc,8));
    MHF_CHECK(!probe::Entry::readable(rt.memory(),0x0bfffffc,8));
    calculation_fields();
    melee_observations();
    affinity_observations();
    hammer_evidence();
    status_checks(rt.memory());
    shot_observations();
    events(rt.memory());
    neutral_counter(rt.memory());
    contact_probe(rt.memory());
    shot_placement(rt.memory());
    melee_placement(rt.memory());
    dispatch(rt);
    guest_poison(rt.memory());
    return mhf::test::finish("mhp3_damage");
}
