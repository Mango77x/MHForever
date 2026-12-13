#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <tuple>
#include <vector>

namespace mhf::psp::shadow {

struct KeptRange { // one run of triangles of a map, with what it takes to draw it again
    std::uint32_t first{}, count{}, vertices{};
    std::uint32_t texture{};
    float xform[4]{1, 1, 0, 0};
    std::int32_t func{1}, ref{}, mask{255}, clamp_s{}, clamp_t{};
    bool scenery{}, player{};
    bool fixed{}; // part of the scenery: it can be kept from one picture to the next
};

// Whether both are drawn with the same state, whatever their vertices: next to each other, one call draws the two.
inline bool same_state(const KeptRange &a, const KeptRange &b) {
    if (a.scenery != b.scenery || a.player != b.player || a.fixed != b.fixed || a.texture != b.texture) return false;
    if (a.texture == 0) return true; // the rest is for the texture's holes
    return a.func == b.func && a.ref == b.ref && a.mask == b.mask && a.clamp_s == b.clamp_s && a.clamp_t == b.clamp_t &&
           std::equal(a.xform, a.xform + 4, b.xform);
}

// Copies what the ranges use of `captured` into `packed`, with the ranges of one state together, and makes each range index it.
// The ranges themselves keep their order.
inline void pack_vertices(std::span<const float> captured, std::span<KeptRange> ranges, std::vector<float> &packed) {
    constexpr std::size_t stride = 5; // eye x, y, z and texture u, v
    std::vector<std::uint32_t> order(ranges.size());
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](std::uint32_t i, std::uint32_t j) {
        const auto key = [](const KeptRange &r) {
            const bool holes = r.texture != 0;
            return std::tuple(r.player, r.fixed, r.texture, r.scenery, holes ? r.func : 0, holes ? r.ref : 0, holes ? r.mask : 0,
                              holes ? r.clamp_s : 0, holes ? r.clamp_t : 0);
        };
        const auto a = key(ranges[i]), b = key(ranges[j]);
        if (a != b) return a < b;
        if (ranges[i].texture == 0) return false;
        return std::lexicographical_compare(ranges[i].xform, ranges[i].xform + 4, ranges[j].xform, ranges[j].xform + 4);
    });
    std::size_t vertex_count = 0;
    for (const KeptRange &range : ranges) vertex_count += range.count;
    packed.clear();
    packed.reserve(vertex_count * stride);
    std::uint32_t next = 0;
    for (const std::uint32_t i : order) {
        KeptRange &range = ranges[i];
        const auto run = captured.subspan(static_cast<std::size_t>(range.first) * stride, static_cast<std::size_t>(range.count) * stride);
        packed.insert(packed.end(), run.begin(), run.end());
        range.first = next;
        next += range.count;
    }
}

// The draw calls of one pass over the ranges: the player's pieces or the rest, without the fixed ones when `moving_only`. Ranges
// next to each other in the buffer that share their state become one.
inline void draw_calls(std::span<const KeptRange> ranges, bool player, bool moving_only, std::vector<KeptRange> &calls) {
    calls.clear();
    for (const KeptRange &range : ranges) {
        if (range.count != 0 && range.player == player && (!moving_only || !range.fixed)) calls.push_back(range);
    }
    std::stable_sort(calls.begin(), calls.end(), [](const KeptRange &a, const KeptRange &b) { return a.first < b.first; });
    std::size_t kept = 0;
    for (std::size_t i = 0; i < calls.size(); ++i) {
        if (kept != 0 && calls[kept - 1].first + calls[kept - 1].count == calls[i].first && same_state(calls[kept - 1], calls[i])) {
            calls[kept - 1].count += calls[i].count;
        } else {
            calls[kept++] = calls[i];
        }
    }
    calls.resize(kept);
}

} // namespace mhf::psp::shadow
