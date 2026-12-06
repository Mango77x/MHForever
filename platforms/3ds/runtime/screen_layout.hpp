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

// A part of the touch screen shown on its own over the top screen, such as a quest's map: `source` in fractions of the
// touch screen, `dest` in fractions of the window. A touch on it lands on that part of the touch screen.
struct ScreenView {
    ScreenRect source;
    ScreenRect dest;
};
inline constexpr int kMaxViews = 2;

struct ScreenPlacement {
    ScreenRect top;
    ScreenRect bottom;
    bool bottom_first{}; // the bottom screen is drawn first, the top one over it
    std::array<ScreenView, kMaxViews> views{};
    int view_count{};
};

// Which corner the small screen goes to, clockwise from the top left.
enum class ScreenCorner { TopLeft, TopRight, BottomRight, BottomLeft };
inline constexpr int kScreenCorners = 4;

// How much of the top screen's width a screen shown in a corner takes, and each part of the touch screen shown on its own
// (add_views), at the default size; --corner-size scales both.
inline constexpr float kCornerShare = 0.21f;
inline constexpr float kViewShare = 0.18f;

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

// The top screen's own shape; a title made wider (MH4U's widescreen) shows it as wide as the window asks.
inline constexpr float kTopAspect = 400.0f / 240.0f;

// The size in the console's pixels that a layout shows, for the window's first size.
inline void layout_size(ScreenLayout layout, int& width, int& height, float top_aspect = kTopAspect) {
    const int top = static_cast<int>(240.0f * top_aspect + 0.5f);
    switch (layout) {
    case ScreenLayout::Stacked: width = top; height = 480; return;
    case ScreenLayout::BottomMain: width = 320; height = 240; return;
    case ScreenLayout::SideBySide: width = top + 320; height = 240; return;
    default: width = top; height = 240; return;
    }
}

// Where each screen goes in a window of `width` x `height` pixels.
// `corner` is where the small screen of TopCorner and BottomMain goes.
// `top_aspect` is the top screen's shape (width over height). `corner_share` is how much of the main screen's width the
// small one takes.
inline ScreenPlacement place_screens(ScreenLayout layout, int width, int height, ScreenCorner corner = ScreenCorner::BottomRight,
                                     float top_aspect = kTopAspect, float corner_share = kCornerShare) {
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
    // A screen of `aspect` in a corner of `main`, as wide as `corner_share` of it.
    const bool right = corner == ScreenCorner::TopRight || corner == ScreenCorner::BottomRight;
    const bool lower = corner == ScreenCorner::BottomRight || corner == ScreenCorner::BottomLeft;
    const auto in_corner = [&](const ScreenRect& main, float aspect) {
        const float main_w = (main.x1 - main.x0) * w;
        const float cw = main_w * corner_share;
        const float ch = cw / aspect;
        const float x = right ? main.x1 * w - cw : main.x0 * w;
        const float y = lower ? main.y1 * h - ch : main.y0 * h;
        return ScreenRect{x / w, y / h, (x + cw) / w, (y + ch) / h, true};
    };
    const float kTop = top_aspect;
    const float top_w = 240.0f * top_aspect; // the top screen's width, in the bottom screen's pixels
    constexpr float kBottom = 320.0f / 240.0f;
    ScreenPlacement p;
    switch (layout) {
    case ScreenLayout::Stacked: {
        const ScreenRect all = fit(top_w / 480.0f);
        const float mid = (all.y0 + all.y1) / 2;
        const float inset = (all.x1 - all.x0) * (top_w - 320.0f) / 2 / top_w;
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
        const ScreenRect all = fit((top_w + 320.0f) / 240.0f);
        const float split = all.x0 + (all.x1 - all.x0) * top_w / (top_w + 320.0f);
        p.top = {all.x0, all.y0, split, all.y1, true};
        p.bottom = {split, all.y0, all.x1, all.y1, true};
        break;
    }
    }
    return p;
}

// Parts of the touch screen, in its pixels (320 x 240), shown down the `corner` side of the top screen, the first
// in the corner and the next beside it towards the middle. Each is as wide as `share` of the top screen.
struct TouchPart {
    int x{}, y{}, width{}, height{};
};
inline void add_views(ScreenPlacement& p, const TouchPart* parts, int count, int width, int height, ScreenCorner corner, float share = kViewShare) {
    const float w = static_cast<float>(std::max(width, 1));
    const float h = static_cast<float>(std::max(height, 1));
    const bool right = corner == ScreenCorner::TopRight || corner == ScreenCorner::BottomRight;
    const bool lower = corner == ScreenCorner::BottomRight || corner == ScreenCorner::BottomLeft;
    const ScreenRect& main = p.top;
    const float main_w = (main.x1 - main.x0) * w;
    const float margin = main_w * 0.01f;
    float y = lower ? main.y1 * h - margin : main.y0 * h + margin;
    p.view_count = 0;
    for (int i = 0; i < count && p.view_count < kMaxViews; ++i) {
        const TouchPart& part = parts[i];
        const float vw = main_w * share;
        const float vh = vw * static_cast<float>(part.height) / static_cast<float>(std::max(part.width, 1));
        const float x = right ? main.x1 * w - margin - vw : main.x0 * w + margin;
        const float y0 = lower ? y - vh : y;
        ScreenView& v = p.views[static_cast<std::size_t>(p.view_count++)];
        v.source = {static_cast<float>(part.x) / 320.0f, static_cast<float>(part.y) / 240.0f, static_cast<float>(part.x + part.width) / 320.0f,
                    static_cast<float>(part.y + part.height) / 240.0f, true};
        v.dest = {x / w, y0 / h, (x + vw) / w, (y0 + vh) / h, true};
        y = lower ? y0 - margin : y0 + vh + margin;
    }
}

// Where a point of the window touches the touch screen, in its pixels, if a view or the screen itself is there.
inline bool touch_at(const ScreenPlacement& p, float x, float y, int& tx, int& ty) {
    const auto map = [&](const ScreenRect& dest, const ScreenRect& source) {
        const float fx = source.x0 + (x - dest.x0) / std::max(dest.x1 - dest.x0, 1e-6f) * (source.x1 - source.x0);
        const float fy = source.y0 + (y - dest.y0) / std::max(dest.y1 - dest.y0, 1e-6f) * (source.y1 - source.y0);
        tx = std::clamp(static_cast<int>(fx * 320), 0, 319);
        ty = std::clamp(static_cast<int>(fy * 240), 0, 239);
    };
    for (int i = p.view_count - 1; i >= 0; --i) { // the views are drawn last, over everything
        const ScreenView& v = p.views[static_cast<std::size_t>(i)];
        if (v.dest.contains(x, y)) {
            map(v.dest, v.source);
            return true;
        }
    }
    if (p.bottom.contains(x, y)) {
        map(p.bottom, ScreenRect{0, 0, 1, 1, true});
        return true;
    }
    return false;
}

} // namespace mhf::ctr
