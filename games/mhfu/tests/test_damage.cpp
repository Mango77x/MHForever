// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic health writes and a synthetic camera. No executable, ISO, GPU or save.
#include "damage/hud.hpp"
#include "overlay/menu.hpp"
#include "check.hpp"
#include <limits>

namespace {
using namespace mhf::mhfu::damage;
using Context = mhf::psp::Context;
constexpr std::uint32_t a = 0x08910000u, b = a + 0x8000u, atk = a + 0x1000u, box = a + 0x1100u;

Context compute(Memory &m, unsigned target, float hz, unsigned flags, unsigned raw = 37,
                unsigned part = 0, float mult = 1.f, unsigned sum = 0, unsigned hp = 100) {
    Context c{};
    c.gpr[31] = hit_return;
    c.gpr[4] = c.gpr[21] = atk;
    c.gpr[5] = 32;
    c.gpr[17] = raw;
    c.gpr[18] = box;
    c.gpr[19] = target;
    c.fpr[29] = hz;
    m.store8(atk + 0x2B, static_cast<std::uint8_t>(flags));
    m.store16(box + 6, static_cast<std::uint16_t>(part | 0x78u));
    m.store16(target + 0x2E4, static_cast<std::uint16_t>(hp));
    m.store16(target + 0x3B8 + 2 * part, static_cast<std::uint16_t>(sum ? sum : raw));
    m.store32(target + 0x384, std::bit_cast<std::uint32_t>(mult));
    return c;
}
Context write_context(unsigned target, int dealt = 37, int left = 63) {
    Context c{};
    c.gpr[21] = target;
    c.gpr[2] = static_cast<std::uint32_t>(left);
    c.gpr[10] = static_cast<std::uint32_t>(dealt);
    return c;
}
// Use the real host renderer to measure the final outlines. Exclude the
// translucent antialias fringe below 50% coverage, as in the spacing audit.
void modern_spacing_checks() {
    using namespace mhf::overlay;
    namespace spacing = mhf::mhfu::damage::modern_spacing;
    const auto fonts = std::filesystem::path(MHF_FONT_DIR);
    Memory m;
    Numbers n;
    n.enabled = true;
    n.tuning.style = Tuning::modern;
    constexpr unsigned actor=0x08820000,record=actor+4096,camera=actor+12288;
    const auto put = [&](unsigned at,float v) { m.store32(at,std::bit_cast<std::uint32_t>(v)); };
    put(record+0x30,-250.f); put(record+0x34,-100.f);
    put(record+0x38,-500.f); put(actor+0x208,-510.f);
    for (unsigned i : {0u,5u,10u,15u}) put(camera+0xb80+4*i,1.f);
    put(camera+0xc00,1.f); put(camera+0xc00+20,1.75f); put(camera+0xc00+44,-1.f);
    SongPanel group;
    auto &list = group.hint_sprites;
    auto generate = [&](int loss, bool weak, unsigned sign, int age) {
        n.clear();
        const auto raw = static_cast<unsigned>(loss);
        auto c=compute(m,actor,weak?.6f:.3f,sign,raw,0,1.f,raw,32767);
        n.computed(m,c,10);
        auto hp=write_context(actor,loss,32767-loss);
        hp.gpr[8]=record;
        n.capture(m,hp,20);
        list.clear();
        n.append(list,m,20+static_cast<Clock>(1000*age),camera,0.f,fonts);
    };
    Painter painter(fonts);
    MenuRenderer renderer(fonts);
    std::array<std::vector<std::uint32_t>,2> masks;
    std::vector<std::uint32_t> host, expected;
    constexpr float sc=1080.f/272.f, offset=(1920.f*272.f/1080.f-480.f)*.5f;
    // Reference gaps from the 100-pair rendering audit. Test against the
    // measured distribution independently of the runtime pair table.
    constexpr std::array<int,21> compact{5, 20, 33, 35, 36, 38, 50, 53, 55, 58, 60, 63, 68, 83, 85, 86, 88, 89, 93, 95, 98};
    int twos=0;
    for (int pair=0; pair<100; ++pair) {
        const int loss=pair<10 ? 100+pair : pair;
        generate(loss,pair%2==0,0,300);
        const auto run=spacing::fit(list,0,1920,1080,offset);
        const int count = pair<10 ? 3 : 2;
        MHF_CHECK(run.count==count && list.size()==static_cast<std::size_t>(count));
        if (run.count!=count) return;
        const auto last = static_cast<std::size_t>(count-1);
        const int w=static_cast<int>(std::lround(list[1].size*sc));
        for (std::size_t i=0; i<2; ++i) {
            const auto &glyph=list[last-1+i];
            painter.begin(masks[i],w,w,1.f);
            painter.image(0,0,static_cast<float>(w),glyph.pixels->data(),glyph.source_size);
            painter.end();
        }
        int gap=999;
        for (int y=0; y<w; ++y) {
            int l=w, r=-1;
            for (int x=0; x<w; ++x) {
                const auto pos=static_cast<std::size_t>(y*w+x);
                if ((masks[0][pos]>>24)>=128u) r=x;
                if ((masks[1][pos]>>24)>=128u) l=std::min(l,x);
            }
            if (r>=0 && l<w) gap=std::min(gap,run.x[last]-run.x[last-1]+l-r-1);
        }
        const bool narrow=std::find(compact.begin(),compact.end(),pair)!=compact.end();
        MHF_CHECK(gap==(narrow ? 2 : 3));
        if (gap==2) ++twos;
        if (pair==0 || pair==5 || pair==17 || pair==38 || pair==47 || pair==74 || pair==98) {
            MHF_CHECK(renderer.render_song_panel(group,0,0,0,0,1920,1080,host));
            painter.begin(expected,1920,1080,sc);
            for (std::size_t i=0; i<=last; ++i) {
                const auto &glyph=list[i];
                painter.image(static_cast<float>(run.x[i])/sc,glyph.y,glyph.size,
                              glyph.pixels->data(),glyph.source_size,glyph.alpha);
            }
            painter.end();
            MHF_CHECK(host==expected);
        }
    }
    MHF_CHECK(twos==21);
    // Test several mixed and repeated runs, including both critical signs.
    for (int loss : {105, 2038, 3874, 17438, 23883}) for (unsigned flag : {0u,64u,128u}) {
        const auto text=std::to_string(loss);
        generate(loss,flag!=0,flag,300);
        const std::size_t at=flag ? 1u : 0u;
        const auto run=spacing::fit(list,at,1920,1080,offset);
        MHF_CHECK(run.count==static_cast<int>(text.size()));
        if (run.count!=static_cast<int>(text.size())) return;
        for (std::size_t i=1; i<text.size(); ++i) {
            const int pair=(text[i-1]-'0')*10+text[i]-'0';
            const auto left=spacing::measure(*list[at+i-1].pixels,44);
            const auto right=spacing::measure(*list[at+i].pixels,44);
            const bool narrow=std::find(compact.begin(),compact.end(),pair)!=compact.end();
            MHF_CHECK(run.x[i]-run.x[i-1]==spacing::pitch(left,right,narrow?2:3));
        }
    }
    for (int size : {30,100,300}) for (int age : {0,60,210,300,850}) for (int loss : {1,17,38,74,105,174,3874,7474,17474}) {
        n.tuning.size=size;
        generate(loss,true,0x80,age);
        const int count=static_cast<int>(std::to_string(loss).size());
        MHF_CHECK(!list.empty() && list.front().source_size==96);
        if (count==1) { MHF_CHECK(list.size()==2 && !list[1].group.draw); continue; }
        const auto run=spacing::fit(list,1,1920,1080,offset);
        MHF_CHECK(run.count==count);
        const int dim=static_cast<int>(std::lround(list.back().size*sc));
        const float mid=.5f*static_cast<float>(run.x[0]+run.x[static_cast<std::size_t>(count-1)]+dim);
        MHF_CHECK(std::abs(mid-(list[1].group.anchor_x+offset)*sc)<=.501f);
    }
    // A nearby hit has its own marker and an independent anchor.
    n.tuning.size=100;
    generate(74,false,0,300);
    const auto original=spacing::fit(list,0,1920,1080,offset);
    const auto duplicate=list;
    list.insert(list.end(),duplicate.begin(),duplicate.end());
    MHF_CHECK(spacing::fit(list,0,1920,1080,offset).x==original.x);
    MHF_CHECK(spacing::fit(list,duplicate.size(),1920,1080,offset).x==original.x);
    list.resize(1);
    MHF_CHECK(spacing::fit(list,0,1920,1080,offset).count==0);
}

// A hit on a monster that another player's game runs: its damage is read, and nothing of the hit is left on the monster.
void online_checks() {
    Memory m;
    HitCall online;
    constexpr unsigned stack = 0x09F00000u, hunter = a + 0x2000u, zones = a + 0x1200u;
    const auto image = [&](unsigned at, unsigned size) {
        std::vector<std::uint8_t> bytes;
        for (unsigned i = 0; i < size; ++i) bytes.push_back(m.load8(at + i));
        return bytes;
    };
    for (unsigned i = 0; i < 0x700u; ++i) m.store8(a + i, static_cast<std::uint8_t>(i * 7u + 1u));
    m.store8(a + 0x1E8, 1);
    m.store8(a + 0x1E9, 1);
    m.store8(a + 0x6DB, 0);
    m.store16(a + 0x2E4, 100);
    m.store32(a + 0x384, std::bit_cast<std::uint32_t>(1.f));
    m.store8(atk + 0xF, 0);
    m.store8(atk + 0x2B, 0x80);
    m.store16(box + 6, 2);
    const auto at_test = [&] {
        Context c{};
        c.gpr[2] = 1;
        c.gpr[16] = zones;
        c.gpr[18] = box;
        c.gpr[19] = a;
        c.gpr[20] = hunter;
        c.gpr[21] = atk;
        c.gpr[29] = stack;
        c.fpr[29] = .45f;
        return c;
    };
    // The game goes on from the test with its damage in a0 and whether the hit is blocked in v1.
    const auto worked_out = [](Context c, int damage, bool blocked = false) {
        c.gpr[4] = static_cast<std::uint32_t>(damage);
        c.gpr[3] = blocked;
        return c;
    };
    MHF_CHECK(runs_elsewhere(m, a));

    // What the game notes for a hit it drops: the attack, and whether it stuns.
    auto expected = image(a, 0x700);
    for (unsigned i = 0; i < 4; ++i) expected[0x2F0 + i] = static_cast<std::uint8_t>(atk >> (8 * i));
    const auto marked = [&](unsigned stun, unsigned zone, unsigned mark, unsigned before) {
        m.store8(atk + 0x30, static_cast<std::uint8_t>(stun));
        m.store8(zones + 9, static_cast<std::uint8_t>(zone));
        m.store8(box + 0xB, static_cast<std::uint8_t>(mark));
        m.store16(atk + 0x28, static_cast<std::uint16_t>(before));
        auto c = at_test();
        online.open(m, c);
        MHF_CHECK(c.gpr[2] == 0);
        return static_cast<unsigned>(m.load16(atk + 0x28));
    };
    MHF_CHECK(marked(20, 50, 8, 0x11) == 0x2011 && marked(20, 50, 0, 0x2011) == 0x11);
    MHF_CHECK(marked(1, 50, 8, 0x11) == 0x11 && marked(0, 50, 0, 0x2011) == 0x2011);
    MHF_CHECK(image(a, 0x700) == expected);

    // The number is taken once, for the same target and call, and the game then leaves.
    const auto opened = [&] {
        auto c = at_test();
        online.open(m, c);
        MHF_CHECK(c.gpr[2] == 0);
        return c;
    };
    auto c = worked_out(opened(), 37);
    auto strike = online.take(m, c, hunter);
    MHF_CHECK(strike && strike->total == 37 && strike->target == a && strike->hp == 100 && strike->part == 2);
    MHF_CHECK(strike && strike->grade == classify(.45f, 0x80) && strike->owner == Owner::mine && c.gpr[3] == 1);
    c = worked_out(c, 37);
    MHF_CHECK(!online.take(m, c, hunter) && c.gpr[3] == 0);
    c = worked_out(opened(), 37);
    strike = online.take(m, c, b);
    MHF_CHECK(strike && strike->owner == Owner::other);
    c = worked_out(opened(), 37);
    strike = online.take(m, c, 0);
    MHF_CHECK(strike && strike->owner == Owner::unknown);
    for (int none : {0, -20}) { // healing: no number, but the game leaves all the same
        c = worked_out(opened(), none);
        MHF_CHECK(!online.take(m, c, hunter) && c.gpr[3] == 1);
    }
    c = worked_out(opened(), 37, true);
    MHF_CHECK(!online.take(m, c, hunter) && c.gpr[3] == 1);
    c = worked_out(opened(), 37);
    c.gpr[29] -= 64;
    MHF_CHECK(!online.take(m, c, hunter) && c.gpr[3] == 0);
    c = worked_out(opened(), 37);
    c.gpr[19] = b;
    MHF_CHECK(!online.take(m, c, hunter) && c.gpr[3] == 0);
    MHF_CHECK(image(a, 0x700) == expected);

    // Left as the game has it.
    const auto untouched = [&](unsigned v0) {
        const auto before = image(a, 0x1300);
        auto t = at_test();
        t.gpr[2] = v0;
        online.open(m, t);
        MHF_CHECK(t.gpr[2] == v0);
        t = worked_out(t, 37);
        MHF_CHECK(!online.take(m, t, hunter) && t.gpr[3] == 0 && image(a, 0x1300) == before);
    };
    m.store32(a + 0x2F0, 0);
    untouched(0); // a mod already let it through
    m.store8(a + 0x1E8, 0x1D);
    untouched(1);
    m.store8(a + 0x1E8, 1);
    m.store8(atk + 0xF, 1);
    untouched(1);
    m.store8(atk + 0xF, 0);
    m.store8(a + 0x6DB, 1);
    MHF_CHECK(!runs_elsewhere(m, a));
    untouched(1);
    m.store8(a + 0x6DB, 0);
    m.store8(a + 0x1E9, 0);
    MHF_CHECK(!runs_elsewhere(m, a) && !runs_elsewhere(m, a + 1) && !runs_elsewhere(m, 0));

    m.store8(a + 0x1E9, 1);
    for (unsigned at : {0x200u, 0x204u, 0x208u}) m.store32(a + at, std::bit_cast<std::uint32_t>(at == 0x208u ? -500.f : 0.f));
    const auto estimated = [&](unsigned raw, float mult, unsigned hp) {
        const auto s = Strike::read(m, compute(m, a, .45f, 0x80, raw, 2, mult, 500, hp), 0);
        MHF_CHECK(s && s->part == 2 && s->grade == classify(.45f, 0x80));
        const auto hit = s ? calculated_hit(m, *s, {}, 20) : Hit{};
        MHF_CHECK(hit.point && hit.born == 20);
        return hit.amount;
    };
    MHF_CHECK(estimated(37, 1.f, 100) == 37 && estimated(37, .5f, 100) == 18); // not the part's sum of 500
    MHF_CHECK(estimated(1, .1f, 100) == 1 && estimated(90, 2.f, 100) == 100);

    static unsigned slot;
    slot = hunter;
    for (const bool through : {false, true}) {
    const auto shown = [&](unsigned attacker, bool only_mine, bool on = true) {
        Numbers n;
        n.enabled = on;
        n.tuning.only_mine = only_mine;
        n.local_hunter = [](const Memory &) { return slot; };
        auto t = compute(m, a, .45f, 0);
        t.gpr[20] = attacker;
        if (through) {
            n.computed(m, t, 10); // a mod let the hit through
            MHF_CHECK(n.hits().empty());
            n.capture(m, write_context(a), 20);
        } else {
            auto hit = at_test();
            hit.gpr[20] = attacker;
            online.open(m, hit);
            hit = worked_out(hit, 37);
            n.show(m, online.take(m, hit, n.filtered_hunter(m)), online.point(hit), 10);
        }
        std::vector<Sprite> out;
        constexpr unsigned camera = 0x08823000u;
        const auto put = [&](unsigned at, float v) { m.store32(at, std::bit_cast<std::uint32_t>(v)); };
        for (unsigned i : {0u, 5u, 10u, 15u}) put(camera + 0xb80 + 4 * i, 1.f);
        put(camera + 0xc00, 1.f); put(camera + 0xc00 + 20, 1.75f); put(camera + 0xc00 + 44, -1.f);
        n.append(out, m, 60'000, camera, 0.f, std::filesystem::path(MHF_FONT_DIR));
        return out.size();
    };
    MHF_CHECK(shown(hunter, false) == 2 && shown(b, false) == 2 && shown(hunter, true) == 2);
    MHF_CHECK(shown(b, true) == 0 && shown(hunter, false, false) == 0);
    }
    // A becomes remote while two local contacts are pending. Its later HP
    // write loses the stale attribution, while B still resolves normally.
    Numbers n;
    n.enabled = true;
    n.tuning.only_mine = 1;
    n.local_hunter = [](const Memory &) { return slot; };
    for (const auto target : {a, b}) {
        m.store8(target + 0x1E9, 1);
        m.store8(target + 0x6DB, 1);
        auto t = compute(m, target, .5f, 0);
        t.gpr[20] = hunter;
        n.computed(m, t, 10);
    }
    m.store8(a + 0x6DB, 0);
    auto t = worked_out(opened(), 17);
    n.show(m, online.take(m, t, hunter), online.point(t), 20);
    m.store8(a + 0x6DB, 1);
    n.capture(m, write_context(a), 30);
    MHF_CHECK(n.hits().size() == 1 && n.hits()[0].amount == 17);
    n.capture(m, write_context(b), 30);
    MHF_CHECK(n.hits().size() == 2 && n.hits()[1].amount == 37);
}

// Local damage is measured once, even if several contacts share an HP write.
void measured_checks() {
    Memory m;
    m.store8(a + 0x1E9, 1);
    m.store8(a + 0x6DB, 1); // run here, as in every hunt alone
    const auto amounts = [&](auto &&play) {
        Numbers n;
        n.enabled = true;
        play(n);
        std::vector<int> out;
        for (const auto &h : n.hits()) out.push_back(h.amount);
        return out;
    };
    using List = std::vector<int>;
    const auto once = [&](Numbers &n) {
        n.computed(m, compute(m, a, .5f, 0x80), 10);
        n.capture(m, write_context(a), 20);
    };
    MHF_CHECK(amounts(once) == List{37});
    const auto twice = [&](Numbers &n) {
        n.computed(m, compute(m, a, .5f, 0, 10, 1), 10);
        n.computed(m, compute(m, a, .2f, 0, 5, 1, 1.f, 15), 11);
        n.capture(m, write_context(a, 15, 85), 20);
    };
    MHF_CHECK(amounts(twice) == List{15});
    const auto more = [&](Numbers &n) { // 20 more came from elsewhere
        n.computed(m, compute(m, a, .5f, 0, 10, 1), 10);
        n.capture(m, write_context(a, 30, 70), 20);
    };
    MHF_CHECK(amounts(more) == List{30});
    const auto none = [&](Numbers &n) {
        m.store16(a + 0x2E4, 100);
        n.capture(m, write_context(a, 12, 88), 20);
    };
    MHF_CHECK(amounts(none) == List{12});
    const auto last = [&](Numbers &n) {
        n.computed(m, compute(m, a, .5f, 0, 80, 1, 1.f, 0, 30), 10);
        n.capture(m, write_context(a, 80, -50), 20);
    };
    MHF_CHECK(amounts(last) == List{30});
    m.store8(a + 0x1E9, 0); // a hunter is hit
    MHF_CHECK(amounts([&](Numbers &n) { n.computed(m, compute(m, a, .5f, 0), 10); }).empty());

    // Drawn where it landed, if that is near the monster.
    const auto put = [&](unsigned at, float v) { m.store32(at, std::bit_cast<std::uint32_t>(v)); };
    put(a + 0x200, 10.f); put(a + 0x204, 20.f); put(a + 0x208, 30.f);
    const auto x = [&](std::optional<Point> landed) { return (*anchor(m, a, landed))[0]; };
    MHF_CHECK(x(Point{100.f, 0.f, 0.f}) == 100.f && x(Point{9000.f, 0.f, 0.f}) == 10.f && x(Point{}) == 10.f && x({}) == 10.f);
    HitCall call;
    Context c{};
    m.store8(a + 0x1E9, 1);
    m.store8(a + 0x6DB, 0);
    c.gpr[2] = 1;
    c.gpr[16] = a + 0x1200u;
    c.gpr[17] = a + 0x200;
    c.gpr[18] = box;
    c.gpr[19] = a;
    c.gpr[20] = b;
    c.gpr[21] = atk;
    c.gpr[29] = 0x09F00000u;
    call.open(m, c);
    MHF_CHECK(call.point(c) && (*call.point(c))[2] == 30.f && c.gpr[2] == 0);
    c.gpr[29] -= 16;
    MHF_CHECK(!call.point(c));
}

void match_checks() {
    static_assert(hit_return != 0u);
    Memory m;
    Pending p;
    const auto pos = classify(.45f, 0x88);
    const auto neg = classify(.44f, 0x41);
    MHF_CHECK(pos.zone == Zone::weak && pos.roll == Roll::positive);
    MHF_CHECK(neg.zone == Zone::normal && neg.roll == Roll::negative);
    MHF_CHECK(classify(std::nextafter(.45f, 0.f), 0).zone == Zone::normal);
    MHF_CHECK(classify(.45f, 0).roll == Roll::none);
    MHF_CHECK(classify(.71f, 0xC0).roll == Roll::unknown);
    MHF_CHECK(classify(std::numeric_limits<float>::infinity(), 0).zone == Zone::unknown);
    MHF_CHECK(classify(-.1f, 0x80).zone == Zone::unknown);
    const auto read = [&](const Context &c, Clock t=20) { p.read(m, c, t); };
    const auto take = [&](const Context &c, int loss=37, Clock t=80) { return p.consume(m, c, t, loss).grade; };
    const auto hp = write_context(a);
    read(compute(m, a, .45f, 0x80));
    read(compute(m, b, .18f, 0x40));
    MHF_CHECK(take(write_context(b)) == neg && take(hp) == pos);
    MHF_CHECK(take(hp) == Grade{});
    auto ctx = compute(m, a, .61f, 0x80);
    for (auto reg : {4, 5, 18, 19, 21, 31}) {
        auto bad = ctx;
        bad.gpr[reg] = 0u;
        read(bad);
        MHF_CHECK(take(hp) == Grade{});
    }
    read(ctx);
    MHF_CHECK(take(hp, 37, max_delay + 21) == Grade{});
    read(ctx);
    MHF_CHECK(take(hp, 37, 19) == Grade{});
    read(ctx);
    MHF_CHECK(take(write_context(a, 36, 64), 36) == Grade{});
    read(ctx);
    MHF_CHECK(take(write_context(a, 0, 100), 0) == Grade{} && take(hp) == Grade{});
    read(ctx);
    m.store16(a + 0x2E4, 102);
    MHF_CHECK(take(hp) == Grade{});
    read(compute(m, a, .60f, 0x80, 37, 0, 1.f, 42));
    MHF_CHECK(take(hp) == Grade{});
    read(compute(m, a, .60f, 0x80, 37, 0, 1.f, 37, 5));
    MHF_CHECK(take(write_context(a, 37, -32), 5) == pos);
    read(compute(m, a, .60f, 0x80, 37, 0, 1.f, 37, 5));
    MHF_CHECK(take(write_context(a, 33, 0), 5) == Grade{});
    // A quest can leave t2 unscaled. The HP update must still agree exactly
    // with the part's scaled damage, including the remaining-HP cap.
    read(compute(m, a, 1.44375f, 0x80, 86, 0, .95f));
    MHF_CHECK(take(write_context(a, 86, 19), 81) == pos);
    read(compute(m, a, 1.375f, 0x80, 44, 0, .95f));
    MHF_CHECK(take(write_context(a, 44, 59), 41) == pos);
    read(compute(m, a, 1.5f, 0, 72, 0, .95f, 72, 66));
    MHF_CHECK(take(write_context(a, 72, 0), 66) == classify(1.5f, 0));
    read(compute(m, a, .30f, 0x40, 72, 0, .95f, 72, 66));
    MHF_CHECK(take(write_context(a, 72, -2), 66) == neg);
    read(compute(m, a, .30f, 0, 44, 0, .95f));
    MHF_CHECK(take(write_context(a, 44, 59), 41) == classify(.3f, 0));
    read(compute(m, a, .45f, 0x80, 8, 0, 1.25f));
    MHF_CHECK(take(write_context(a, 8, 90), 10) == pos);
    read(compute(m, a, .45f, 0x80, 86, 0, .95f));
    MHF_CHECK(take(write_context(a, 81, 19), 81) == pos);
    read(compute(m, a, .45f, 0x80, 86, 0, .95f));
    MHF_CHECK(take(write_context(a, 0, 19), 81) == pos);
    read(compute(m, a, .45f, 0x80, 86, 0, .95f));
    MHF_CHECK(take(write_context(a, 85, 19), 81) == Grade{});
    read(compute(m, a, .45f, 0x80, 86, 0, .95f));
    MHF_CHECK(take(write_context(a, 86, 20), 80) == Grade{});
    read(compute(m, a, .45f, 0x80, 72, 0, .95f));
    MHF_CHECK(take(write_context(a, 72, 34), 66) == Grade{});
    read(compute(m, a, .45f, 0x80, 86, 0, .95f, 87));
    MHF_CHECK(take(write_context(a, 86, 19), 81) == Grade{});
    read(compute(m, a, .45f, 0x80, 86, 0, .95f));
    MHF_CHECK(take(write_context(a, 86, 20), 81) == Grade{});
    read(compute(m, a, .51f, 0x80, 5, 7, .5f));
    read(compute(m, a, .48f, 0x80, 5, 7, .5f, 10));
    MHF_CHECK(take(write_context(a, 10, 95), 5) == Grade{});
    read(compute(m, a, .51f, 0x80, 5, 7, .5f));
    read(compute(m, a, .48f, 0x80, 5, 7, .5f, 10));
    MHF_CHECK(take(write_context(a,5,95),5) == pos);
    read(compute(m, a, .51f, 0x80, 5, 7, .5f));
    read(compute(m, a, .48f, 0x40, 5, 6, .5f));
    const auto mixed = take(write_context(a,4,96),4);
    MHF_CHECK(mixed.zone == Zone::weak && mixed.roll == Roll::unknown);
    read(compute(m, a, .20f, 0x80, 1, 2, .3f));
    read(compute(m, a, .48f, 0x80, 1, 4, .3f));
    const auto shared = take(write_context(a,2,98),2);
    MHF_CHECK(shared.zone == Zone::unknown && shared.roll == Roll::positive);
    read(compute(m, a, .71f, 0, 37, 0, std::numeric_limits<float>::quiet_NaN()));
    MHF_CHECK(take(hp) == Grade{});
    read(compute(m, a, .50f, 0x80));
    p.clear();
    MHF_CHECK(take(hp) == Grade{});
}

// Fake entities in test RAM. The game host supplies its local_player function.
constexpr unsigned self = a+0x12000u, partner = a+0x16000u, slot = a+0x10000u;
std::uint32_t fake_local(const Memory &m) { return m.load32(slot); }
void source_checks() {
    Memory m;
    m.store32(slot, self);
    Pending q;
    const auto contact = [&](unsigned from, unsigned target, int total = 37) {
        auto c = compute(m, target, .77f, 0x80, 37, 0, 1.f, static_cast<unsigned>(total));
        c.gpr[20] = from;
        q.read(m, c, 5, fake_local(m));
    };
    const auto take = [&](unsigned target, int amount = 37, Clock time = 23) {
        return q.consume(m, write_context(target, amount, 100 - amount), time, amount);
    };
    MHF_CHECK(identify(m, 0, 0) == Owner::unknown);
    MHF_CHECK(identify(m, 4, 4) == Owner::unknown);
    MHF_CHECK(identify(m, self+1, self+1) == Owner::unknown);
    contact(self, a);
    contact(partner, b);
    auto theirs = take(b);
    auto ours = take(a);
    MHF_CHECK(ours.owner == Owner::mine && ours.visible(true) && ours.visible(false));
    MHF_CHECK(theirs.owner == Owner::other && !theirs.visible(true) && theirs.visible(false));
    MHF_CHECK(ours.grade == theirs.grade && ours.grade == classify(.77f, 0x80));
    MHF_CHECK(!take(a).visible(true));
    contact(self, a);
    MHF_CHECK(!take(a, 36).visible(true));
    contact(self, a);
    MHF_CHECK(!take(a, 37, max_delay + 6).visible(true));
    contact(self, a);
    contact(self, a, 74);
    MHF_CHECK(take(a, 74).visible(true));
    for (auto first : {self, partner, 0u}) {
        contact(first, a);
        contact(first == self ? partner : self, a, 74);
        const auto combined = take(a, 74);
        MHF_CHECK(combined.owner == Owner::mixed && combined.visible(false) && !combined.visible(true));
    }
    contact(self, a);
    m.store32(slot, partner); // resolve the attacker at contact, not at HP write
    MHF_CHECK(take(a).visible(true));
    contact(self, a);
    MHF_CHECK(!take(a).visible(true));
    m.store32(slot, self);

    Numbers n;
    n.enabled = true;
    n.local_hunter = &fake_local;
    std::vector<Sprite> out;
    const auto strike = [&](unsigned from, unsigned raw, int hp, int left, unsigned flags) {
        n.clear();
        auto c = compute(m, a, .72f, flags, raw, 0, .95f, raw, static_cast<unsigned>(hp));
        c.gpr[20] = from;
        n.computed(m, c, 10);
        n.capture(m, write_context(a, static_cast<int>(raw), left), 20);
        out.clear();
        n.append(out, m, 20, 0u, 0.f, MHF_FONT_DIR);
        return out.size();
    };
    MHF_CHECK(n.tuning.only_mine == 0);
    for (int style : {Tuning::modern, Tuning::classic_mode}) {
        n.tuning.style = style;
        n.tuning.only_mine = 1;
        MHF_CHECK(strike(self, 5, 100, 96, 0) == 1); // keep a 4 HP player hit
        MHF_CHECK(strike(partner, 5, 100, 96, 0) == 0);
        MHF_CHECK(strike(self, 90, 6, -79, 128) == 2); // positive crit with 6 HP left
        MHF_CHECK(strike(partner, 90, 6, -79, 128) == 0);
        MHF_CHECK(strike(self, 86, 100, 19, 64) == 3);
        MHF_CHECK(strike(partner, 86, 100, 19, 64) == 0);
        MHF_CHECK(strike(0, 86, 100, 19, 0) == 0);
        n.local_hunter = nullptr;
        MHF_CHECK(strike(self, 86, 100, 19, 0) == 0);
        n.tuning.only_mine = 0;
        MHF_CHECK(strike(0, 86, 100, 19, 0) == 2);
        n.local_hunter = &fake_local;
        MHF_CHECK(strike(partner, 86, 100, 19, 64) == 3);
    }
    n.adjust(&Tuning::only_mine, 1);
    MHF_CHECK(n.enabled && n.tuning.only_mine == 1);
    n.enabled = false;
    MHF_CHECK(strike(self, 5, 100, 96, 0) == 0);
}

Hud test_hud;

void dispatch_checks() {
    using namespace mhf::psp;
    static_assert(Hud::mapped());
    const Program sub{"mhfu_ovl_game_sub", 0, 0, {}, {}, hit_return - 16, hit_return + 32, 1};
    const auto probe = *map::mh_gathering_probe;
    const Program task{"mhfu_ovl_game_task", 0, 0, {}, {}, probe - 16, probe + 32, 3};
    const Program other{"different_scene", 0, 0, {}, {}, hit_return - 16, hit_return + 32, 2};
    Runtime rt;
    auto &m = rt.memory();
    rt.add_overlay(sub);
    rt.add_overlay(other);
    rt.add_overlay(task);
    MHF_CHECK(rt.activate_overlay(task.overlay_id));
    m.store32(*map::mh_game_sys, 0x09080000u);
    MHF_CHECK(rt.activate_overlay(sub.overlay_id));
    register_hooks<test_hud>(rt);
    const auto contact = rt.find_hook("mh_damage_contact");
    const auto write = rt.find_hook("mh_damage_write");
    const auto open = rt.find_hook("mh_damage_online_open");
    const auto take = rt.find_hook("mh_damage_online_take");
    MHF_CHECK(contact && write && open && take);
    if (!contact || !write || !open || !take) return;
    auto c = compute(m, a, .5f, 0x80);
    auto hp = write_context(a);
    const auto draw = [&] {
        contact(rt, c);
        write(rt, hp);
        std::vector<Sprite> sprites;
        test_hud.append(sprites, m, rt.now_us(), 0, 0.f, MHF_FONT_DIR);
        test_hud.clear();
        return sprites.size();
    };
    const auto options = test_hud.options();
    MHF_CHECK(options.size() == 6 && options[0].setting == "damageNumbers" && !options[0].value);
    for (std::size_t i = 1; i < options.size(); ++i)
        MHF_CHECK(options[i].shown_with == options[0].setting);
    MHF_CHECK(draw() == 0);
    m.store8(a + 0x1E9, 1);
    const auto begin = [&](unsigned dropped = 1) {
        auto t = c;
        t.gpr[2] = dropped;
        t.gpr[16] = a + 0x1200u;
        t.gpr[20] = self;
        t.gpr[29] = 0x09f00000u;
        open(rt, t);
        t.gpr[4] = 27;
        return t;
    };
    MHF_CHECK(begin().gpr[2] == 1); // master switch off
    options[0].changed(1);
    auto remote = begin();
    MHF_CHECK(remote.gpr[2] == 0);
    take(rt, remote);
    MHF_CHECK(remote.gpr[3] == 1 && test_hud.hits().size() == 1 && test_hud.hits()[0].amount == 27);
    take(rt, remote);
    MHF_CHECK(test_hud.hits().size() == 1 && m.load16(a + 0x2E4) == 100);

    // Disabling the HUD mid-call must still send a dropped hit to the blocked exit.
    remote = begin();
    options[0].changed(0);
    take(rt, remote);
    MHF_CHECK(remote.gpr[3] == 1 && test_hud.hits().empty());
    options[0].changed(1);
    remote = begin();
    m.store8(a + 0x6DB, 1);
    take(rt, remote);
    MHF_CHECK(remote.gpr[3] == 1 && test_hud.hits().empty());
    // The same target is now run here. Only the normal HP write may emit a number.
    auto local = begin(0);
    take(rt, local);
    MHF_CHECK(local.gpr[2] == 0 && local.gpr[3] == 0 && test_hud.hits().empty());
    MHF_CHECK(draw() == 3); // two digits and a critical marker
    MHF_CHECK(m.load16(a + 0x2E4) == 100 && c.gpr[31] == hit_return && hp.gpr[2] == 63);
    c.gpr[31] += 4;
    MHF_CHECK(draw() == 2); // unrelated caller, plain HP loss
    c.gpr[31] = hit_return;
    MHF_CHECK(rt.activate_overlay(other.overlay_id));
    MHF_CHECK(draw() == 2); // same address in a different scene
    options[1].changed(1);
    MHF_CHECK(draw() == 0); // unconfirmed source
    options[0].changed(0);
    MHF_CHECK(!test_hud.enabled);
}

void poison_checks() {
    using namespace mhf::psp;
    Runtime rt;
    auto &m = rt.memory();
    const auto probe = *map::mh_gathering_probe;
    const Program task{"mhfu_ovl_game_task", 0, 0, {}, {}, probe - 16, probe + 32, 1};
    rt.add_overlay(task);
    MHF_CHECK(rt.activate_overlay(task.overlay_id));
    register_hooks<test_hud, 0>(rt);
    MHF_CHECK(!rt.find_hook("mh_poison_before") && !rt.find_hook("mh_poison_after"));
    register_hooks<test_hud, 19>(rt);
    const auto pre = rt.find_hook("mh_poison_before");
    const auto post = rt.find_hook("mh_poison_after");
    MHF_CHECK(pre && post);
    if (!pre || !post) return;

    constexpr auto sys = 0x09080000u;
    const auto list = *map::mh_damage_monsters;
    const auto cam = *map::mh_damage_camera;
    m.store32(*map::mh_game_sys, sys);
    m.store16(sys + 0x6af0e, 3);
    m.store32(list + 4 * 19, a);
    m.store8(a + 0x1e8, 6);
    m.store16(a + 0x29a, 3);
    m.store16(a + 0x41e, 800);
    m.store16(a + 0x522, 4);
    m.store32(a + 0x208, std::bit_cast<unsigned>(-500.f));
    for (auto k : {0u, 5u, 10u, 15u}) m.store32(cam + 0xb80 + 4*k, std::bit_cast<unsigned>(1.f));
    m.store32(cam + 0xc00, std::bit_cast<unsigned>(1.f));
    m.store32(cam + 0xc14, std::bit_cast<unsigned>(1.7f));
    m.store32(cam + 0xc2c, std::bit_cast<unsigned>(-1.f));
    Context c{};
    c.gpr[19] = a;
    c.gpr[29] = 0x09f00000;
    const auto start = [&] {
        m.store16(a + 0x2e4, 500);
        pre(rt, c);
        m.store16(a + 0x2e4, 480);
    };
    // Font creation can outlast a pulse. Sample the animation at fixed ages.
    Clock start_time{};
    const auto draw = [&](Clock age = 0) {
        std::vector<Sprite> out;
        test_hud.track_poison(m);
        test_hud.append(out, m, age ? start_time + age : rt.now_us(), cam, 1.8f, MHF_FONT_DIR);
        return out;
    };
    test_hud.adjust(&Tuning::only_mine, 0);
    start();
    post(rt, c);
    test_hud.enabled = true;
    MHF_CHECK(draw().empty());
    // Both clients can observe the poison store, even when a guest's
    // ordinary weapon hit would be skipped. Count a tick only once in view.
    m.store8(a + 0x1e9, 1);
    for (bool remote : {false, true}) {
        m.store8(a + 0x6db, remote ? 0 : 1);
        MHF_CHECK(runs_elsewhere(m, a) == remote);
        const auto painted = test_hud.poison_painted();
        test_hud.adjust(&Tuning::only_mine, 1);
        start();
        post(rt, c);
        MHF_CHECK(test_hud.hits().empty());
        test_hud.adjust(&Tuning::only_mine, 0);
        m.store32(a + 0x208, std::bit_cast<unsigned>(500.f));
        start();
        post(rt, c);
        start_time = rt.now_us();
        const auto &hits = test_hud.hits();
        MHF_CHECK(hits.size() == 1 && hits[0].amount == 20 && hits[0].poison_actor == a);
        MHF_CHECK(draw(100000).empty() && test_hud.poison_painted() == painted);
        m.store32(a + 0x208, std::bit_cast<unsigned>(-500.f));
        MHF_CHECK(draw(200000).size() == 2 && draw(300000).size() == 2);
        MHF_CHECK(test_hud.poison_painted() == painted + 1);
    }
    for (int style : {Tuning::classic_mode, Tuning::modern}) {
        test_hud.adjust(&Tuning::style, style);
        start();
        post(rt, c);
        post(rt, c); // consume once
        start_time = rt.now_us();
        const auto first = draw();
        MHF_CHECK(first.size() == 2 && m.load16(a + 0x2e4) == 480);
        if (first.size() != 2) continue;
        if (style == Tuning::classic_mode) {
            MHF_CHECK(first[0].pixels == classic::art().digits[2][2]);
            MHF_CHECK(first[1].pixels == classic::art().digits[2][0]);
        }
        for (const auto &sprite : first)
            MHF_CHECK(std::find(sprite.pixels->begin(), sprite.pixels->end(), 0xffff9bdfu) != sprite.pixels->end());
        m.store32(a + 0x200, std::bit_cast<unsigned>(100.f));
        const auto dim = draw(175500), bright = draw(351000);
        MHF_CHECK(dim.size() == 2 && bright.size() == 2 && dim[0].alpha < .5f &&
                  bright[0].alpha > .99f && bright[0].x > first[0].x);
        m.store32(a + 0x208, std::bit_cast<unsigned>(500.f));
        MHF_CHECK(draw(400000).empty());
        m.store32(a + 0x208, std::bit_cast<unsigned>(-500.f));
        m.store32(cam + 0xc00, 0);
        MHF_CHECK(draw(420000).empty());
        m.store32(cam + 0xc00, std::bit_cast<unsigned>(1.f));
        MHF_CHECK(draw(440000).size() == 2);
        m.store16(sys + 0x6af0e, 4);
        MHF_CHECK(draw(500000).empty());
        m.store16(sys + 0x6af0e, 3);
        m.store32(a + 0x200, 0);
        MHF_CHECK(draw(510000).empty());
    }
    test_hud.adjust(&Tuning::style, Tuning::classic_mode);
    start();
    Context other = c;
    post(rt, other);
    post(rt, c);
    start();
    c.gpr[29] -= 16;
    post(rt, c);
    start();
    test_hud.clear();
    post(rt, c);
    start();
    m.store8(a + 0x1e8, 7);
    post(rt, c);
    start();
    m.store32(list + 4 * 19, 0);
    post(rt, c);
    start();
    m.store32(list, a);
    post(rt, c);
    m.store8(sys + 0x10, 1);
    start();
    post(rt, c);
    m.store8(sys + 0x10, 0);
    for (unsigned hp : {500u, 600u, 801u}) {
        start();
        m.store16(a + 0x2e4, static_cast<std::uint16_t>(hp));
        post(rt, c);
    }
    m.store16(a + 0x522, 2);
    start();
    post(rt, c);
    MHF_CHECK(draw().empty());
    m.store16(a + 0x522, 4);
    test_hud.adjust(&Tuning::only_mine, 1);
    start();
    post(rt, c);
    MHF_CHECK(draw().empty());
    test_hud.adjust(&Tuning::only_mine, 0);
    // A weapon hit on a poisoned monster keeps its own number, even in the same frame.
    m.store16(a + 0x2e4, 530);
    test_hud.capture(m, write_context(a, 30, 500), rt.now_us());
    start();
    post(rt, c);
    const auto both = draw();
    MHF_CHECK(both.size() == 4 && both[0].pixels == classic::art().digits[0][3] &&
              both[2].pixels == classic::art().digits[2][2]);
    m.store32(list, 0);
    MHF_CHECK(draw().size() == 2);
    test_hud.clear();
    test_hud.enabled = false;
    PoisonWrite pair;
    m.store32(list, a);
    m.store16(a + 0x2e4, 6);
    pair.begin(m, c, a, 100);
    m.store16(a + 0x2e4, 0);
    MHF_CHECK(!pair.finish(m, c, a, 50101));
    m.store16(a + 0x2e4, 6);
    pair.begin(m, c, a, 100);
    m.store16(a + 0x2e4, 0);
    const auto last = pair.finish(m, c, a, 101);
    MHF_CHECK(last && last->amount == 6);
}

void presentation_checks() {
    using namespace mhf::overlay;
    Menu menu;
    MenuItem row;
    row.kind = MenuItem::Kind::Choice;
    Hud hud;
    const auto style = hud.options().at(2);
    MHF_CHECK(style.label == "Number style" && style.detail.empty());
    MHF_CHECK(style.value == 1 && style.value == Tuning::classic_mode);
    for (const auto &choice : style.choices) row.options.push_back(choice.label);
    row.label = style.label;
    row.id = 3002;
    row.min = style.min;
    row.max = style.max;
    row.step = style.step;
    row.value = style.choice_index();
    MenuView view;
    view.tabs.push_back({"Game", {row}, {}, {}});
    menu.set(view);
    const auto &item = menu.view().items().front();
    MHF_CHECK(item.kind == MenuItem::Kind::Choice && item.value == 0);
    MHF_CHECK(item.options.size() == 2 && item.options[0] == "Classic" && item.options[1] == "Modern");
    // The menu reports a position. The HUD and controls file use the stable style value.
    const auto choose = [&](const Menu::Event &event, int index, int expected) {
        MHF_CHECK(event.kind == Menu::Event::Kind::Changed && event.id == 3002 && event.value == index);
        MHF_CHECK(item.value == index);
        style.changed(style.choice_value(event.value));
        MHF_CHECK(hud.tuning.style == expected);
        const auto reopened = hud.options().at(2);
        MHF_CHECK(reopened.choice_index() == index && reopened.value == expected);
    };
    MHF_CHECK(Tuning::modern == 0 && style.choice_value(-1) == style.value && style.choice_value(2) == style.value);
    choose(menu.click_option(0, 1), 1, Tuning::modern);
    MHF_CHECK(menu.click_option(0, 2).kind == Menu::Event::Kind::None);
    choose(menu.press(Menu::Key::Left), 0, Tuning::classic_mode);
    choose(menu.press(Menu::Key::Right), 1, Tuning::modern);
    choose(menu.press(Menu::Key::Accept), 0, Tuning::classic_mode);
    view.tabs.front().items.front().kind = MenuItem::Kind::Slider;
    view.tabs.front().items.front().options.clear();
    menu.set(view);
    MHF_CHECK(menu.view().items().front().kind == MenuItem::Kind::Slider);
    auto &slider = view.tabs.front().items.front();
    slider.label = "Number size (%)";
    slider.min = Tuning::min_size;
    slider.max = Tuning::max_size;
    slider.step = Tuning::size_step;
    slider.value = Tuning{}.size;
    menu.set(view);
    for (int pct = 95; pct >= 30; pct -= 5)
        MHF_CHECK(menu.press(Menu::Key::Left).value == pct);
    MHF_CHECK(menu.view().items().front().value == 30);
    for (int pct = 35; pct <= 300; pct += 5)
        MHF_CHECK(menu.press(Menu::Key::Right).value == pct);
    MHF_CHECK(menu.view().items().front().value == 300);
    static_assert(classic::grid == 36 && classic::side == 288);
    // Check the original transparent padding, pixel grid and premultiplied alpha.
    const auto validate = [](const auto &tile, int side, std::uint32_t color) {
        MHF_CHECK(tile && tile->size() == static_cast<std::size_t>(side*side));
        if (!tile) return;
        MHF_CHECK(std::find(tile->begin(), tile->end(), color) != tile->end());
        bool padded = true, valid = true;
        for (int i = 0; i < side*side; ++i) {
            const auto p = (*tile)[static_cast<std::size_t>(i)];
            if (i % side == 0 || i % side == side-1 || i / side == 0 || i / side == side-1) padded &= p == 0;
            // Every covered pixel must be the face color at that opacity.
            // A shadow or outline would break this relation.
            for (int c : {0,8,16})
                valid &= ((p >> c) & 255u) == ((((color >> c) & 255u) * (p >> 24) + 127u) / 255u);
            const int x = i % side, y = i / side;
            const int first = (y - y % classic::repeat) * side + x - x % classic::repeat;
            valid &= p == (*tile)[static_cast<std::size_t>(first)];
        }
        MHF_CHECK(padded && valid);
    };
    for (std::size_t bank = 0; bank < 2; ++bank) {
        for (const auto &tile : classic::art().digits[bank])
            validate(tile, classic::side, bank ? classic::yellow : classic::white);
        const auto &art = classic::art();
        // Flank coverage is partial, center coverage solid.
        for (std::size_t i=0; i<art.lines[bank].size(); ++i) {
            const auto &tile = art.lines[bank][i];
            const auto color = bank ? classic::negative : classic::positive;
            const int w = classic::Art::rule_side(i+1);
            MHF_CHECK(tile && tile->size() == static_cast<std::size_t>(w*w));
            bool ok = true;
            for (int y=0; y<w; ++y) for (int x=0; x<w; ++x) {
                const auto px = tile->at(static_cast<std::size_t>(y*w+x));
                const unsigned opacity = px>>24;
                ok &= px == classic::ink(color,opacity);
                if (x==0 || x==w-1 || y<w/2-2 || y>w/2+1) ok &= opacity==0;
                else if (y==w/2-2 || y==w/2+1) ok &= opacity<128;
                else ok &= opacity>=192;
            }
            MHF_CHECK(ok && std::find(tile->begin(), tile->end(), color) != tile->end());
            MHF_CHECK(std::any_of(tile->begin(),tile->end(),[](auto px) {
                return (px>>24)>0 && (px>>24)<128;
            }));
        }
    }
}
} // namespace

int main() {
    dispatch_checks();
    poison_checks();
    presentation_checks();
    modern_spacing_checks();
    match_checks();
    online_checks();
    measured_checks();
    source_checks();
    using namespace mhf::mhfu::damage;
    const auto font = std::filesystem::path(MHF_FONT_DIR);
    Memory m;
    mhf::psp::Context c{};
    constexpr std::uint32_t actor = Memory::kPhysicalBase + 0x20000u;
    constexpr std::uint32_t record = actor + 0x1000u, camera = record + 0x2000u;
    const auto put = [&](std::uint32_t at, float v) { m.store32(at, std::bit_cast<std::uint32_t>(v)); };
    c.gpr[21] = actor;
    c.gpr[8] = record;
    c.gpr[10] = 37;
    c.gpr[2] = 63;
    m.store16(actor + 0x2e4, 100);
    put(record + 0x30, 0.f);
    put(record + 0x34, -100.f);
    put(record + 0x38, -500.f);
    put(actor + 0x208, -510.f);
    const auto first = observe(m, c, 1);
    MHF_CHECK(first && first->amount == 37 && first->point && first->point->at(2) == -500.f);
    MHF_CHECK(m.load16(actor + 0x2e4) == 100 && c.gpr[2] == 63);
    c.gpr[2] = 100;
    MHF_CHECK(!observe(m, c, 2));
    c.gpr[2] = 101;
    MHF_CHECK(!observe(m, c, 2));
    c.gpr[2] = 0xffffu;
    MHF_CHECK(observe(m, c, 2)->amount == 100);
    c.gpr[21] = 0;
    MHF_CHECK(!observe(m, c, 2));
    c.gpr[21] = actor;
    c.gpr[2] = 63;
    put(record + 0x30, std::numeric_limits<float>::quiet_NaN());
    MHF_CHECK(observe(m, c, 2)->point->at(2) == -510.f);
    put(record + 0x30, 0.f);
    MHF_CHECK(!Camera::read(m, camera));
    for (unsigned i : {0u, 5u, 10u, 15u}) put(camera + 0xb80 + i * 4u, 1.f);
    put(camera + 0xc00, 1.f);
    put(camera + 0xc00 + 5 * 4, 1.75f);
    put(camera + 0xc00 + 11 * 4, -1.f);
    const auto cam = Camera::read(m, camera);
    MHF_CHECK(cam);
    if (!cam) return 1;
    MHF_CHECK(!cam->screen({0, 0, 1}, 240.f));
    MHF_CHECK(!cam->screen({501, 0, -500}, 240.f));
    const auto wide = cam->screen({250, 0, -500}, 320.f);
    MHF_CHECK(wide && wide->at(0) == 400.f && wide->at(1) == 136.f);
    Numbers numbers;
    using mhf::overlay::SongPanel;
    SongPanel panel;
    auto &out = panel.hint_sprites;
    bool fallback = false;
    const auto draw = [&](Clock t) {
        out.clear();
        numbers.append(out, m, t, fallback ? 0u : camera, 0.f, font);
    };
    const auto near = [](float x, float y) { return std::abs(x - y) < .002f; };
    const auto cx = [](const Sprite &v) { return v.x + v.size * .5f; };
    const auto cy = [](const Sprite &v) { return v.y + v.size * .5f; };
    constexpr int modern = Tuning::modern, portable = Tuning::classic_mode;
    MHF_CHECK(numbers.tuning.style == portable);
    numbers.tuning.style = modern;
    MHF_CHECK(near(rise_motion(0, 900).scale, .64f) && near(rise_motion(60, 900).scale, 1.2f));
    MHF_CHECK(near(rise_motion(210, 900).scale, .88f) && near(rise_motion(270, 900).scale, 1));
    MHF_CHECK(rise_motion(615, 900).up < 0 && rise_motion(880, 900).up > 0);
    MHF_CHECK(near(classic::size_factor(31),1.f) && near(classic::size_factor(32),19.f/18.f));
    MHF_CHECK(near(classic::size_factor(32767),26.f/18.f));
    for (int end_ms = 400; end_ms <= 2000; end_ms += 100) {
        float prior = 1;
        for (int i = 0; i <= end_ms; ++i) {
            const auto frame = rise_motion(static_cast<float>(i), static_cast<float>(end_ms));
            MHF_CHECK(frame.alpha >= 0 && frame.alpha <= prior && frame.scale > .63f && frame.scale <= 1.251f);
            prior = frame.alpha;
        }
        MHF_CHECK(near(prior, 0));
    }
    MHF_CHECK(observe(m, c, 1)->point->at(1) == 0.f);
    put(record + 0x30, 9000.f);
    MHF_CHECK(observe(m, c, 1)->point->at(1) == 100.f);
    put(record + 0x30, 0.f);
    numbers.capture(m, c, 0);
    numbers.enabled = true;
    draw(1);
    MHF_CHECK(out.empty());
    numbers.capture(m, c, 10);
    MHF_CHECK(numbers.due(10));
    draw(10);
    MHF_CHECK(out.size() == 2 && !numbers.due(10) && numbers.due(16'010));
    if (out.size() != 2) return 1;
    MHF_CHECK(out[0].x < out[1].x && near(cy(out[0]), 133.f));
    const auto original = out;
    numbers.append(out, m, 10, camera, 0.f, font);
    MHF_CHECK(out.size() == 4 && out.front() == original.front());
    draw(200'010);
    MHF_CHECK(out.size() == 2 && out[0].size > original[0].size);
    const auto old = out;
    c.gpr[2] = 92;
    numbers.capture(m, c, 200'010);
    draw(200'010);
    MHF_CHECK(out.size() == 3 && out[0] == old[0] && out[1] == old[1]);
    if (out.size() != 3) return 1;
    const float after_x = cx(out[2]), after_y = cy(out[2]);
    MHF_CHECK(std::abs(after_x - 240.f) > 7.f * .70f || std::abs(after_y - 133.f) > 10.f * .70f);
    mhf::overlay::MenuRenderer renderer(font);
    std::vector<std::uint32_t> pixels;
    MHF_CHECK(renderer.render_song_panel(panel, 0, 0, 0, 0, 1440, 816, pixels));
    MHF_CHECK(std::count_if(pixels.begin(), pixels.end(), [](auto p) { return (p >> 24) > 0u; }) > 500);
    put(camera + 0xb80 + 12 * 4, 100.f); // move just the camera
    draw(300'010);
    MHF_CHECK(out.size() == 3 && near(cx(out[2]), after_x + 48.f));
    put(camera + 0xb80 + 12 * 4, 600.f);
    draw(320'010);
    MHF_CHECK(out.empty()); // out of view, still alive
    put(camera + 0xb80 + 12 * 4, 0.f);
    put(record + 0x30, 200.f); // changing the next hit must not drag old numbers
    draw(400'010);
    MHF_CHECK(out.size() == 3 && near(cx(out[2]), after_x) && near(cy(out[2]), after_y));
    draw(800'010);
    MHF_CHECK(out.size() == 3 && near(out[0].alpha, 100.f/315.f) && near(out[2].alpha, 300.f/315.f));
    draw(900'010);
    MHF_CHECK(out.size() == 1 && near(cx(out[0]), after_x) && near(cy(out[0]), after_y-rise_motion(700,900).up));
    draw(1'100'010);
    MHF_CHECK(out.empty() && !numbers.due(1'200'010));
    put(record + 0x30, 0.f);
    for (unsigned i = 0; i < 5; ++i) numbers.capture(m, c, 1'300'000);
    draw(1'300'000);
    MHF_CHECK(out.size() == 5);
    for (std::size_t i = 0; i < out.size(); ++i) for (std::size_t j = 0; j < i; ++j)
        MHF_CHECK(std::abs(cx(out[i]) - cx(out[j])) > 9.f * .70f || std::abs(cy(out[i]) - cy(out[j])) > 12.f * .70f);
    numbers.tuning.spread = 0;
    draw(1'310'000);
    MHF_CHECK(out.size() == 5 && out.front() == out.back());
    fallback = true;
    draw(2'100'000);
    MHF_CHECK(out.size() == 5 && out.front().x > 400 && out.back().alpha < 1.f);
    fallback = false;
    numbers.clear();
    numbers.tuning = {portable, 300, 400, 200};
    put(record + 0x30, 499.f);
    put(record + 0x34, 180.f);
    for (unsigned i = 0; i < 30; ++i) numbers.capture(m, c, 3'000'000);
    draw(3'000'001);
    MHF_CHECK(out.size() == 24);
    for (const auto &v : out) MHF_CHECK(cx(v) <= 480 && cx(v) >= 0 && cy(v) >= 0 && cy(v) <= 272);
    draw(3'400'000);
    MHF_CHECK(out.empty());
    numbers.capture(m, c, 4'000'000);
    draw(3'999'999);
    MHF_CHECK(out.empty());
    numbers.clear();
    numbers.tuning = {modern}; // Check Modern tiles and spacing independently of the default.
    fallback = false;
    put(record + 0x30, 0.f);
    put(record + 0x34, -100.f);
    auto strike = [&](float zone, unsigned affinity) {
        numbers.clear();
        auto contact = compute(m, actor, zone, affinity);
        numbers.computed(m, contact, 10);
        auto hp = write_context(actor);
        hp.gpr[8] = record;
        numbers.capture(m, hp, 20);
        draw(20);
    };
    strike(.44f, 0);
    MHF_CHECK(out.size() == 2);
    if (out.size() != 2) return 1;
    // Also check the nominal fallback before pixel alignment. Draw
    // each digit in isolation to measure overlapping coverage before
    // compositing, including any part hidden under the second outline.
    {
        mhf::overlay::Painter painter(font);
        std::array<std::vector<std::uint32_t>,2> masks;
        numbers.tuning.size = 100;
        for (int val=10; val<=99; ++val) {
            numbers.clear();
            auto hp = write_context(actor,val,100-val);
            hp.gpr[8] = record;
            m.store16(actor+0x2e4,100);
            numbers.capture(m,hp,20);
            draw(300'020);
            if (out.size()!=2) return 1;
            for (std::size_t digit=0; digit<2; ++digit) {
                const auto &d=out[digit];
                MHF_CHECK(d.source_size==256 && d.pixels);
                painter.begin(masks[digit],160,100,3.f);
                painter.image(d.x-214.f,d.y-117.f,d.size,d.pixels->data(),d.source_size,1.f);
                painter.end();
                int full=0,partial=0;
                for (auto px : masks[digit]) {
                    const auto alpha=px>>24;
                    if (alpha>240u) ++full;
                    if (alpha>25u && alpha<230u) ++partial;
                }
                MHF_CHECK(full>90 && partial>15);
            }
            bool separate=true;
            for (std::size_t k=0;k<masks[0].size();++k)
                if ((masks[0][k]>>24)>=128u && (masks[1][k]>>24)>=128u) separate=false;
            MHF_CHECK(separate);
            const float step = (cx(out[1])-cx(out[0]))*3.f;
            MHF_CHECK(near((cx(out[0])+cx(out[1]))*.5f,240.f));
            MHF_CHECK(step < 21.4f);
            if (val == 16) MHF_CHECK(step > 17.f && step < 19.f);
            if (val == 38) MHF_CHECK(step > 19.f && step < 20.f);
            if (val == 44 || val == 54) MHF_CHECK(step > 20.f && step < 21.f);
        }
        numbers.tuning.size = 100;
        strike(.44f, 0);
        if (out.size()!=2) return 1;
    }
    const auto silver = out[0].pixels;
    strike(.45f, 0);
    MHF_CHECK(out.size() == 2 && out[0].pixels != silver);
    const auto gold = out[0].pixels;
    const auto contains = [](const auto &img, std::uint32_t color) {
        return std::find(img->begin(), img->end(), color) != img->end();
    };
    MHF_CHECK(contains(gold, 0xFF22AAFFu) || contains(gold, 0xFF21A9FFu));
    // The new path should paint the scaled digits and a pink marker in
    // Modern motion. Compare the digit tiles to an unscaled 81.
    const auto scaled_hit = [&](int raw, float multiplier, unsigned flags) {
        numbers.clear();
        auto contact = compute(m, actor, 1.44375f, flags, static_cast<unsigned>(raw), 0, multiplier);
        numbers.computed(m, contact, 10);
        auto hp = write_context(actor, raw, 19);
        hp.gpr[8] = record;
        numbers.capture(m, hp, 20);
        draw(20);
    };
    numbers.tuning.style = modern;
    scaled_hit(81, 1.f, 0);
    if (out.size() != 2) return 1;
    const auto reference81 = out;
    scaled_hit(86, .95f, 0x80);
    MHF_CHECK(out.size() == 3);
    if (out.size() != 3) return 1;
    MHF_CHECK(contains(out[0].pixels, 0xFF9940FFu) && cy(out[0]) < cy(out[1]));
    MHF_CHECK(out[1].pixels == reference81[0].pixels && out[2].pixels == reference81[1].pixels);
    {
        strike(.45f, 0x80);
        MHF_CHECK(out.size() == 3 && out[1].pixels == gold && cy(out[0]) < cy(out[1]));
        if (out.size() != 3) return 1;
        MHF_CHECK(contains(out[0].pixels, 0xFF9940FFu));
        draw(800'020);
        MHF_CHECK(out.size() == 3 && near(out[0].alpha, out[1].alpha));
        strike(.28f, 0x40);
        MHF_CHECK(out.size() == 3 && out[1].pixels == silver && cy(out[0]) > cy(out[1]));
        MHF_CHECK(contains(out[0].pixels, 0xFFFBB568u));
    }
    fallback = true;
    strike(.64f, 0x40);
    MHF_CHECK(out.size() == 3 && out[1].pixels == gold && cx(out[0]) < cx(out[1]));
    fallback = false;
    numbers.tuning.style = portable;
    strike(.44f, 0);
    MHF_CHECK(out.size() == 2 && contains(out[0].pixels, classic::white));
    strike(.45f, 0);
    if (out.size() != 2) return 1;
    MHF_CHECK(contains(out[0].pixels, classic::yellow) && near(out[0].size,19.f*.70f*.64f));
    const auto classic37 = out;
    strike(.45f, 0x80);
    if (out.size() != 3) return 1;
    MHF_CHECK(out[1] == classic37[0] && out[2] == classic37[1]);
    MHF_CHECK(contains(out[0].pixels, classic::yellow) && cy(out[0]) < cy(out[1]));
    MHF_CHECK(near(cx(out[0]), (cx(out[1])+cx(out[2]))*.5f) && near(out[0].size,19.f*.70f*.64f));
    put(camera + 0xb80 + 12*4, 100.f);
    draw(60'020);
    MHF_CHECK(out.size() == 3 && near(cx(out[0]), 288.f) && near(out[1].size, 19.f*.70f*1.20f));
    put(camera + 0xb80 + 12*4, 600.f);
    draw(166'687);
    MHF_CHECK(out.empty());
    put(camera + 0xb80 + 12*4, 0.f);
    draw(400'020);
    MHF_CHECK(out.size() == 3 && near(out[1].size, 19.f*.70f) && near(cy(out[1]), 133.f));
    draw(850'020);
    MHF_CHECK(out.size() == 3 && near(out[0].alpha,50.f/315.f) && near(out[0].alpha,out[2].alpha));
    MHF_CHECK(out.size() == 3 && near(cy(out[1]),133.f-rise_motion(850,900).up));
    draw(900'020);
    MHF_CHECK(out.empty());
    put(camera + 0xb80 + 12*4, 0.f);
    strike(.28f, 0x40);
    MHF_CHECK(out.size() == 3 && contains(out[0].pixels, classic::negative) && cy(out[0]) > cy(out[1]));
    MHF_CHECK(out.size() == 3 && contains(out[1].pixels, classic::white));
    scaled_hit(86, .95f, 0x80);
    MHF_CHECK(out.size() == 3 && contains(out[1].pixels,classic::yellow) && near(out[1].size,20.f*.70f*.64f));
    fallback = true;
    strike(.45f, 0x40);
    MHF_CHECK(out.size() == 3 && contains(out[1].pixels,classic::yellow) && cy(out[0]) > cy(out[1]));
    fallback = false;
    // Check both critical signs on both zone colors with the camera and
    // in the compact fallback. Unknown signs must never produce a line.
    static_assert(classic::positive == classic::yellow && classic::negative == classic::white);
    for (bool compact : {false, true}) {
        fallback = compact;
        for (float zone : {.44f, .45f}) for (unsigned flags : {0u, 0x40u, 0x80u, 0xC0u}) {
            strike(zone, flags);
            const bool pos = flags == 0x80u;
            const bool marked = pos || flags == 0x40u;
            for (int age : {0, 60, 210, 270, 600, 850}) {
                draw(20 + static_cast<Clock>(age) * 1000);
                MHF_CHECK(out.size() == (marked ? 3u : 2u));
                if (out.size() != (marked ? 3u : 2u)) return 1;
                const auto face = zone >= .45f ? classic::yellow : classic::white;
                MHF_CHECK(contains(out.back().pixels, face));
                if (!marked) continue;
                MHF_CHECK(contains(out[0].pixels, pos ? classic::yellow : classic::white));
                MHF_CHECK(near(cx(out[0]), (cx(out[1]) + cx(out[2])) * .5f));
                const float offset = (pos ? -16.f : 16.f) * out[1].size / classic::grid;
                MHF_CHECK(near(out[0].size / static_cast<float>(out[0].source_size),
                               out[1].size / static_cast<float>(classic::grid)));
                MHF_CHECK(near(cy(out[0]), cy(out[1]) + offset));
                MHF_CHECK(near(out[0].alpha, out[1].alpha));
            }
        }
    }
    fallback = false;
    // Exercise the actual sprite path, including marker scale and fade.
    // Compare both styles under the same camera pan at every duration setting.
    for (int duration = 400; duration <= 2000; duration += 100) {
        numbers.tuning.duration_ms = duration;
        std::array<std::array<float, 4>, 101> modern_frames{};
        for (int style : {modern, portable}) {
            numbers.tuning.style = style;
            strike(.45f, 0x80);
            for (std::size_t k = 0; k < modern_frames.size(); ++k) {
                put(camera + 0xb80 + 12*4, static_cast<float>(k) - 50.f);
                const Clock age = static_cast<Clock>(duration) * 10 * k;
                draw(20 + age);
                if (k == 100) {
                    MHF_CHECK(out.empty());
                    break;
                }
                if (out.size() != 3) return 1;
                const std::array<float,4> frame{
                    (cx(out[1]) + cx(out[2])) * .5f, cy(out[1]),
                    out[1].size / (style == modern ? 16.f : 19.f), out[1].alpha};
                if (style == modern) modern_frames[k] = frame;
                else for (std::size_t j = 0; j < frame.size(); ++j)
                    MHF_CHECK(near(frame[j], modern_frames[k][j]));
            }
            put(camera + 0xb80 + 12*4, 0.f);
        }
    }
    numbers.tuning.duration_ms = 900;
    for (int style : {modern, portable}) for (int pct : {30, 65, 100, 300}) {
        numbers.tuning.style = style;
        numbers.tuning.size = pct;
        for (unsigned crit : {0u, 0x40u, 0x80u}) {
            strike(.45f, crit);
            for (int age : {0, 60, 210, 270, 450, 600, 750, 850}) {
                draw(20 + static_cast<Clock>(age) * 1000);
                const auto rise = rise_motion(static_cast<float>(age), 900.f);
                const float scale = rise.scale * static_cast<float>(pct) * .007f;
                const auto count = crit == 0 ? 2u : 3u;
                MHF_CHECK(out.size() == count);
                if (out.size() != count) return 1;
                MHF_CHECK(near(out.back().size,(style == modern ? 16.f : 19.f) * scale));
                MHF_CHECK(near(cy(out.back()), 133.f - rise.up));
                if (crit) {
                    MHF_CHECK(near(out[0].size, (style == modern ? 9.f : 19.f) * scale));
                    MHF_CHECK(crit == 0x80u ? cy(out[0]) < cy(out[1]) : cy(out[0]) > cy(out[1]));
                }
                for (const auto &sprite : out) MHF_CHECK(near(sprite.alpha, rise.alpha));
            }
        }
    }
    // Match final screen columns, including the faint edges and a narrow
    // leading or trailing 1. Exercise the actual host display routine.
    numbers.tuning.style = portable;
    numbers.tuning.size = 100;
    {
        using namespace mhf::overlay;
        SongPanel group;
        Painter scratch(font);
        std::vector<std::uint32_t> buffer;
        for (int loss : {1, 8, 11, 81, 108, 181}) for (unsigned flag : {64u,128u}) {
            numbers.clear();
            auto context = compute(m,actor,.61f,flag,static_cast<unsigned>(loss),0,1.f,0,1000);
            numbers.computed(m,context,10);
            auto event = write_context(actor,loss,1000-loss);
            event.gpr[8] = record;
            numbers.capture(m,event,20);
            for (int age : {0,60,270,700}) {
                draw(20+static_cast<Clock>(age)*1000);
                MHF_CHECK(out.size() == std::to_string(loss).size()+1);
                if (out.size()<2) return 1;
                group.hint_sprites=out;
                MHF_CHECK(renderer.render_song_panel(group,0,0,0,0,960,544,buffer));
                // Compare the line on a blank surface with the original unmarked glyphs.
                std::vector<std::uint32_t> mark;
                scratch.begin(mark,960,544,2.f);
                MHF_CHECK(classic::paint_rule(scratch,out,0,0.f,2.f));
                scratch.end();
                group.hint_sprites.erase(group.hint_sprites.begin());
                std::vector<std::uint32_t> face;
                MHF_CHECK(renderer.render_song_panel(group,0,0,0,0,960,544,face));
                int l=960,r=-1,ml=960,mr=-1;
                bool unchanged=true;
                for (int k=0; k<960*544; ++k) {
                    const auto pos=static_cast<std::size_t>(k);
                    if (face[pos]>>24) { l=std::min(l,k%960);r=std::max(r,k%960); }
                    if (mark[pos]>>24) { ml=std::min(ml,k%960);mr=std::max(mr,k%960); }
                    if (mark[pos]==0) unchanged &= buffer[pos]==face[pos];
                    else if (face[pos]==0) unchanged &= buffer[pos]==mark[pos];
                }
                MHF_CHECK(l<=r && ml==l && mr==r && unchanged);
            }
        }
    }
    return mhf::test::finish("mhfu_damage");
}
