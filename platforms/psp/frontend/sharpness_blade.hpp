#pragma once

// The sharpness gauge on the game's own blade (LiveSettings::sharpness_left). Freedom Unite draws the blade of its
// sharpness gauge as one white sprite, tinted with the current colour, then its outline and handle over it. The renderer
// draws that white sprite once more right after it, cut to the part worn away and darkened, with a light edge where
// what is left ends: the darkening takes the blade's shape from the texture actually drawn (the game's or a texture
// pack's, whose blade may be smaller in the same place) and goes wherever the HUD's size and the widescreen picture put
// the sprite. Pure geometry here; gl_backend.cpp (sharpness_overlay) finds the sprite and reads its texels.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace mhf::psp {

// Where the game draws the white blade, in the quest HUD's layer at full size (measured with MHF_HUD_LOG, EU, 2026-12-13;
// the outline and handle come next, at (60,29)-(104,41)): the box of its sprite in the 480x272 canvas.
inline constexpr float kSharpnessBladeBox[4] = {60.0f, 32.0f, 104.0f, 40.0f};

template <typename Box> bool is_sharpness_blade(const Box &b) {
    return std::fabs(b.x1 - kSharpnessBladeBox[0]) < 1.5f && std::fabs(b.y1 - kSharpnessBladeBox[1]) < 1.5f &&
           std::fabs(b.x2 - kSharpnessBladeBox[2]) < 1.5f && std::fabs(b.y2 - kSharpnessBladeBox[3]) < 1.5f;
}

// Portable 3rd's, white too and drawn before its outline, at (73,19)-(120,35) (measured 2026-12-25; the HD Ver. alike).
// Its hilt end reaches under the outline's handle: what shows starts at x 77.
inline constexpr float kThirdSharpnessBladeBox[4] = {66.0f, 22.0f, 117.0f, 32.0f};
inline constexpr float kThirdSharpnessBladeShown = 77.0f;

template <typename Box> bool is_third_sharpness_blade(const Box &b) {
    return std::fabs(b.x1 - kThirdSharpnessBladeBox[0]) < 1.5f && std::fabs(b.y1 - kThirdSharpnessBladeBox[1]) < 1.5f &&
           std::fabs(b.x2 - kThirdSharpnessBladeBox[2]) < 1.5f && std::fabs(b.y2 - kThirdSharpnessBladeBox[3]) < 1.5f;
}

// The columns of the blade in the picture: among `width` x `height` RGBA8 texels (rows from the top), the first and
// past-the-last column with a texel more than a quarter opaque, as fractions of `width`. std::nullopt when none is.
inline std::optional<std::array<float, 2>> blade_columns(std::span<const std::uint8_t> rgba, int width, int height) {
    if (width <= 0 || height <= 0 || rgba.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u) {
        return std::nullopt;
    }
    int first = width, last = -1;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u + 3u] > 64u) {
                first = std::min(first, x);
                last = std::max(last, x);
            }
        }
    }
    if (last < first) return std::nullopt;
    return std::array<float, 2>{static_cast<float>(first) / static_cast<float>(width),
                                static_cast<float>(last + 1) / static_cast<float>(width)};
}

// A sprite drawn as triangles whose corners share two x and two u (an axis-aligned rectangle; x may run against u),
// cut to the texture columns u0..u1: the corners outside are moved in, x with u. False (and the vertices left as they
// were) when it is not such a rectangle or the columns miss it.
template <typename Vertex> bool cut_sprite_to_columns(std::span<Vertex> sprite, float u0, float u1) {
    if (sprite.size() < 3) return false;
    float u_lo = sprite[0].u, u_hi = sprite[0].u, x_at_lo = sprite[0].x, x_at_hi = sprite[0].x;
    for (const Vertex &v : sprite) {
        if (v.u < u_lo) u_lo = v.u, x_at_lo = v.x;
        if (v.u > u_hi) u_hi = v.u, x_at_hi = v.x;
    }
    if (u_hi - u_lo < 1e-6f) return false;
    for (const Vertex &v : sprite) { // two columns only
        const bool lo = std::fabs(v.u - u_lo) < 1e-6f, hi = std::fabs(v.u - u_hi) < 1e-6f;
        if (!lo && !hi) return false;
        if (std::fabs(v.x - (lo ? x_at_lo : x_at_hi)) > 1e-3f) return false;
    }
    const float a = std::max(std::min(u0, u1), u_lo), b = std::min(std::max(u0, u1), u_hi);
    if (b - a < 1e-6f) return false;
    const auto x_of = [&](float u) { return x_at_lo + (u - u_lo) / (u_hi - u_lo) * (x_at_hi - x_at_lo); };
    for (Vertex &v : sprite) {
        const float u = std::fabs(v.u - u_lo) < 1e-6f ? a : b;
        v.x = x_of(u);
        v.u = u;
    }
    return true;
}

// The blade's columns (hilt side first) without what a handle covers, up to `shown` of the way from the sprite's hilt
// edge (column `hilt_edge`) to its other edge (column `tip_edge`).
inline std::array<float, 2> blade_past_handle(std::array<float, 2> blade, float hilt_edge, float tip_edge, float shown) {
    const float start = hilt_edge + (tip_edge - hilt_edge) * shown;
    const bool covered = tip_edge > hilt_edge ? blade[0] < start && start < blade[1] : blade[0] > start && start > blade[1];
    if (covered) blade[0] = start;
    return blade;
}

// The parts to draw over the blade, in texture columns: `worn` from where what is left ends to the tip, and `edge`, a
// thin band across that point (none when the colour is whole or gone). `blade` is the blade's columns (hilt side first:
// blade[0] is at the hilt, blade[1] at the tip, whichever way u runs), `left` 0..1, `edge_width` in columns.
struct BladeParts {
    std::optional<std::array<float, 2>> worn, edge;
};
inline BladeParts blade_parts(std::array<float, 2> blade, float left, float edge_width) {
    BladeParts parts;
    left = std::clamp(left, 0.0f, 1.0f);
    const float cut = blade[0] + (blade[1] - blade[0]) * left;
    if (left < 1.0f) parts.worn = std::array<float, 2>{cut, blade[1]};
    if (left > 0.0f && left < 1.0f) parts.edge = std::array<float, 2>{cut - edge_width * 0.5f, cut + edge_width * 0.5f};
    return parts;
}

} // namespace mhf::psp
