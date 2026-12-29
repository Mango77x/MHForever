// The PS2 renderer's pictures in between (third_party/ps2recomp, gs_frame_blend.*): triangles found again in the next
// picture, the camera's motion worked out from them, and where everything is halfway. The scenes are made up the way a
// VU1 program sends them: already on the screen, with Q as one over the depth.

#include "gs/gs_frame_blend.h"

#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>
#include <vector>

namespace {

using namespace ps2_blend;

struct Point {
    float x, y, z;
};

// A camera at `eye`, turned `yaw` radians.
struct View {
    Point eye{0, 0, 0};
    float yaw = 0;
};

Vertex seen(const View& view, const Point& p, float u, float v) {
    const float x = p.x - view.eye.x, y = p.y - view.eye.y, z = p.z - view.eye.z;
    const float c = std::cos(view.yaw), s = std::sin(view.yaw);
    const float depth = s * x + c * z;
    Vertex out{};
    out.q = 1.0f / depth;
    out.x = 256.0f + 400.0f * (c * x - s * z) / depth;
    out.y = 224.0f + 400.0f * y / depth;
    out.z = out.q;
    out.s = u * out.q;
    out.t = v * out.q;
    out.rgba[3] = 128;
    return out;
}

// A packet of 12 triangles, a small sheet that faces the camera's start, at `at`.
void sheet(Frame& f, const View& view, const Point& at, float shape, std::uint32_t texture, int triangles = 12) {
    Packet p;
    p.first = static_cast<std::uint32_t>(f.vertices.size());
    p.texture = texture;
    p.kind = 4;
    p.solid = p.perspective = true;
    for (int i = 0; i < triangles; ++i) {
        const float left = static_cast<float>(i) * 20.0f;
        const Point corners[3] = {{left, 0, 0}, {left + 20, 0, 0}, {left, 40, shape * 10}};
        for (const Point& c : corners) f.vertices.push_back(seen(view, {at.x + c.x, at.y + c.y, at.z + c.z}, c.x / 64 + shape, c.y / 64));
    }
    p.count = static_cast<std::uint32_t>(f.vertices.size()) - p.first;
    f.packets.push_back(p);
}

Frame town(const View& view, const Point& hunter, int from = 0) {
    Frame f;
    for (int i = from; i < from + 60; ++i) {
        const Point at{static_cast<float>(i % 10) * 260.0f - 1300.0f, static_cast<float>(i % 3) * 200.0f - 300.0f, 1200.0f + static_cast<float>(i / 10) * 300.0f};
        sheet(f, view, at, static_cast<float>(i % 7) * 0.1f, 1u + static_cast<std::uint32_t>(i % 4));
    }
    sheet(f, view, hunter, 0.77f, 9);
    return f;
}

// Four tiles about `middle`, whose z is Q. Each is mirrored in the next. `cut`: how far of its side one of them is cut at, in
// thirds.
void rays(Frame& f, const Point& middle, float turn, float cut) {
    Packet p;
    p.first = static_cast<std::uint32_t>(f.vertices.size());
    p.texture = 77;
    p.kind = 4;
    p.solid = p.perspective = true;
    const float c = std::cos(turn), s = std::sin(turn);
    for (int tile = 0; tile < 4; ++tile) {
        const float u = tile % 2 ? 1.0f : -1.0f, v = tile / 2 ? 1.0f : -1.0f, side = tile == 3 ? cut / 3.0f : 1.0f;
        const float corners[6][2] = {{0, 0}, {side, 0}, {0, 1}, {side, 0}, {0, 1}, {side, 1}};
        for (const auto& corner : corners) {
            const float x = 400.0f * u * corner[0], y = 400.0f * v * corner[1];
            Vertex out{};
            out.x = middle.x + c * x - s * y;
            out.y = middle.y + s * x + c * y;
            out.z = out.q = middle.z;
            out.s = corner[0] * out.q;
            out.t = corner[1] * out.q;
            out.rgba[3] = 128;
            f.vertices.push_back(out);
        }
    }
    p.count = static_cast<std::uint32_t>(f.vertices.size()) - p.first;
    f.packets.push_back(p);
}

// A blade of 40 small triangles that do not touch, turned `turn` radians about its hilt.
void blade(Frame& f, float turn) {
    Packet p;
    p.first = static_cast<std::uint32_t>(f.vertices.size());
    p.texture = 88;
    p.kind = 4;
    p.solid = p.perspective = true;
    const float c = std::cos(turn), s = std::sin(turn);
    for (int i = 0; i < 40; ++i) {
        const float along = 10.0f + 9.0f * static_cast<float>(i);
        const float corners[3][2] = {{along, 0}, {along + 6, 0}, {along, 6}};
        for (const auto& corner : corners) f.vertices.push_back(seen({}, {-100 + c * corner[0] - s * corner[1], s * corner[0] + c * corner[1], 500}, corner[0] / 40, corner[1] / 40));
    }
    p.count = static_cast<std::uint32_t>(f.vertices.size()) - p.first;
    f.packets.push_back(p);
}

// One large triangle of its own packet.
void slab(Frame& f, const View& view, const Point& at, std::uint32_t texture) {
    Packet p;
    p.first = static_cast<std::uint32_t>(f.vertices.size());
    p.count = 3;
    p.texture = texture;
    p.kind = 4;
    p.solid = p.perspective = true;
    const Point corners[3] = {{0, 0, 0}, {400, 0, 0}, {0, 0, 400}};
    for (const Point& c : corners) f.vertices.push_back(seen(view, {at.x + c.x, at.y + c.y, at.z + c.z}, c.x / 400, c.z / 400));
    f.packets.push_back(p);
}

// A wide place of a few large triangles, and a hunter of many small ones that the camera follows.
Frame field(const View& view) {
    Frame f;
    for (int i = 0; i < 80; ++i) slab(f, view, {static_cast<float>(i % 10) * 400.0f - 2000.0f, 300, 700.0f + static_cast<float>(i / 10) * 400.0f}, 40u + static_cast<std::uint32_t>(i));
    for (int i = 0; i < 300; ++i) sheet(f, View{}, {static_cast<float>(i % 6) * 8.0f - 120.0f, static_cast<float>(i / 6) * 2.0f, 400}, static_cast<float>(i) * 0.05f, 9);
    return f;
}

// Ground: a row of tiles in one packet, all showing the same, from tile `from` on.
void ground(Frame& f, const View& view, int from, int tiles) {
    Packet p;
    p.first = static_cast<std::uint32_t>(f.vertices.size());
    p.texture = 30;
    p.kind = 4;
    p.solid = p.perspective = true;
    for (int i = from; i < from + tiles; ++i) {
        const float left = static_cast<float>(i) * 200.0f - 1000.0f;
        const Point corners[6] = {{0, 0, 0}, {200, 0, 0}, {0, 0, 200}, {200, 0, 0}, {0, 0, 200}, {200, 0, 200}};
        for (const Point& c : corners) f.vertices.push_back(seen(view, {left + c.x, 300, 900 + c.z}, c.x / 200, c.z / 200));
    }
    p.count = static_cast<std::uint32_t>(f.vertices.size()) - p.first;
    f.packets.push_back(p);
}

// A body: two sides of a strip that show the same, whose far end bends by `bend` as an arm does.
void body(Frame& f, const View& view, float bend) {
    for (int side = 0; side < 2; ++side) {
        Packet p;
        p.first = static_cast<std::uint32_t>(f.vertices.size());
        p.texture = 31;
        p.kind = 4;
        p.solid = p.perspective = true;
        for (int i = 0; i < 16; ++i) {
            const Point corners[6] = {{0, 0, 0}, {12, 0, 0}, {0, 20, 0}, {12, 0, 0}, {0, 20, 0}, {12, 20, 0}};
            for (const Point& c : corners) {
                const float along = static_cast<float>(i) * 12.0f + c.x, arm = std::max(along - 130.0f, 0.0f);
                const Point at{along - 100.0f, c.y - 30.0f + bend * arm, 500.0f + static_cast<float>(side) * (c.y > 0 ? 0.0f : 8.0f)};
                f.vertices.push_back(seen(view, at, static_cast<float>(i % 8) + c.x / 12, c.y / 20));
            }
        }
        p.count = static_cast<std::uint32_t>(f.vertices.size()) - p.first;
        f.packets.push_back(p);
    }
}

void rectangle(Frame& f, float x, float y, float size, std::uint32_t texture) {
    Packet p;
    p.first = static_cast<std::uint32_t>(f.vertices.size());
    p.count = 6;
    p.texture = texture;
    p.kind = 22;
    const float corners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
    for (const auto& c : corners) {
        Vertex v{};
        v.x = x + c[0] * size;
        v.y = y + c[1] * size;
        v.z = 1;
        v.s = c[0];
        v.t = c[1];
        v.q = 1;
        f.vertices.push_back(v);
    }
    f.packets.push_back(p);
}

// A name as the game writes it: its edge, one pixel to each side, and itself. The letters' widths come rounded, and `second`
// is how far rounding puts the second one from its place.
void name(Frame& f, float x, float y, const char* text, float rounding, float second = 0) {
    const float passes[5][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {0, 0}};
    for (int pass = 0; pass < 5; ++pass)
        for (int i = 0; text[i] != 0; ++i) {
            const std::size_t first = f.vertices.size();
            rectangle(f, x + passes[pass][0] + static_cast<float>(i) * 7 + (i == 1 ? second : 0), y + passes[pass][1], 6 + (i == 1 ? rounding : 0), 5);
            for (std::size_t k = first; k < f.vertices.size(); ++k) {
                f.vertices[k].s += static_cast<float>(text[i]) + 0.0001f * std::fmod(f.vertices[first].x, 3.0f); // and cut a little off
                f.vertices[k].rgba[0] = f.vertices[k].rgba[1] = pass == 4 ? 200 : 0;
            }
        }
}

std::pair<float, float> at(const Vertex& v, const Before& b, float t) {
    if (b.how == static_cast<float>(InSpace)) {
        const float w0 = 1 / b.q, w1 = 1 / v.q, w = w0 + (w1 - w0) * t;
        return {(b.x * w0 + (v.x * w1 - b.x * w0) * t) / w, (b.y * w0 + (v.y * w1 - b.y * w0) * t) / w};
    }
    if (b.how == static_cast<float>(Straight)) return {b.x + (v.x - b.x) * t, b.y + (v.y - b.y) * t};
    return {v.x, v.y};
}

// How far, at most, the halfway picture is from `middle`, over the vertices from `first` on.
float off(const Frame& newer, const std::vector<Before>& before, const Frame& middle, std::size_t first = 0) {
    float worst = 0;
    for (std::size_t i = first; i < newer.vertices.size() && i < middle.vertices.size(); ++i) {
        const auto [x, y] = at(newer.vertices[i], before[i], 0.5f);
        worst = std::max(worst, std::hypot(x - middle.vertices[i].x, y - middle.vertices[i].y));
    }
    return worst;
}

void scenes(unsigned helpers) {
    Matcher matcher(helpers);
    std::vector<Before> before;

    // The camera slides and turns while the hunter walks the other way.
    const View a{{0, 0, 0}, 0}, half{{10, 1, 6}, 0.01f}, b{{20, 2, 12}, 0.02f};
    {
        const Frame older = town(a, {0, 0, 900}), newer = town(b, {-30, 0, 900}), middle = town(half, {-15, 0, 900});
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr);
        MHF_CHECK(r.camera && r.cameraAgrees > 0.9f);
        MHF_CHECK(r.matched > 0.999f && r.followed == 0 && r.still == 0);
        MHF_CHECK(off(newer, before, middle) < 0.1f);
    }

