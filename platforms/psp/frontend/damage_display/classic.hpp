// SPDX-License-Identifier: GPL-3.0-or-later
// Procedurally drawn numerals for the Classic style.
// Size progression adapted from Kurogami2134's mhp3rd_dmg_numbers,
// src/prints.asm. No game font, texture or executable data is used here.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <memory>
#include "overlay/painter.hpp"
#include "overlay/song_panel.hpp"
#include <vector>

namespace mhf::psp::damage_display::classic {
constexpr float cell = 18.f, advance = 9.f;
// The visible design has 36 cells per side. Repeat each cell before the
// host's box filter so fractional animation scales preserve the pixel edges.
constexpr int grid = 36, repeat = 8, side = grid * repeat;
constexpr std::uint32_t white = 0xffffffffu, yellow = 0xff08fbffu;
// Reuse Classic's digit palette directly. Critical sign chooses the line
// independently of whether the hit landed on a weak point.
constexpr std::uint32_t positive = yellow, negative = white;
constexpr std::uint32_t poison = 0xffff9bdfu; // ABGR, lavender
// Both the numerals and their critical marks use this grid.
constexpr float pixel_size = cell / grid;
constexpr int advance_pixels = static_cast<int>(advance / pixel_size);
static_assert(advance_pixels * pixel_size == advance && advance_pixels % 2 == 0);
constexpr float line_offset = (grid / 2 - 2) * pixel_size;

inline float size_factor(int loss) {
    // One extra unit every 32 HP, capped at 26 so extreme hits still fit.
    return (cell + static_cast<float>(std::clamp(loss / 32, 0, 8))) / cell;
}

using Pixels = std::vector<std::uint32_t>;
using Tile = std::shared_ptr<const Pixels>;

// A small stroke alphabet on a 5.4 x 12.4 grid. Write distances only in
// the neighbourhood of each segment. The pen is slightly taller than wide,
// keeping the stems delicate and the horizontal strokes readable at PSP scale.
class Pen {
    static constexpr int field_side = 192;
    std::vector<float> field_;
    float x_{}, y_{};
    static constexpr float density = field_side / cell;
    static constexpr float dx = .57f, dy = .76f;
    static constexpr float xpad = (cell - 5.4f) * .5f, ypad = (cell - 12.4f) * .5f;
    void move(float x, float y) { x_ = x; y_ = y; }
    void line(float x, float y) {
        const float u = (x - x_) / dx, v = (y - y_) / dy;
        const float length = std::max(1e-7f, u*u + v*v);
        const int l = static_cast<int>((std::min(x_,x) + xpad - 2.f) * density);
        const int r = static_cast<int>((std::max(x_,x) + xpad + 2.f) * density);
        const int t = static_cast<int>((std::min(y_,y) + ypad - 2.5f) * density);
        const int b = static_cast<int>((std::max(y_,y) + ypad + 2.5f) * density);
        for (int j = std::max(t, 0); j <= std::min(b, field_side-1); ++j) {
            for (int i = std::max(l, 0); i <= std::min(r, field_side-1); ++i) {
                const float a = ((static_cast<float>(i) + .5f) / density - xpad - x_) / dx;
                const float c = ((static_cast<float>(j) + .5f) / density - ypad - y_) / dy;
                const float k = std::clamp((a*u + c*v) / length, 0.f, 1.f);
                const float px = a - k*u, py = c - k*v;
                auto &f = field_[static_cast<std::size_t>(j*field_side + i)];
                f = std::min(f, px*px + py*py);
            }
        }
        move(x, y);
    }
    void curve(float ax, float ay, float x, float y) {
        const float ox = x_, oy = y_;
        for (int i = 1; i <= 8; ++i) {
            const float k = static_cast<float>(i) / 8.f, m = 1.f - k;
            line(ox*m*m + 2.f*ax*k*m + x*k*k, oy*m*m + 2.f*ay*k*m + y*k*k);
        }
    }
public:
    explicit Pen(int digit) : field_(field_side * field_side, 64.f) {
        switch (digit) {
        case 0:
            move(2.7f,.76f); curve(.56f,.76f,.56f,6.2f); curve(.56f,11.64f,2.7f,11.64f);
            curve(4.84f,11.64f,4.84f,6.2f); curve(4.84f,.76f,2.7f,.76f); break;
        case 1:
            move(1.05f,2.58f); curve(2.43f,2.44f,2.83f,.76f); line(2.83f,11.64f); break;
        case 2:
            move(.63f,3.03f); curve(.86f,.76f,2.76f,.76f); curve(4.8f,.76f,4.8f,3.49f);
            curve(4.8f,5.53f,2.72f,7.7f); curve(.63f,9.94f,.63f,11.64f); line(4.85f,11.64f); break;
        case 3:
            move(.76f,1.73f); curve(1.47f,.76f,2.67f,.76f); curve(4.6f,.76f,4.6f,3.3f);
            curve(4.6f,5.77f,2.37f,5.79f); curve(4.86f,5.8f,4.86f,8.75f);
            curve(4.86f,11.64f,2.63f,11.64f); curve(1.22f,11.64f,.61f,10.53f); break;
        case 4:
            move(3.8f,11.64f); line(3.8f,.76f); line(.34f,8.99f); line(5.02f,8.99f); break;
        case 5:
            move(4.69f,.8f); line(.95f,.8f); line(.79f,4.97f); curve(4.87f,3.57f,4.87f,8.f);
            curve(4.87f,11.64f,2.48f,11.64f); curve(1.31f,11.64f,.62f,11.12f); break;
        case 6:
            move(4.43f,.82f); curve(.6f,.12f,.6f,7.08f); curve(.6f,11.64f,2.78f,11.64f);
            curve(4.83f,11.64f,4.83f,8.47f); curve(4.83f,5.02f,2.72f,5.02f);
            curve(1.35f,5.02f,.64f,6.44f); break;
        case 7:
            move(.48f,.8f); line(4.97f,.8f); curve(2.13f,6.f,1.91f,11.64f); break;
        case 8:
            move(2.7f,5.99f); curve(.8f,5.16f,.8f,3.16f); curve(.8f,.76f,2.7f,.76f);
            curve(4.6f,.76f,4.6f,3.16f); curve(4.6f,5.16f,2.7f,5.99f);
            curve(.56f,6.86f,.56f,8.93f); curve(.56f,11.64f,2.7f,11.64f);
            curve(4.84f,11.64f,4.84f,8.93f); curve(4.84f,6.86f,2.7f,5.99f); break;
        case 9:
            move(.97f,11.58f); curve(4.8f,12.28f,4.8f,5.32f); curve(4.8f,.76f,2.62f,.76f);
            curve(.57f,.76f,.57f,3.93f); curve(.57f,7.38f,2.68f,7.38f);
            curve(4.05f,7.38f,4.76f,5.96f); break;
        }
    }
    // Match the approved outline-free preview. Sample the unscaled curves
    // once per digit, before coloring or animating anything.
    std::uint32_t coverage(int x, int y) const {
        constexpr int samples = 8;
        const auto point = [](int cell_index, int sample) {
            return ((cell_index * 2 * samples + 1 + sample * 2) * field_side) / (grid * 2 * samples);
        };
        float sum = 0.f;
        for (int j = 0; j < samples; ++j) {
            const int row = point(y, j) * field_side;
            for (int i = 0; i < samples; ++i) {
                const float d = std::sqrt(field_[static_cast<std::size_t>(row + point(x, i))]);
                sum += std::clamp((1.08f - d) / .16f, 0.f, 1.f);
            }
        }
        const float level = std::clamp((sum / (samples * samples) - .5f) / .54f + .5f, 0.f, 1.f);
        return static_cast<std::uint32_t>(std::lround(255.f * level));
    }
};

// Premultiplied RGBA. The face is the only source of opacity for a digit
// or critical line, including partially covered edges.
inline std::uint32_t ink(std::uint32_t rgb, std::uint32_t alpha) {
    std::uint32_t value = alpha << 24;
    for (int shift : {0, 8, 16})
        value |= ((((rgb >> shift) & 255u) * alpha + 127u) / 255u) << shift;
    return value;
}

struct Art {
    std::array<std::array<Tile, 10>, 3> digits{};
    // Project each digit's coverage onto the x axis once. The partial
    // columns at each end matter as much as the fully covered columns.
    struct Edge {
        int first = grid, last = -1;
    };
    std::array<Edge, 10> edges{};
    // Compact source masks. The final fit is done at the host's output
    // resolution, when the independently rounded digit positions are known.
    std::array<std::array<Tile,5>,2> lines{};
    static constexpr int rule_side(std::size_t count) {
        return static_cast<int>(count) * advance_pixels;
    }
    // Repeat each digit cell before the host's box filter.
    static void put_cell(Pixels &pixels, int width, int x, int y, std::uint32_t rgba) {
        for (int dy = 0; dy < repeat; ++dy) {
            const int first = (y * repeat + dy) * width + x * repeat;
            std::fill_n(pixels.begin() + first, repeat, rgba);
        }
    }
    Art() {
        for (int i = 0; i < 10; ++i) {
            const Pen pen(i);
            std::array<std::uint32_t, grid * grid> mask{};
            for (int y = 0; y < grid; ++y)
                for (int x = 0; x < grid; ++x)
                    mask[static_cast<std::size_t>(y * grid + x)] = pen.coverage(x, y);
            auto &edge = edges[static_cast<std::size_t>(i)];
            for (int x = 0; x < grid; ++x) {
                std::uint32_t peak = 0;
                for (int y = 0; y < grid; ++y)
                    peak = std::max(peak, mask[static_cast<std::size_t>(y * grid + x)]);
                if (!peak) continue;
                edge.first = std::min(edge.first,x);
                edge.last = x;
            }
            for (std::size_t bank = 0; bank < digits.size(); ++bank) {
                auto px = std::make_shared<Pixels>(side * side);
                for (int y = 0; y < grid; ++y) {
                    for (int x = 0; x < grid; ++x) {
                        const auto a = mask[static_cast<std::size_t>(y * grid + x)];
                        if (!a) continue;
                        put_cell(*px, side, x, y, ink(bank == 2 ? poison : bank == 1 ? yellow : white, a));
                    }
                }
                digits[bank][static_cast<std::size_t>(i)] = std::move(px);
            }
        }
        // Two core rows and one partially covered row on each side.
        // Match the softness of the glyphs' horizontal strokes. These
        // short steps stay fixed to the source grid through scale and fade.
        constexpr int phases[] = {0,0,0,-1,-1,0,0,0,2,2,1,0,-1,-1,-1,1,1,0,0,0,-2,-2,0,1,1,1,0,2,0,-1,-1};
        constexpr unsigned rim[] = {18, 30, 42, 54, 68};
        constexpr unsigned core[] = {239, 246, 255, 255, 255};
        for (std::size_t n = 0; n < lines[0].size(); ++n) {
            const int w = rule_side(n + 1);
            for (std::size_t bank = 0; bank < lines.size(); ++bank) {
                const auto rgb = bank ? negative : positive;
                auto px = std::make_shared<Pixels>(w * w);
                for (int x = 1; x < w - 1; ++x) {
                    const auto dab = [&](int row, unsigned opacity) {
                        (*px)[static_cast<std::size_t>((w/2 + row)*w + x)] = ink(rgb, opacity);
                    };
                    const int phase = phases[static_cast<std::size_t>(x) % std::size(phases)];
                    dab(-2, rim[2+phase]);
                    dab(-1, core[2+phase]);
                    dab( 0, core[2-phase]);
                    dab( 1, rim[2-phase]);
                }
                lines[bank][n] = std::move(px);
            }
        }
    }
};
inline const Art &art() {
    static const Art tiles;
    return tiles;
}

// Mirror Painter::image's integer source box at one output coordinate.
struct Box { int lo, hi; };
inline Box source_box(int at, int dim) {
    const float ratio = static_cast<float>(side) / static_cast<float>(dim);
    const int lo = static_cast<int>(static_cast<float>(at)*ratio);
    const int end = static_cast<int>(static_cast<float>(at+1)*ratio);
    return {lo, std::min(side, std::max(lo+1, end))};
}
// The cap is no brighter than the strongest part of the rendered digit
// in that column. Only the outermost few columns need to be sampled.
inline unsigned column_peak(const Pixels &glyph, int x, int dim) {
    const auto xb = source_box(x,dim);
    unsigned peak = 0;
    for (int y=0; y<dim && peak<255; ++y) {
        const auto yb = source_box(y,dim);
        unsigned sum = 0;
        for (int j=yb.lo; j<yb.hi; ++j)
            for (int i=xb.lo; i<xb.hi; ++i)
                sum += glyph[static_cast<std::size_t>(j*side+i)] >> 24;
        const int count = (xb.hi-xb.lo)*(yb.hi-yb.lo);
        if (count) peak = std::max(peak, sum/static_cast<unsigned>(count));
    }
    return peak;
}

inline bool paint_rule(overlay::Painter &painter, const std::vector<overlay::HintSprite> &sprites,
                       std::size_t index, float offset, float scale) {
    if (index >= sprites.size()) return false;
    const auto &mark = sprites[index];
    const int w = mark.source_size;
    if (w < advance_pixels || w > advance_pixels*5 || w%advance_pixels != 0) return false;
    const auto n = static_cast<std::size_t>(w/advance_pixels);
    if (index+n >= sprites.size() || sprites[index+1].source_size != side ||
        sprites[index+n].source_size != side) return false;
    // Identity check keeps gathering icons and Modern on the stock path.
    const Art &tiles = art();
    const bool above = mark.pixels == tiles.lines[0][n-1];
    if (!above && mark.pixels != tiles.lines[1][n-1]) return false;
    const auto &first = sprites[index+1], &last = sprites[index+n];
    const auto find_edge = [&](const Tile &glyph) -> const Art::Edge* {
        for (const auto &bank : tiles.digits)
            for (std::size_t i=0; i<bank.size(); ++i)
                if (glyph == bank[i]) return &tiles.edges[i];
        return nullptr;
    };
    const auto *a = find_edge(first.pixels), *b = find_edge(last.pixels);
    if (!a || !b || !(scale>0.f)) return true;
    const auto rounded = [scale](float v) { return static_cast<int>(std::lround(v*scale)); };
    const int dim = std::max(1,rounded(first.size));
    const int x0 = rounded(first.x+offset), xn = rounded(last.x+offset);
    const int y0 = rounded(first.y);
    // One guard column catches a fractional last sample when the host
    // truncates a floating-point box boundary just below an integer.
    const int start = x0 + std::max(0, a->first*dim/grid - 1);
    const int end = xn + std::min(dim, ((b->last+1)*dim + grid-1)/grid + 1);
    if (end <= start) return true;
    std::vector<unsigned> caps(static_cast<std::size_t>(end-start),255u);
    const auto trim = [&](const Pixels &glyph, int origin, int at, int step) {
        unsigned peak = 0;
        for (; at >= start && at < end && at >= origin && at < origin+dim; at+=step) {
            const auto c = column_peak(glyph,at-origin,dim);
            if (c < peak || c == 255u) break;
            peak = c;
            auto &value = caps[static_cast<std::size_t>(at-start)];
            value = std::min(value,peak);
        }
    };
    trim(*first.pixels,x0,start,1);
    trim(*last.pixels,xn,end-1,-1);

    // Anchor to the same rounded square as the digits. Downsample four
    // rows of coverage and clamp the ends before blending at display size.
    const auto face = above ? positive : negative;
    const auto channel = [face](int shift){ return static_cast<float>((face>>shift)&255u)/255.f; };
    const overlay::Color color{channel(0),channel(8),channel(16)};
    const unsigned fade = static_cast<unsigned>(std::clamp(mark.alpha*255.f+.5f,0.f,255.f));
    const float unit = 1.f/scale;
    const int base = above ? 0 : grid-4;
    for (int y=base*dim/grid; y<((base+4)*dim+grid-1)/grid; ++y) {
        const auto box = source_box(y,dim);
        const auto samples = static_cast<unsigned>(box.hi-box.lo);
        if (!samples) continue;
        for (int x=start; x<end; ++x) {
            const unsigned cap = caps[static_cast<std::size_t>(x-start)];
            if (!cap) continue;
            const int col = std::clamp(((x-x0)*2+1)*grid/(2*dim) - (grid-advance_pixels)/2, 1, w-2);
            unsigned sum = 0;
            for (int r=0; r<4; ++r) {
                const int row = (base+r)*repeat;
                const int span = std::min(box.hi,row+repeat)-std::max(box.lo,row);
                if (span <= 0) continue;
                const auto j = static_cast<std::size_t>((w/2-2+r)*w+col);
                sum += static_cast<unsigned>(span) * ((*mark.pixels)[j]>>24);
            }
            const unsigned level = sum/samples;
            // Taper the four corners. At subpixel scales the two rows can
            // merge, so keep their single coverage sample at the cap.
            const auto lit = dim < grid ? std::min(cap,level) : (cap*level+127u)/255u;
            const unsigned opacity = (lit*fade+127u)/255u;
            if (opacity) painter.rect(static_cast<float>(x)*unit, static_cast<float>(y0+y)*unit,
                                      unit,unit,color,static_cast<float>(opacity)/255.f);
        }
    }
    return true;
}
// Draw the rule at output resolution. The following digits use the normal sprite path.
inline int draw_rule(overlay::Painter &painter, const std::vector<overlay::HintSprite> &sprites,
                     std::size_t index, int, int height, float offset) {
    return paint_rule(painter, sprites, index, offset, static_cast<float>(height) / 272.f) ? 1 : 0;
}
} // namespace mhf::psp::damage_display::classic
