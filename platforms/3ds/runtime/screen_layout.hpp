#pragma once

// Where the 3DS's two screens go in the window (docs/15-mh4u-plan.md, M9): one over the other as on the console, side by
// side, or one screen filling the window with the other as a small picture in a corner, so that a game made for two
// screens can be played on one without losing the touch screen. Every layout keeps the screens' proportions.

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace mhf::ctr {

enum class ScreenLayout {
    Stacked,    // the top screen over the bottom one, as on the console
    TopCorner,  // the top screen fills the window, the touch screen in its bottom right corner
    TopOnly,    // only the top screen
    BottomMain, // the touch screen fills the window, the top screen in its top left corner
    SideBySide, // the top screen on the left, the touch screen on its right
    Hidden,     // only the top screen, always: no panels of a quest and no touch screen for its menus (for mods that need none)
};
inline constexpr int kScreenLayouts = 6;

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
    static const std::array<const char*, kScreenLayouts> names = {"stacked", "top-corner", "top", "bottom-corner", "side", "hidden"};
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
// small one takes. `whole` shows each screen at a whole multiple of the console's pixels, on whole pixels of the window,
// so that none is stretched by a fraction; the screens are then as large as such a multiple allows (a window smaller
// than the console's size shows them as before).
inline ScreenPlacement place_screens(ScreenLayout layout, int width, int height, ScreenCorner corner = ScreenCorner::BottomRight,
                                     float top_aspect = kTopAspect, float corner_share = kCornerShare, bool whole = false) {
    const float w = static_cast<float>(std::max(width, 1));
    const float h = static_cast<float>(std::max(height, 1));
    const auto rect = [&](float x, float y, float rw, float rh) { return ScreenRect{x / w, y / h, (x + rw) / w, (y + rh) / h, true}; };
    // The largest rectangle `bw` x `bh` console pixels in shape centred in the window, and how many window pixels
    // each console pixel takes (0 when that is not whole).
    float times = 0;
    const auto fit = [&](float bw, float bh) {
        const float k = std::floor(std::min(w / bw, h / bh));
        if (whole && k >= 1) {
            times = k;
            const float rw = std::round(bw * k);
            const float rh = std::round(bh * k);
            return rect(std::floor((w - rw) / 2), std::floor((h - rh) / 2), rw, rh);
        }
        times = 0;
        float rw = w;
        float rh = w * bh / bw;
        if (rh > h) {
            rh = h;
            rw = h * bw / bh;
        }
        return rect((w - rw) / 2, (h - rh) / 2, rw, rh);
    };
    // A screen `bw` x `bh` console pixels in shape in a corner of `main`, as wide as `corner_share` of it (whole: the
    // nearest whole multiple, unless that is none or wider than `main`; on whole pixels either way).
    const bool right = corner == ScreenCorner::TopRight || corner == ScreenCorner::BottomRight;
    const bool lower = corner == ScreenCorner::BottomRight || corner == ScreenCorner::BottomLeft;
    const auto in_corner = [&](const ScreenRect& main, float bw, float bh) {
        const float main_w = (main.x1 - main.x0) * w;
        float cw = main_w * corner_share;
        float ch = cw * bh / bw;
        if (const float k = std::round(cw / bw); whole && k >= 1 && bw * k <= main_w) {
            cw = std::round(bw * k);
            ch = std::round(bh * k);
        } else if (whole) {
            cw = std::round(cw);
            ch = std::round(cw * bh / bw);
        }
        const float x = right ? main.x1 * w - cw : main.x0 * w;
        const float y = lower ? main.y1 * h - ch : main.y0 * h;
        return rect(whole ? std::round(x) : x, whole ? std::round(y) : y, cw, ch);
    };
    const float top_w = 240.0f * top_aspect; // the top screen's width, in the bottom screen's pixels
    ScreenPlacement p;
    switch (layout) {
    case ScreenLayout::Stacked: {
        const ScreenRect all = fit(top_w, 480.0f);
        const float x0 = all.x0 * w, x1 = all.x1 * w, y0 = all.y0 * h, y1 = all.y1 * h;
        const float mid = times > 0 ? y0 + 240.0f * times : (y0 + y1) / 2;
        const float bottom_w = times > 0 ? 320.0f * times : (x1 - x0) * 320.0f / top_w;
        const float inset = times > 0 ? std::round((x1 - x0 - bottom_w) / 2) : (x1 - x0 - bottom_w) / 2;
        p.top = rect(x0, y0, x1 - x0, mid - y0);
        p.bottom = rect(x0 + inset, mid, bottom_w, y1 - mid);
        break;
    }
    case ScreenLayout::TopCorner:
        p.top = fit(top_w, 240.0f);
        p.bottom = in_corner(p.top, 320.0f, 240.0f);
        break;
    case ScreenLayout::TopOnly:
    case ScreenLayout::Hidden:
        p.top = fit(top_w, 240.0f);
        break;
    case ScreenLayout::BottomMain:
        p.bottom = fit(320.0f, 240.0f);
        p.top = in_corner(p.bottom, top_w, 240.0f);
        p.bottom_first = true;
        break;
    case ScreenLayout::SideBySide: {
        const ScreenRect all = fit(top_w + 320.0f, 240.0f);
        const float x0 = all.x0 * w, x1 = all.x1 * w;
        const float split = times > 0 ? x0 + std::round(top_w * times) : x0 + (x1 - x0) * top_w / (top_w + 320.0f);
        p.top = rect(x0, all.y0 * h, split - x0, (all.y1 - all.y0) * h);
        p.bottom = rect(split, all.y0 * h, x1 - split, (all.y1 - all.y0) * h);
        break;
    }
    }
    return p;
}

// How many times the console's size the larger screen of `p` is shown in a window of `width` x `height` pixels, to the
// nearest whole number, at least 1: with `whole` placement, the scale to draw at so that it is shown pixel for pixel.
inline int shown_scale(const ScreenPlacement& p, int height) {
    const float h = static_cast<float>(std::max(height, 1));
    const float top = p.top.shown ? (p.top.y1 - p.top.y0) * h / 240.0f : 0.0f;
    const float bottom = p.bottom.shown ? (p.bottom.y1 - p.bottom.y0) * h / 240.0f : 0.0f;
    return std::max(1, static_cast<int>(std::lround(std::max(top, bottom))));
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
