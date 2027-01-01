#pragma once

// The quest HUD smaller than the 3DS draws it, for Monster Hunter 4 Ultimate and 3 Ultimate (docs/15-mh4u-plan.md). Each
// piece is moved and shrunk toward the corner of the top screen it belongs to, after its vertices are shaded: the clock,
// the bars and the names to the top left, the map to the top right, the items to the bottom right. What stands elsewhere
// (messages, menus, dialogs) keeps its size.
//
// The names over people's heads are drawn like the HUD but must stay over them. 4 Ultimate gives those another projection
// than the layouts' (rows c24 and c25 of the uniforms); 3 Ultimate draws its HUD at a depth of its own.

#include "pica.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace mhf::mh4u {

class HudSize {
public:
    // `percent` of the HUD's own size; 100, or outside a quest or in its menu, leaves every draw as it is. `narrowed` is the share of the
    // width the layouts have in widescreen (Widescreen::layout_width). Called between two runs of the title.
    static void set(ctr::Pica& pica, int percent, bool in_quest, float narrowed, bool mh3u) {
        const bool on = in_quest && percent < 100;
        size_ = static_cast<float>(std::clamp(percent, 50, 100)) / 100.0f;
        narrowed_ = narrowed;
        mh3u_ = mh3u;
        pica.set_layout_mover(on ? &may_be_hud : nullptr, on ? &shrink : nullptr);
    }

    // The corner a piece goes to, by the box it takes on the 3DS's top screen (400 x 240 pixels).
    enum class Corner { None, TopLeft, TopRight, BottomRight };
    static Corner corner(float left, float right, float top, float bottom, bool mh3u = false) {
        if (mh3u && scope(left, right, top, bottom)) return Corner::None;
        // 3 Ultimate has the marks of what the hunter is under in a row below the name, and "MAX" at the end of a bar that
        // has just grown, lower than the bars.
        if (mh3u && ((right <= 300 && bottom <= 60) || (left >= 340 && top < 14 && bottom <= 24))) return Corner::TopLeft;
        // The health and stamina bars, alone along the top edge: with 150 of each they reach the other side of the screen.
        const bool bars = left >= 36 && bottom <= 16.5f;
        if (bars || (right <= 300 && bottom <= 112 &&
                     ((left <= 48 && top <= (mh3u ? 44 : 40)) || (bottom <= 50 && right <= 290) || right <= 130)))
            return Corner::TopLeft;
        if (left < 250 || right > 410) return Corner::None;
        // A bowgun's ammunition stands over the items, from 177 in 4 Ultimate and from 192 in 3 Ultimate.
        return bottom <= 165 ? Corner::TopRight : top >= (mh3u ? 180 : 174) ? Corner::BottomRight : Corner::None;
    }

    // 3 Ultimate's scope comes with the bars, piece by piece. Of what it has in the middle of an edge, the arrow from the top
    // (188,-4 to 212,38) and the two marks over it are where the bars are, and the one from the right (318,111 to 404,129) where the
    // map is. A bar's end, which may stand in the middle too, is neither as tall nor as high up.
    static bool scope(float left, float right, float top, float bottom) {
        const float x = 0.5f * (left + right), y = 0.5f * (top + bottom);
        return (std::fabs(x - 200.0f) <= 1.5f && right - left <= 30 && top <= 0 && (bottom >= 30 || bottom <= 4)) ||
               (std::fabs(y - 120.0f) <= 1.5f && bottom - top <= 24 && right >= 400 && right - left >= 60);
    }

    // Whether a piece's corner lies as flat as its first one, as nothing in the world does. 3 Ultimate places the HUD in
    // the world, 170 units before the camera: the rounding of its sums moves the corners of a piece apart, more the
    // farther the hunter is from the area's centre.
    static bool flat(float depth, float first, bool mh3u) {
        return std::fabs(depth - (mh3u ? first : 1.0f)) <= (mh3u ? 0.1f : 1e-3f) && depth >= 0.5f;
    }

private:
    using Floats = std::array<ctr::Pica::Vec4, 96>;
    static bool is(float value, float wanted) { return std::fabs(std::fabs(value) - wanted) < 1e-6f; }

    // By the uniforms the title set: a flat picture of the top screen's size.
    static bool may_be_hud(const Floats& floats) {
        constexpr float kDown = 1.0f / 120.0f, kAcross = 1.0f / 200.0f;
        if (!mh3u_) return is(floats[24][3], kDown) && is(floats[25][2], kAcross);
        return (is(floats[8][2], kDown) && is(floats[9][3], kAcross)) || (is(floats[12][3], kDown) && is(floats[12][2], kAcross));
    }

    struct Box {
        float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
    };

    // The screens lie on their side: across them is the clip space's y, from 1 at the left to -1 at the right; down them
    // is its x, from 1 at the top.
    static Box box_of(const ctr::Pica::Vertex* vertices, std::size_t count) {
        Box b;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& at = vertices[i].clip;
            const float x = 200.0f - at[1] / at[3] / narrowed_ * 200.0f, y = 120.0f - at[0] / at[3] * 120.0f; // the 3DS's pixels
            b = {std::min(b.left, x), std::max(b.right, x), std::min(b.top, y), std::max(b.bottom, y)};
        }
        return b;
    }

    static void move(ctr::Pica::Vertex* vertices, std::size_t count, Corner to) {
        if (to == Corner::None) return;
        const float across = to == Corner::TopLeft ? narrowed_ : -narrowed_, down = to == Corner::BottomRight ? -1.0f : 1.0f;
        for (std::size_t i = 0; i < count; ++i) {
            auto& at = vertices[i].clip;
            at[0] = down * at[3] + (at[0] - down * at[3]) * size_;
            at[1] = across * at[3] + (at[1] - across * at[3]) * size_;
        }
    }

    static void shrink(ctr::Pica::Vertex* vertices, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            const auto& at = vertices[i].clip;
            if (!flat(at[3], vertices[0].clip[3], mh3u_)) return;
            if (mh3u_ && std::fabs(at[2] / at[3] + 0.906f) > 0.001f) return; // not at the HUD's depth
        }
        const Box whole = box_of(vertices, count);
        // 3 Ultimate draws the clock, the bars, the name and whatever else has the same picture at once, four vertices a
        // piece. The corner is each piece's: together they reach as far as the longest bar, or a message in the middle.
        if (mh3u_ && count > 4 && count % 4 == 0 && whole.left <= 8 && whole.top <= 8) {
            for (std::size_t i = 0; i < count; i += 4) {
                const Box b = box_of(vertices + i, 4);
                move(vertices + i, 4, corner(b.left, b.right, b.top, b.bottom, true));
            }
            return;
        }
        move(vertices, count, corner(whole.left, whole.right, whole.top, whole.bottom, mh3u_));
    }

    static inline float size_{1.0f};
    static inline float narrowed_{1.0f};
    static inline bool mh3u_{};
};

} // namespace mhf::mh4u