    // Packets that come into view, and one that lost triangles, move with the camera like the rest.
    {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {-30, 0, 900}), middle = town(half, {-15, 0, 900});
        const std::size_t old_end = newer.vertices.size();
        sheet(newer, b, {100, 100, 1500}, 0.33f, 5);
        sheet(middle, half, {100, 100, 1500}, 0.33f, 5);
        sheet(older, a, {-500, 50, 1700}, 0.41f, 6, 12);
        sheet(newer, b, {-500, 50, 1700}, 0.41f, 6, 10);
        sheet(middle, half, {-500, 50, 1700}, 0.41f, 6, 10);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.followed == 12 && r.still == 0);
        MHF_CHECK(off(newer, before, middle, old_end) < 0.1f);
    }

    // The same leaf in many places: one that is gone does not shift the others.
    {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {0, 0, 900}), middle = town(half, {0, 0, 900});
        const std::size_t old_end = newer.vertices.size();
        for (int i = 0; i < 8; ++i) sheet(older, a, {static_cast<float>(i) * 300 - 1000, 0, 1400}, 0.5f, 7);
        for (int i = 1; i < 8; ++i) {
            sheet(newer, b, {static_cast<float>(i) * 300 - 1000, 0, 1400}, 0.5f, 7);
            sheet(middle, half, {static_cast<float>(i) * 300 - 1000, 0, 1400}, 0.5f, 7);
        }
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.matched > 0.999f);
        MHF_CHECK(off(newer, before, middle, old_end) < 0.1f);
    }

    // Tiles that show the same: when the first is no longer sent, the others are not taken for the ones beside them, whether
    // or not another one comes at the end.
    for (const int more : {0, 1}) {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {0, 0, 900}), middle = town(half, {0, 0, 900});
        const std::size_t old_end = newer.vertices.size();
        ground(older, a, 0, 10);
        ground(newer, b, 1, 9 + more);
        ground(middle, half, 1, 9 + more);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.still == 0);
        MHF_CHECK(off(newer, before, middle, old_end) < 0.1f);
    }

    // Two tiles that meet at a corner and show the same from it on: when they come in another packet, one is not taken for the
    // other because that corner is in its place.
    {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {0, 0, 900}), middle = town(half, {0, 0, 900});
        const std::size_t old_end = newer.vertices.size();
        const auto tiles = [](Frame& f, const View& view, bool both) {
            Packet p;
            p.first = static_cast<std::uint32_t>(f.vertices.size());
            p.texture = 31;
            p.kind = 4;
            p.solid = p.perspective = true;
            const Point corners[2][3] = {{{0, 300, 900}, {0, 300, 1100}, {200, 300, 900}}, {{0, 300, 900}, {0, 300, 700}, {-200, 300, 900}}};
            for (int i = both ? 0 : 1; i < 2; ++i)
                for (int k = 0; k < 3; ++k) f.vertices.push_back(seen(view, corners[i][k], k == 2 ? 0.5f : 0.0f, k == 1 ? 0.5f : 0.0f));
            // And some of its own.
            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 3; ++k)
                    f.vertices.push_back(seen(view, {static_cast<float>(i) * 100 - 200 + (k == 1 ? 90.0f : 0.0f), 300, k == 2 ? 1300.0f : 1200.0f}, static_cast<float>(i) + (k == 1 ? 0.3f : 0.0f), k == 2 ? 0.3f : 0.0f));
            p.count = static_cast<std::uint32_t>(f.vertices.size()) - p.first;
            f.packets.push_back(p);
        };
        tiles(older, a, false);
        tiles(newer, b, true);
        tiles(middle, half, true);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.followed == 1);
        MHF_CHECK(off(newer, before, middle, old_end) < 0.1f);
    }

    // A hunter in the middle of the screen, of more triangles than the place, is not taken for the camera: ground that comes
    // into view goes with the ground.
    {
        const Frame older = field(a);
        Frame newer = field(b), middle = field(half);
        const std::size_t old_end = newer.vertices.size();
        slab(newer, b, {100, 300, 900}, 201);
        slab(middle, half, {100, 300, 900}, 201);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.camera && r.followed == 1);
        MHF_CHECK(off(newer, before, middle, old_end) < 0.1f);
        MHF_CHECK(off(newer, before, middle) < 0.2f); // the ground beyond the edges turns in an arc, and goes straight here
    }

    // A triangle that the edge of the view cuts at another place is not the one it was, though the packet is the same.
    {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {0, 0, 900}), middle = town(half, {0, 0, 900});
        const std::size_t old_end = newer.vertices.size();
        sheet(older, a, {-100, 50, 700}, 0.41f, 6, 5);
        sheet(newer, b, {-100, 50, 700}, 0.41f, 6, 5);
        sheet(middle, half, {-100, 50, 700}, 0.41f, 6, 5);
        const Point cut[3] = {{-80, 50, 700}, {-60, 50, 700}, {-80, 70, 702}};
        for (int k = 0; k < 3; ++k) {
            const std::size_t at_vertex = old_end + 3 + static_cast<std::size_t>(k);
            newer.vertices[at_vertex] = seen(b, cut[k], 0.1f * static_cast<float>(k), 0.9f);
            middle.vertices[at_vertex] = seen(half, cut[k], 0.1f * static_cast<float>(k), 0.9f);
        }
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.followed == 1);
        MHF_CHECK(off(newer, before, middle, old_end) < 0.1f);
    }

    // A name that moves while another one comes: each letter with itself, and never its edge.
    {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {0, 0, 900});
        name(older, 200, 100, "aba", 0);
        name(newer, 300, 180, "bar", 0);
        const std::size_t old_end = newer.vertices.size();
        name(newer, 206, 103, "aba", 0.25f);
        older.places = {{220, 160}}; // their characters' heads
        newer.places = {{320, 240}, {226, 163}};
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr);
        bool together = true;
        for (std::size_t i = old_end; i < newer.vertices.size(); ++i) {
            const Vertex& v = newer.vertices[i];
            together = together && before[i].how == static_cast<float>(Straight) && std::fabs(before[i].x + 6 - v.x) < 0.5f && std::fabs(before[i].y + 3 - v.y) < 0.5f &&
                       before[i].rgba[0] == v.rgba[0];
        }
        MHF_CHECK(together);
    }

    // Every letter goes with its name, also when rounding took it one way and the place the other.
    {
        Frame older = town(a, {0, 0, 900}), newer = town(b, {0, 0, 900});
        const std::size_t old_end = newer.vertices.size();
        name(older, 200, 100, "aba", 0);
        name(newer, 206, 100, "aba", 0, -1);
        older.places = {{220, 160}};
        newer.places = {{227, 160}};
        MHF_CHECK(matcher.match(older, newer, before).cut == nullptr);
        bool together = true;
        for (std::size_t i = old_end; i < newer.vertices.size(); ++i)
            together = together && before[i].how == static_cast<float>(Straight) && std::fabs(before[i].x + 6 - newer.vertices[i].x) < 1.01f;
        MHF_CHECK(together);
    }

    // Another place, and the same place seen from another side, are not blended.
    {
        const Frame older = town(a, {0, 0, 900});
        Frame other;
        for (int i = 0; i < 40; ++i) sheet(other, a, {static_cast<float>(i) * 30, 0, 1000}, 0.9f, 20);
        MHF_CHECK(matcher.match(older, other, before).cut != nullptr);
        MHF_CHECK(matcher.match(older, town({{0, 0, 0}, 0.8f}, {0, 0, 900}), before).cut != nullptr);
        MHF_CHECK(matcher.match(older, town({{1200, 0, 0}, 0}, {0, 0, 900}), before).cut != nullptr);
    }

    // A hunter who walks as the camera goes looks like a part of the place, and the arm that bends like a tile taken for
    // another: it keeps its triangles all the same, and no crack opens at a corner that several share. Nor does one when the
    // hand goes so far at once that it has no partner.
    for (const float bend : {0.25f, 1.2f}) {
        const View then{{0, 0, 0}, 0}, now{{6, 0, 4}, 0};
        Frame older = town(then, {0, 0, 900}), newer = town(now, {0, 0, 900});
        body(older, then, 0.0f);
        body(newer, now, bend);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.camera);
        const std::uint32_t first = newer.packets[newer.packets.size() - 2].first;
        std::size_t shared = 0, torn = 0, lost = 0;
        for (std::size_t i = first; i < newer.vertices.size(); ++i) {
            const Vertex &a = newer.vertices[i], &was = older.vertices[i];
            lost += std::fabs(before[i].x - was.x) > 0.05f || std::fabs(before[i].y - was.y) > 0.05f;
            for (std::size_t k = i + 1; k < newer.vertices.size(); ++k)
                if (const Vertex& b = newer.vertices[k]; a.x == b.x && a.y == b.y && a.q == b.q) {
                    ++shared;
                    torn += std::fabs(before[i].x - before[k].x) > 0.05f || std::fabs(before[i].y - before[k].y) > 0.05f;
                }
        }
        MHF_CHECK(shared > 60 && torn == 0 && lost == 0);
    }

    // A monster that runs beside the picture is many large triangles that agree among themselves: they are not the camera's.
    {
        const View then{{0, 0, 0}, 0}, now{{6, 0, 4}, 0.01f}, between{{3, 0, 2}, 0.005f};
        Frame older = field(then), newer = field(now), middle = field(between);
        const std::size_t place = 80 * 3;
        const auto monster = [](Frame& f, const View& view, float went) {
            for (int i = 0; i < 400; ++i)
                slab(f, view, {900.0f + static_cast<float>(i % 8) * 20 + went, static_cast<float>(i / 8 % 8) * 20.0f - 100, 600.0f + static_cast<float>(i / 64) * 20 - went * 0.5f}, 200u + static_cast<std::uint32_t>(i));
        };
        monster(older, then, 0);
        monster(newer, now, 40);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr && r.camera);
        // A tile that comes into view, which only the camera places.
        const std::size_t last = newer.vertices.size();
        slab(newer, now, {-200, 300, 900}, 700);
        slab(middle, between, {-200, 300, 900}, 700);
        matcher.match(older, newer, before);
        float worst = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const auto [x, y] = at(newer.vertices[last + i], before[last + i], 0.5f);
            const Vertex& m = middle.vertices[middle.vertices.size() - 3 + i];
            worst = std::max(worst, std::hypot(x - m.x, y - m.y));
        }
        MHF_CHECK(worst < 0.5f);
        MHF_CHECK(off({std::vector<Vertex>(newer.vertices.begin(), newer.vertices.begin() + place), {}, {}}, before, middle) < 0.5f);
    }

    // 2D: a mark that goes with a place of the world is followed; one that turns up elsewhere, and text that changed, are not.
    {
        Frame older, newer;
        rectangle(older, 100, 100, 16, 1);
        rectangle(older, 300, 100, 16, 2);
        rectangle(older, 50, 200, 8, 3);
        rectangle(newer, 110, 104, 16, 1);
        rectangle(newer, 300, 300, 16, 2);
        rectangle(newer, 50, 200, 8, 3);
        rectangle(newer, 58, 200, 8, 3);
        older.places = {{120, 150}, {400, 400}};
        newer.places = {{402, 398}, {130, 154}};
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr);
        const auto [x, y] = at(newer.vertices[0], before[0], 0.5f);
        MHF_CHECK(std::fabs(x - 105) < 0.01f && std::fabs(y - 102) < 0.01f);
        bool stay = true;
        for (std::size_t i = 6; i < before.size(); ++i) stay = stay && at(newer.vertices[i], before[i], 0.5f) == std::pair(newer.vertices[i].x, newer.vertices[i].y);
        MHF_CHECK(stay);
    }

    // A menu slides in and its list goes on by a row, with a place of the world behind it: its letters stay as they are drawn.
    // Followed one by one, some came from the row above, where the same letter was.
    {
        Frame older, newer;
        const std::uint32_t rows[4][5] = {{1, 2, 3, 4, 5}, {2, 1, 6, 3, 4}, {5, 5, 1, 2, 3}, {3, 6, 4, 1, 2}};
        for (int row = 0; row < 3; ++row)
            for (int letter = 0; letter < 5; ++letter) {
                rectangle(older, 100.0f + 10.0f * static_cast<float>(letter), 100.0f + 16.0f * static_cast<float>(row), 8, rows[row][letter]);
                rectangle(newer, 115.0f + 10.0f * static_cast<float>(letter), 100.0f + 16.0f * static_cast<float>(row), 8, rows[row + 1][letter]);
            }
        older.places = {{140, 120}};
        newer.places = {{141, 120}};
        MHF_CHECK(matcher.match(older, newer, before).cut == nullptr);
        bool stay = true;
        for (std::size_t i = 0; i < before.size(); ++i) stay = stay && at(newer.vertices[i], before[i], 0.5f) == std::pair(newer.vertices[i].x, newer.vertices[i].y);
        MHF_CHECK(stay);
    }

    // The rays of the sun: four tiles, each its neighbour mirrored, flat before a camera that turns. They go across the screen
    // on their own, and the edge of the screen cuts them elsewhere each time.
    {
        const View now{{0, 0, 0}, 0.12f};
        const Point start{260, 60, 0.0127f}, end{210, 85, 0.0120f}; // their middle on the screen, and Q
        Frame older = town({}, {-60, 80, 700}), newer = town(now, {-60, 80, 700});
        rays(older, start, 0.30f, 3.0f);
        const std::size_t first = newer.vertices.size();
        rays(newer, end, 0.36f, 1.0f);
        const Report r = matcher.match(older, newer, before);
        MHF_CHECK(r.cut == nullptr);
        float worst = 0;
        for (std::size_t i = first; i < newer.vertices.size(); ++i) {
            // Turned back about their middle, and as large as they were.
            const float x = newer.vertices[i].x - end.x, y = newer.vertices[i].y - end.y, c = std::cos(-0.06f), s = std::sin(-0.06f);
            worst = std::max(worst, std::hypot(before[i].x - (start.x + c * x - s * y), before[i].y - (start.y + s * x + c * y)));
        }
        MHF_CHECK(worst < 0.1f);
    }

    // A blow: a long blade of small triangles turns in the hands. Its point goes far from where its middle went, and no triangle
    // may stay behind.
    {
        Frame older = town({}, {-60, 80, 700}), newer = older;
        blade(older, 0.5f);
        const std::size_t first = newer.vertices.size();
        blade(newer, 0.1f);
        MHF_CHECK(matcher.match(older, newer, before).cut == nullptr);
        float worst = 0;
        for (std::size_t i = first; i < newer.vertices.size(); ++i) worst = std::max(worst, std::hypot(before[i].x - older.vertices[i].x, before[i].y - older.vertices[i].y));
        MHF_CHECK(worst < 0.1f);
    }

    MHF_CHECK(matcher.match({}, {}, before).cut == nullptr && before.empty());
}

} // namespace

int main() {
    for (const unsigned helpers : {0u, 1u, 3u}) scenes(helpers); // the threads that help change nothing
    return mhf::test::finish("frame_blend");
}
