// SPDX-License-Identifier: GPL-3.0-or-later
// Modern only. Align the outlines after the host has chosen the pixel height.
#pragma once

#include "overlay/painter.hpp"
#include "overlay/song_panel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::psp::damage_display::modern_spacing {
using Sprite = overlay::HintSprite;
using Pixels = std::vector<std::uint32_t>;
using Tile = std::shared_ptr<const Pixels>;
constexpr int source = 256;
constexpr int longest = 5; // HP loss fits in a signed 16-bit positive integer.

// Pairs with a tighter optical gap at the 1080p reference size.
// Keep membership fixed while a number moves. Each gap is independent,
// including a trailing 05 inside 105. Pair order matters.
inline constexpr std::array<std::string_view,21> close_pairs{
    "05", "20", "33", "35", "36", "38", "50",
    "53", "55", "58", "60", "63", "68", "83",
    "85", "86", "88", "89", "93", "95", "98"
};
inline unsigned pair_mask(std::string_view digits) {
    unsigned mask = 0;
    for (std::size_t i=1; i<digits.size() && i<longest; ++i) {
        const auto pair=digits.substr(i-1,2);
        if (std::find(close_pairs.begin(),close_pairs.end(),pair)!=close_pairs.end())
            mask |= 1u << (i-1);
    }
    return mask;
}

struct Row {
    int left = 0, end = 0;
    int fringe_left = 0, fringe_end = 0;
};
struct Profile {
    std::vector<Row> rows;
    int first, end;
};

// Reproduce the box filter in Painter::image at the destination size.
// Measure at half coverage, before fade, so spacing cannot drift as
// opacity falls. The nonzero fringe is also kept inside the viewport.
inline Profile measure(const Pixels &rgba, int dim) {
    Profile p{std::vector<Row>(static_cast<std::size_t>(dim)), dim, 0};
    const float ratio = static_cast<float>(source) / static_cast<float>(dim);
    const auto box = [ratio](int i) {
        const int lo = static_cast<int>(static_cast<float>(i)*ratio);
        const int hi = static_cast<int>(static_cast<float>(i+1)*ratio);
        return std::pair{lo, std::min(source, std::max(lo+1,hi))};
    };
    for (int y=0; y<dim; ++y) {
        auto &row = p.rows[static_cast<std::size_t>(y)];
        const auto [top,bottom] = box(y);
        row.left = row.fringe_left = dim;
        for (int x=0; x<dim; ++x) {
            const auto [l,r] = box(x);
            unsigned sum = 0;
            for (int j=top; j<bottom; ++j)
                for (int i=l; i<r; ++i)
                    sum += rgba[static_cast<std::size_t>(j*source+i)] >> 24;
            const auto samples = static_cast<unsigned>((bottom-top)*(r-l));
            if (!samples || sum < samples) continue;
            row.fringe_left = std::min(row.fringe_left,x);
            row.fringe_end = x+1;
            p.first = std::min(p.first,x);
            p.end = std::max(p.end,x+1);
            if (sum < 128u*samples) continue;
            row.left = std::min(row.left,x);
            row.end = x+1;
        }
    }
    return p;
}

inline int pitch(const Profile &a, const Profile &b, int gap) {
    int required = gap;
    for (std::size_t y=0; y<a.rows.size(); ++y) {
        const auto &l = a.rows[y], &r = b.rows[y];
        if (l.end && r.end) required = std::max(required,l.end-r.left+gap);
        // At large sizes the antialiased fringe can be wider than the
        // desired gap. Only then allow extra space to prevent overdraw.
        if (l.fringe_end && r.fringe_end)
            required = std::max(required,l.fringe_end-r.fringe_left);
    }
    return required;
}

struct Layout {
    std::array<int,longest> x{};
    int count = 0;
};

inline Layout fit(const std::vector<Sprite> &sprites, std::size_t index,
                  int width, int height, float offset) {
    if (index >= sprites.size() || height <= 0 || width <= 0) return {};
    const auto &tag = sprites[index].group;
    const int n = tag.count;
    if (n<2 || n>longest || index+static_cast<std::size_t>(n)>sprites.size()) return {};
    const float scale = static_cast<float>(height)/272.f;
    const float size = sprites[index].size;
    const int dim = static_cast<int>(std::lround(size*scale));
    if (dim<4 || dim>1024) return {};
    // At 1080p the two targets are 2 and 3 px. At lower resolutions
    // keep the two-pixel spacing if the normal gap still permits it.
    const int normal = std::max(1, static_cast<int>(std::lround(static_cast<float>(height)/360.f)));
    const int tight = std::min(normal, std::max(2, static_cast<int>(std::lround(static_cast<float>(height)/540.f))));
    const unsigned mask = tag.flags;
    // Only the overlay thread uses this bounded cache. Sprite pixels stay
    // immutable. Each distinct size is measured once per glyph while hot.
    using Key = std::pair<Tile,int>;
    static thread_local std::map<Key,Profile> cache;
    if (cache.size()>1536) cache.clear();
    Layout layout;
    int first = dim, end = 0, advance = 0;
    const Profile *previous = nullptr;
    for (int i=0; i<n; ++i) {
        const auto &digit = sprites[index+static_cast<std::size_t>(i)];
        if (digit.source_size!=source || !digit.pixels || digit.pixels->size()!=source*source ||
            digit.size!=size || digit.y!=sprites[index].y) return {};
        const Key key{digit.pixels,dim};
        auto it = cache.find(key);
        if (it==cache.end()) it = cache.emplace(key,measure(*digit.pixels,dim)).first;
        const auto &current = it->second;
        if (previous) {
            const bool close = (mask & (1u << (i-1))) != 0;
            advance += pitch(*previous,current,close ? tight : normal);
        }
        layout.x[static_cast<std::size_t>(i)] = advance;
        first = std::min(first,advance+current.first);
        end = std::max(end,advance+current.end);
        previous = &current;
    }
    if (end-first>width) return {};
    // Round the entire number once. All subsequent offsets are integers.
    const float center = (tag.anchor_x+offset)*scale;
    const int origin = std::clamp(static_cast<int>(std::lround(center-.5f*static_cast<float>(dim+advance))),
                                  -first,width-end);
    for (auto &x : layout.x) x += origin;
    layout.count = n;
    return layout;
}

inline int paint(overlay::Painter &painter, const std::vector<Sprite> &sprites, std::size_t index,
                 int width, int height, float offset) {
    const auto layout = fit(sprites,index,width,height,offset);
    if (layout.count==0) return 0;
    const float scale = static_cast<float>(height)/272.f;
    for (int i=0; i<layout.count; ++i) {
        const auto k = static_cast<std::size_t>(i);
        const auto &s = sprites[index+k];
        painter.image(static_cast<float>(layout.x[k])/scale, s.y, s.size,
                      s.pixels->data(), s.source_size, s.alpha);
    }
    return layout.count;
}
} // namespace mhf::psp::damage_display::modern_spacing
