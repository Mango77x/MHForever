#pragma once

// Where the 3DS's two screens go in the window (docs/15-mh4u-plan.md, M9): one over the other as on the console, side by
// side, or one screen filling the window with the other as a small picture in a corner, so that a game made for two
// screens can be played on one without losing the touch screen. Every layout keeps the screens' proportions.

#include <algorithm>
#include <array>
#include <string>

namespace mhf::ctr {

enum class ScreenLayout {
    Stacked,    // the top screen over the bottom one, as on the console
    TopCorner,  // the top screen fills the window, the touch screen in its bottom right corner
    TopOnly,    // only the top screen
    BottomMain, // the touch screen fills the window, the top screen in its top left corner
    SideBySide, // the top screen on the left, the touch screen on its right
};
inline constexpr int kScreenLayouts = 5;

// A rectangle as fractions of the window, from its top left corner.
struct ScreenRect {
    float x0{}, y0{}, x1{}, y1{};
    bool shown{};
    [[nodiscard]] bool contains(float x, float y) const { return shown && x >= x0 && x < x1 && y >= y0 && y < y1; }
};

struct ScreenPlacement {
    ScreenRect top;
    ScreenRect bottom;
    bool bottom_first{}; // the bottom screen is drawn first, the top one over it
};

// Which corner the small screen goes to, clockwise from the top left.
enum class ScreenCorner { TopLeft, TopRight, BottomRight, BottomLeft };
inline constexpr int kScreenCorners = 4;

// How much of the window's width a screen shown in a corner takes.
inline constexpr float kCornerShare = 0.32f;

// The layouts' names for the command line and the settings, and back.
inline const char* layout_name(ScreenLayout layout) {
    static const std::array<const char*, kScreenLayouts> names = {"stacked", "top-corner", "top", "bottom-corner", "side"};
    return names[static_cast<std::size_t>(layout)];
}
inline bool parse_layout(const std::string& name, ScreenLayout& out) {
    for (int i = 0; i < kScreenLayouts; ++i) {
        if (name == layout_name(static_cast<ScreenLayout>(i))) {
            out = static_cast<ScreenLayout>(i);
            return true;
        }
    }
    return false;
}

// The size in the console's pixels that a layout shows, for the window's first size.
inline void layout_size(ScreenLayout layout, int& width, int& height) {
    switch (layout) {
    case ScreenLayout::Stacked: width = 400; height = 480; return;
    case ScreenLayout::BottomMain: width = 320; height = 240; return;
    case ScreenLayout::SideBySide: width = 720; height = 240; return;
    default: width = 400; height = 240; return;
    }
}

// Where each screen goes in a window of `width` x `height` pixels.
// `corner` is where the small screen of TopCorner and BottomMain goes.
inline ScreenPlacement place_screens(ScreenLayout layout, int width, int height, ScreenCorner corner = ScreenCorner::BottomRight) {
    const float w = static_cast<float>(std::max(width, 1));
    const float h = static_cast<float>(std::max(height, 1));
    // The largest rectangle of `aspect` (width over height, in pixels) centred in the window.
    const auto fit = [&](float aspect) {
        float rw = w;
        float rh = w / aspect;
        if (rh > h) {
            rh = h;
            rw = h * aspect;
        }
        const float x = (w - rw) / 2;
        const float y = (h - rh) / 2;
        return ScreenRect{x / w, y / h, (x + rw) / w, (y + rh) / h, true};
    };
    // A screen of `aspect` in a corner of `main`, as wide as kCornerShare of it.
    const bool right = corner == ScreenCorner::TopRight || corner == ScreenCorner::BottomRight;
    const bool lower = corner == ScreenCorner::BottomRight || corner == ScreenCorner::BottomLeft;
    const auto in_corner = [&](const ScreenRect& main, float aspect) {
        const float main_w = (main.x1 - main.x0) * w;
        const float cw = main_w * kCornerShare;
        const float ch = cw / aspect;
        const float x = right ? main.x1 * w - cw : main.x0 * w;
        const float y = lower ? main.y1 * h - ch : main.y0 * h;
        return ScreenRect{x / w, y / h, (x + cw) / w, (y + ch) / h, true};
    };
    constexpr float kTop = 400.0f / 240.0f;
    constexpr float kBottom = 320.0f / 240.0f;
    ScreenPlacement p;
    switch (layout) {
    case ScreenLayout::Stacked: {
        const ScreenRect all = fit(400.0f / 480.0f);
        const float mid = (all.y0 + all.y1) / 2;
        const float inset = (all.x1 - all.x0) * 40.0f / 400.0f;
        p.top = {all.x0, all.y0, all.x1, mid, true};
        p.bottom = {all.x0 + inset, mid, all.x1 - inset, all.y1, true};
        break;
    }
    case ScreenLayout::TopCorner:
        p.top = fit(kTop);
        p.bottom = in_corner(p.top, kBottom);
        break;
    case ScreenLayout::TopOnly:
        p.top = fit(kTop);
        break;
    case ScreenLayout::BottomMain:
        p.bottom = fit(kBottom);
        p.top = in_corner(p.bottom, kTop);
        p.bottom_first = true;
        break;
    case ScreenLayout::SideBySide: {
        const ScreenRect all = fit(720.0f / 240.0f);
        const float split = all.x0 + (all.x1 - all.x0) * 400.0f / 720.0f;
        p.top = {all.x0, all.y0, split, all.y1, true};
        p.bottom = {split, all.y0, all.x1, all.y1, true};
        break;
    }
    }
    return p;
}

} // namespace mhf::ctr
