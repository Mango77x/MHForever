// HUD size and widescreen for the game's 2D (frontend/hud_layout.hpp): the quest HUD shrinks into its corners, 2D over a
// widened 3D picture is narrowed toward its edge, the middle or the hunter it belongs to, and what covers the whole screen
// is left alone; Portable 3rd's HUD, all in one layer, the same. Made-up draws at the places the games use; no game data.

#include "hud_layout.hpp"

#include "check.hpp"

#include <cmath>
#include <span>
#include <vector>

using namespace mhf::psp;

namespace {

struct V {
    float x, y, u, v;
};

// A sprite as the renderers draw it: two triangles, the texture across all of it.
std::vector<V> sprite(float x1, float y1, float x2, float y2) {
    return {{x1, y1, 0, 0}, {x2, y1, 1, 0}, {x1, y2, 0, 1}, {x2, y1, 1, 0}, {x2, y2, 1, 1}, {x1, y2, 0, 1}};
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

constexpr std::uint32_t kScreen = 0x88000; // a shown framebuffer
constexpr std::uint32_t kLayer = 3;        // the clock's layer

HudLayout::Placement place(HudLayout &hud, std::vector<V> &v, std::uint32_t layer, int size) {
    HudLayout::Batch2d b;
    b.layer = layer;
    b.target = kScreen;
    b.textured = true;
    b.tex_width = b.tex_height = 512;
    return hud.place_2d(std::span<V>(v), b, size);
}

void hud_size() {
    HudLayout hud;
    auto clock = sprite(8, 8, 60, 56);
    MHF_CHECK(!place(hud, clock, kLayer, 50).resized()); // not on a screen shown yet
    hud.shown(kScreen);
    MHF_CHECK(hud.is_shown(kScreen) && !hud.is_shown(kScreen + 0x1000));

    clock = sprite(8, 8, 60, 56);
    HudLayout::Placement p = place(hud, clock, kLayer, 50);
    MHF_CHECK(near(p.scale, 0.5f) && p.ax == 0.0f && p.ay == 0.0f && p.narrow == 1.0f && !p.keep_scissor);
    MHF_CHECK(hud.in_quest_hud(kLayer) && !hud.in_quest_hud(kLayer + 1));
    MHF_CHECK(near(clock[0].x, 4.0f) && near(clock[0].y, 4.0f) && near(clock[4].x, 30.0f) && near(clock[4].y, 28.0f));
    MHF_CHECK(near(p.x(60.0f), 30.0f) && near(p.y(56.0f), 28.0f)); // the scissor follows
    auto bar = sprite(64, 10, 400, 20); // the rest of the layer: wherever it reaches
    p = place(hud, bar, kLayer, 50);
    MHF_CHECK(near(p.scale, 0.5f) && p.ax == 0.0f);

    auto map = sprite(330, 40, 460, 170); // the next layer: the minimap, then the item panel
    p = place(hud, map, kLayer + 1, 50);
    MHF_CHECK(near(p.scale, 0.5f) && p.ax == 480.0f && p.ay == 0.0f);
    auto items = sprite(312, 210, 340, 240);
    p = place(hud, items, kLayer + 1, 50);
    MHF_CHECK(near(p.scale, 0.5f) && p.ax == 480.0f && p.ay == 272.0f);
    auto message = sprite(100, 200, 300, 230); // a later layer keeps its size
    MHF_CHECK(!place(hud, message, kLayer + 3, 50).resized());
    auto fade = sprite(0, 0, 480, 272); // the whole screen
    MHF_CHECK(!place(hud, fade, kLayer, 50).resized());
    auto banner = sprite(0, 0, 480, 24); // a bar along its top: the frame of a quest's banners
    MHF_CHECK(!place(hud, banner, kLayer, 50).resized());
    auto full_size = sprite(8, 8, 60, 56);
    MHF_CHECK(!place(hud, full_size, kLayer, 100).resized());

    MHF_CHECK(hud.finish_flip(1)); // the quest HUD was drawn
    auto menu = sprite(100, 100, 200, 120);
    MHF_CHECK(!place(hud, menu, kLayer, 50).resized()); // no clock this flip: nothing is the HUD
    MHF_CHECK(!hud.finish_flip(2));
}

void texels() {
    HudLayout hud;
    hud.shown(kScreen);
    auto clock = sprite(8, 8, 60, 56);
    HudLayout::Batch2d b;
    b.layer = kLayer;
    b.target = kScreen;
    b.textured = true;
    b.tex_width = 64;
    b.tex_height = 64;
    const HudLayout::Placement p = hud.place_2d(std::span<V>(clock), b, 50);
    // Filtered once sized: pulled in by half a texel, and drawn clamped (no repeating pattern).
    MHF_CHECK(p.clamp);
    MHF_CHECK(near(clock[0].u, 0.5f / 64.0f) && near(clock[1].u, 1.0f - 0.5f / 64.0f) && near(clock[2].v, 1.0f - 0.5f / 64.0f));
}

void widescreen() {
    HudLayout hud;
    hud.shown(kScreen);
    hud.set_wide_aspect(2.0f);
    const float stretch = 2.0f / (480.0f / 272.0f);
    // A screen without 3D (a menu) keeps the PSP's shape, and its 2D is left alone.
    auto text = sprite(200, 100, 280, 120);
    MHF_CHECK(!place(hud, text, 7, 100).resized());
    MHF_CHECK(near(hud.picture_aspect(true), 480.0f / 272.0f));
    hud.finish_flip(1);

    // 3D: the picture is stretched to the window, 2D drawn over it narrowed so it keeps its shape.
    const auto ground = sprite(-100, 0, 580, 272);
    MHF_CHECK(hud.note_3d(std::span<const V>(ground), false, false, false) == 1.0f);
    MHF_CHECK(near(hud.picture_aspect(true), 2.0f) && near(hud.picture_aspect(false), 480.0f / 272.0f));
    text = sprite(200, 100, 280, 120);
    HudLayout::Placement p = place(hud, text, 7, 100);
    MHF_CHECK(near(p.narrow, 1.0f / stretch) && p.toward == 240.0f && p.scale == 1.0f);
    MHF_CHECK(near(text[0].x, 240.0f - 40.0f / stretch) && near(text[1].x, 240.0f + 40.0f / stretch) && text[0].y == 100.0f);
    // The quest HUD goes to the edge it sits at, after its own sizing.
    auto clock = sprite(8, 8, 60, 56);
    p = place(hud, clock, kLayer, 50);
    MHF_CHECK(p.toward == 0.0f && near(clock[4].x, 30.0f / stretch) && near(clock[4].y, 28.0f));
    auto map = sprite(330, 40, 460, 170);
    p = place(hud, map, kLayer + 1, 100);
    MHF_CHECK(p.toward == 480.0f && p.scale == 1.0f && near(map[4].x, 480.0f - 20.0f / stretch));
    // A fade over the whole screen stretches with the picture.
    auto fade = sprite(0, 0, 480, 272);
    MHF_CHECK(!place(hud, fade, 9, 100).resized());

    // A weather overlay as wide as the PSP's picture is widened with it; anything else is not.
    const auto sheet = sprite(0, -8, 480, 280);
    MHF_CHECK(near(hud.note_3d(std::span<const V>(sheet), false, true, false), stretch));
    MHF_CHECK(hud.note_3d(std::span<const V>(sheet), false, false, false) == 1.0f);
    auto widened = sheet;
    HudLayout::widen(std::span<V>(widened), stretch);
    MHF_CHECK(near(widened[0].x, 240.0f - 240.0f * stretch) && near(widened[4].x, 240.0f + 240.0f * stretch));

    // A name tag over a hunter's head keeps to the head: narrowed toward the figure under it, not the middle.
    const auto head = sprite(90, 120, 130, 200);
    hud.note_3d(std::span<const V>(head), false, false, true);
    auto letter = sprite(104, 104, 111, 118);
    p = place(hud, letter, 12, 100);
    MHF_CHECK(near(p.toward, 110.0f));
    auto next = sprite(112, 104, 119, 118); // the next letter of the same tag takes the same anchor
    p = place(hud, next, 12, 100);
    MHF_CHECK(near(p.toward, 110.0f));
    // In a quest the names come in the clock's layer, letter by letter: narrowed toward their own middle (a new name
    // counts as four letters wide), not to the edge as the HUD, never sized, and the scissor stays. The letters on a name
    // plate at the left are the HUD's.
    auto plate = sprite(24, 80, 96, 96);
    MHF_CHECK(place(hud, plate, kLayer, 50).toward == 0.0f);
    auto plate_letter = sprite(30, 82, 38, 96);
    p = place(hud, plate_letter, kLayer, 50);
    MHF_CHECK(near(p.scale, 0.5f) && p.toward == 0.0f && !p.keep_scissor);
    auto name = sprite(300, 60, 308, 74);
    p = place(hud, name, kLayer, 50);
    MHF_CHECK(p.scale == 1.0f && near(p.toward, 316.0f) && p.keep_scissor);
    name = sprite(308, 60, 316, 74);
    MHF_CHECK(near(place(hud, name, kLayer, 50).toward, 316.0f));
    MHF_CHECK(hud.finish_flip(2)); // with the clock: a quest

    // Off again: nothing is narrowed and the picture keeps the PSP's shape.
    hud.set_wide_aspect(0.0f);
    hud.note_3d(std::span<const V>(ground), false, false, false);
    text = sprite(200, 100, 280, 120);
    MHF_CHECK(!place(hud, text, 7, 100).resized());
    MHF_CHECK(near(hud.picture_aspect(true), 480.0f / 272.0f));
}

// Portable 3rd: the whole HUD in one layer, known from the last flip until its clock comes; the names in the layer before.
void one_layer() {
    constexpr std::uint32_t kHud = 12;
    HudLayout hud;
    hud.shown(kScreen);
    hud.set_wide_aspect(2.0f);
    const float stretch = 2.0f / (480.0f / 272.0f);
    const auto ground = sprite(-100, 0, 580, 272);
    const auto clock = sprite(2, 4, 69, 50);
    auto v = clock;
    place(hud, v, kHud, 50);
    MHF_CHECK(!hud.in_third_quest_hud(kHud)); // not known before the first flip with the clock
    MHF_CHECK(hud.finish_flip(1)); // its clock tells a quest too
    MHF_CHECK(hud.in_third_quest_hud(kHud) && !hud.in_third_quest_hud(kHud - 1) && !hud.in_quest_hud(kHud)); // the blade's

    hud.note_3d(std::span<const V>(ground), false, false, false);
    // Two hunters' names in one draw: each narrowed toward its own middle.
    v = sprite(100, 60, 108, 74);
    for (const auto &letter : {sprite(108, 60, 116, 74), sprite(300, 90, 308, 104)}) v.insert(v.end(), letter.begin(), letter.end());
    HudLayout::Placement p = place(hud, v, kHud - 1, 50);
    MHF_CHECK(p.names && p.keep_scissor && p.scale == 1.0f);
    MHF_CHECK(near(v[0].x, 108.0f - 8.0f / stretch) && near(v[10].x, 108.0f + 8.0f / stretch) && v[0].y == 60.0f);
    MHF_CHECK(near(v[12].x, 304.0f - 4.0f / stretch) && near(v[16].x, 304.0f + 4.0f / stretch));
    // Before the clock: the minimap and the item panel, to the right.
    v = sprite(330, 40, 460, 170);
    p = place(hud, v, kHud, 50);
    MHF_CHECK(p.ax == 480.0f && p.ay == 0.0f && p.toward == 480.0f);
    v = sprite(312, 210, 328, 218);
    p = place(hud, v, kHud, 50);
    MHF_CHECK(p.ax == 480.0f && p.ay == 272.0f && p.toward == 480.0f);
    // The clock and what hangs from it, to the left.
    v = clock;
    p = place(hud, v, kHud, 50);
    MHF_CHECK(p.ax == 0.0f && p.ay == 0.0f && p.toward == 0.0f && near(v[4].x, 34.5f / stretch) && near(v[4].y, 25.0f));
    // The icon over the hunter: its pieces toward the middle of the first one, so that it keeps its shape and place.
    v = sprite(200, 100, 219, 137);
    p = place(hud, v, kHud, 50);
    MHF_CHECK(near(p.ax, 219.0f) && near(p.ay, 118.5f) && near(p.toward, 219.0f));
    v = sprite(219, 100, 238, 137);
    p = place(hud, v, kHud, 50);
    MHF_CHECK(near(p.toward, 219.0f) && near(v[0].x, 219.0f) && near(v[4].x, 219.0f + 9.5f / stretch));
    // How many uses are left (nets, pickaxes), at the diamond's right: it goes with the icon, not to a corner.
    v = sprite(229, 125, 237, 139);
    p = place(hud, v, kHud, 50);
    MHF_CHECK(p.text && near(p.ax, 219.0f) && near(p.ay, 118.5f) && near(v[0].x, 219.0f + 5.0f / stretch) && near(v[0].y, 121.75f));
    // The text of both sides in one draw, each letter to its own corner.
    v = sprite(20, 102, 27, 116);
    const auto right = sprite(400, 240, 407, 254);
    v.insert(v.end(), right.begin(), right.end());
    p = place(hud, v, kHud, 50);
    MHF_CHECK(p.text && p.keep_scissor);
    MHF_CHECK(near(v[0].x, 10.0f / stretch) && near(v[0].y, 51.0f));
    MHF_CHECK(near(v[6].x, 480.0f - 40.0f / stretch) && near(v[6].y, 256.0f));
}

// A bowgun's sight keeps its size in the middle of the screen: Freedom's lines after the bars, and Portable 3rd's scope before
// the minimap.
void sights() {
    HudLayout hud;
    hud.shown(kScreen);
    auto v = sprite(8, 8, 60, 56);
    MHF_CHECK(near(place(hud, v, kLayer, 50).scale, 0.5f));
    for (const auto &line : {sprite(204, 134, 240, 138), sprite(237, 100, 241, 136), sprite(239, 133, 275, 137), sprite(238, 135, 242, 171)}) {
        v = line;
        MHF_CHECK(!place(hud, v, kLayer, 50).resized() && v[0].x == line[0].x && v[4].y == line[4].y);
    }
    v = sprite(8, 56, 24, 72); // the name plate comes after them
    MHF_CHECK(near(place(hud, v, kLayer, 50).scale, 0.5f));

    constexpr std::uint32_t kHud = 12;
    const auto clock = sprite(2, 4, 69, 50);
    const std::vector<std::vector<V>> scope = {
        sprite(153, 49, 160, 56),   sprite(240, 0, 337, 56),    sprite(320, 39, 376, 136),  sprite(320, 136, 376, 233), sprite(240, 216, 337, 272),
        sprite(143, 216, 240, 272), sprite(104, 136, 160, 233), sprite(104, 39, 160, 136),  sprite(143, 0, 240, 56),    sprite(320, 49, 327, 56),
        sprite(320, 216, 327, 223), sprite(153, 216, 160, 223), sprite(233, 10, 246, 18),   sprite(233, 254, 246, 262), sprite(358, 129, 366, 143),
        sprite(115, 129, 123, 143), sprite(239, 0, 240, 68),    sprite(308, 135, 480, 136), sprite(239, 204, 240, 272), sprite(0, 135, 172, 136),
        sprite(232, 128, 248, 144), sprite(239, 98, 240, 128),  sprite(247, 135, 277, 136), sprite(239, 143, 240, 173), sprite(202, 135, 232, 136)};
    HudLayout third;
    third.shown(kScreen);
    v = clock;
    place(third, v, kHud, 50);
    third.finish_flip(1);
    for (int flip = 2; flip < 4; ++flip) { // the same in every flip
        for (const auto &piece : scope) {
            v = piece;
            MHF_CHECK(!place(third, v, kHud, 50).resized());
        }
        v = sprite(330, 40, 375, 85); // the minimap after it, inside the ring's width, and the item panel: each to its own corner
        HudLayout::Placement p = place(third, v, kHud, 50);
        MHF_CHECK(near(p.scale, 0.5f) && p.ax == 480.0f && p.ay == 0.0f);
        v = sprite(321, 252, 329, 270);
        p = place(third, v, kHud, 50);
        MHF_CHECK(near(p.scale, 0.5f) && p.ax == 480.0f && p.ay == 272.0f);
        v = clock;
        MHF_CHECK(near(place(third, v, kHud, 50).scale, 0.5f));
        third.finish_flip(static_cast<std::uint64_t>(flip));
    }
    // Widescreen: round, in the middle, and its long lines still start at the screen's edges. The same at every size.
    for (const int size : {100, 50}) {
        third.set_wide_aspect(2.0f);
        const float stretch = 2.0f / (480.0f / 272.0f);
        const auto ground = sprite(-100, 0, 580, 272);
        third.note_3d(std::span<const V>(ground), false, false, false);
        for (const auto &piece : scope) {
            v = piece;
            place(third, v, kHud, size);
            const float left = piece[0].x == 0.0f ? 0.0f : 240.0f + (piece[0].x - 240.0f) / stretch;
            const float right = piece[4].x == 480.0f ? 480.0f : 240.0f + (piece[4].x - 240.0f) / stretch;
            MHF_CHECK(near(v[0].x, left) && near(v[4].x, right) && v[0].y == piece[0].y && v[4].y == piece[4].y);
        }
        v = clock;
        place(third, v, kHud, size);
        third.finish_flip(10);
    }
    // Without a scope the sharpness comes first, and nothing is taken for one.
    v = sprite(67, 21, 97, 33);
    MHF_CHECK(place(third, v, kHud, 50).toward == 0.0f && near(v[0].y, 10.5f));
    v = sprite(330, 40, 376, 85);
    MHF_CHECK(near(place(third, v, kHud, 50).scale, 0.5f));
}

} // namespace

int main() {
    hud_size();
    texels();
    widescreen();
    one_layer();
    sights();
    return mhf::test::finish("hud layout");
}
