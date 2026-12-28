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

private:
    using Floats = std::array<ctr::Pica::Vec4, 96>;
    static bool is(float value, float wanted) { return std::fabs(std::fabs(value) - wanted) < 1e-6f; }

    // By the uniforms the title set: a flat picture of the top screen's size.
    static bool may_be_hud(const Floats& floats) {
        constexpr float kDown = 1.0f / 120.0f, kAcross = 1.0f / 200.0f;
        if (!mh3u_) return is(floats[24][3], kDown) && is(floats[25][2], kAcross);
        return (is(floats[8][2], kDown) && is(floats[9][3], kAcross)) || (is(floats[12][3], kDown) && is(floats[12][2], kAcross));
    }

    // The screens lie on their side: across them is the clip space's y, from 1 at the left to -1 at the right; down them
    // is its x, from 1 at the top.
    static void shrink(ctr::Pica::Vertex* vertices, std::size_t count) {
        float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& at = vertices[i].clip;
            // Flat, as nothing in the world is. 3 Ultimate puts the bars at a distance, all of each piece at the same one.
            if (std::fabs(at[3] - (mh3u_ ? vertices[0].clip[3] : 1.0f)) > 1e-3f || at[3] < 0.5f) return;
            if (mh3u_ && std::fabs(at[2] / at[3] + 0.906f) > 0.001f) return; // not at the HUD's depth
            const float x = 200.0f - at[1] / at[3] / narrowed_ * 200.0f, y = 120.0f - at[0] / at[3] * 120.0f; // the 3DS's pixels
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
        float across = narrowed_, down = 1.0f; // the corner it goes to
        const bool top_left = right <= 300 && bottom <= 112 &&
                              ((left <= 48 && top <= 40) || (bottom <= 50 && right <= 290) || right <= 130);
        const bool top_right = left >= 250 && right <= 410 && bottom <= 165;
        const bool bottom_right = left >= 250 && right <= 410 && top >= 180;
        if (!top_left) {
            if (!top_right && !bottom_right) return;
            across = -narrowed_;
            if (bottom_right) down = -1.0f;
        }
        for (std::size_t i = 0; i < count; ++i) {
            auto& at = vertices[i].clip;
            at[0] = down * at[3] + (at[0] - down * at[3]) * size_;
            at[1] = across * at[3] + (at[1] - across * at[3]) * size_;
        }
    }

    static inline float size_{1.0f};
    static inline float narrowed_{1.0f};
    static inline bool mh3u_{};
};

} // namespace mhf::mh4u
