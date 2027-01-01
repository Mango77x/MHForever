#pragma once

// HUD scale in Monster Hunter 3 Ultimate for Wii U: which corner of the television's picture each piece of the hunting HUD
// shrinks into. The counterpart of the 3DS games' (games/mh4u/hud_size.hpp), in this version's pixels: 1920 by 1080, from
// the top left.
//
// The game draws the HUD after the world, without the depth test, in two ways:
//   - pictures and letters: a point each, which a geometry shader makes a rectangle. The shader's numbers hold where they
//     stand and how deep: the HUD has two depths of its own, and what hangs over a head has that head's.
//   - the clock, the bars and the names' frames: strips of four vertices, many in a draw, which stand in the world 170 units
//     before the camera as the 3DS version's do.
// Each piece has its own corner: together they reach as far as the longest bar.

#include <array>
#include <cmath>

namespace mhf::mh3u_wiiu::hud {

enum class Corner { None, TopLeft, TopRight, BottomRight };

struct Box {
    float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
    void add(float x, float y) { left = std::fmin(left, x), right = std::fmax(right, x), top = std::fmin(top, y), bottom = std::fmax(bottom, y); }
};

inline Corner corner(const Box& b) {
    // A bowgun's scope has an arrow from the middle of each edge, with marks over it: no part of the bars, nor of the map.
    const float x = 0.5f * (b.left + b.right), y = 0.5f * (b.top + b.bottom);
    if (std::fabs(x - 960) <= 7 && b.right - b.left <= 135 && b.top <= 0 && (b.bottom >= 135 || b.bottom <= 18)) return Corner::None;
    if (std::fabs(y - 540) <= 7 && b.bottom - b.top <= 110 && b.right >= 1800 && b.right - b.left >= 270) return Corner::None;
    // The health and stamina bars along the top edge, longer after a steak, with "MAX" at their ends for a moment.
    if (b.bottom <= 112 && b.left < 1700) return Corner::TopLeft;
    // The clock, the sharpness, and the names with the marks of what each is under.
    if (b.left <= 420 && b.right <= 760 && b.bottom <= 430) return Corner::TopLeft;
    if (b.left >= 1400 && b.right <= 1940) return b.bottom <= 560 ? Corner::TopRight : b.top >= 780 ? Corner::BottomRight : Corner::None;
    return Corner::None;  // a talk, a message in the middle
}

// The shader's numbers, as many as tell a HUD's draw and its place.
using Numbers = std::array<float, 50>;

// A draw of pictures or letters: across the screen from -1 to 1 in 1920 steps, at one of the HUD's depths.
inline bool is_sprites(const Numbers& n) {
    const auto about = [](float a, float b) { return std::fabs(a - b) < 2e-4f; };
    return about(n[48], 1 / 960.0f) && about(n[49], -1 / 540.0f) && (about(n[22], -0.9059f) || about(n[22], -0.84f));
}
inline void add_sprite(Box& box, const Numbers& n, float x0, float y0, float x1, float y1) {
    for (const float x : {x0, x1})
        for (const float y : {y0, y1}) box.add(n[32] * x + n[33] * y + n[35], n[36] * x + n[37] * y + n[39]);
}

// A strip's vertex; false when it does not stand where the HUD does.
inline bool add_vertex(Box& box, const Numbers& n, float x, float y, float z) {
    const auto row = [&](int r) { return n[4 * r] * x + n[4 * r + 1] * y + n[4 * r + 2] * z + n[4 * r + 3]; };
    const float w = row(3);
    if (std::fabs(w - 170.17f) > 0.2f || std::fabs(row(2) / w - 0.906f) > 0.001f) return false;
    box.add((row(0) / w + 1) * 960, (1 - row(1) / w) * 540);
    return true;
}

// Where a picture's whole area goes so that what hangs from `corner` is drawn at `size` of its own size.
struct Area {
    float x, y, w, h;
};
inline Area shrink(const Area& a, Corner corner, float size) {
    if (corner == Corner::None) return a;
    const float w = a.w * size, h = a.h * size;
    return {corner == Corner::TopLeft ? a.x : a.x + a.w - w, corner == Corner::BottomRight ? a.y + a.h - h : a.y, w, h};
}

}  // namespace mhf::mh3u_wiiu::hud
