#include "shadow_geometry.hpp"

#include "check.hpp"

#include <numeric>
#include <vector>

int main() {
    using mhf::psp::shadow::KeptRange;
    using mhf::psp::shadow::draw_calls;
    using mhf::psp::shadow::pack_vertices;

    constexpr std::size_t stride = 5;
    std::vector<float> captured(24 * stride);
    std::iota(captured.begin(), captured.end(), 0.0f);
    std::vector<float> packed;

    const auto rows = [&](std::size_t first, std::size_t count) {
        return std::vector<float>(captured.begin() + static_cast<std::ptrdiff_t>(first * stride),
                                  captured.begin() + static_cast<std::ptrdiff_t>((first + count) * stride));
    };
    // The ranges keep their order and their contents; the buffer holds those of one state together: the plain ones, the one
    // with a texture, the player's.
    std::vector<KeptRange> ranges{{.first = 21, .count = 3, .vertices = 42, .player = true},
                                  {.first = 12, .count = 3},
                                  {.first = 6, .count = 3, .texture = 17},
                                  {.first = 0, .count = 6}};
    pack_vertices(captured, ranges, packed);
    std::vector<float> expected;
    for (const auto &part : {rows(12, 3), rows(0, 6), rows(6, 3), rows(21, 3)}) expected.insert(expected.end(), part.begin(), part.end());
    MHF_CHECK(packed == expected);
    MHF_CHECK(ranges[0].first == 12 && ranges[0].count == 3 && ranges[0].player && ranges[0].vertices == 42);
    MHF_CHECK(ranges[1].first == 0 && ranges[1].count == 3);
    MHF_CHECK(ranges[2].first == 9 && ranges[2].count == 3 && ranges[2].texture == 17);
    MHF_CHECK(ranges[3].first == 3 && ranges[3].count == 6);

    // Neighbours of one state are one call; another texture, or another kind of piece, starts a new one.
    std::vector<KeptRange> calls;
    draw_calls(ranges, false, false, calls);
    MHF_CHECK(calls.size() == 2);
    MHF_CHECK(calls[0].first == 0 && calls[0].count == 9 && calls[0].texture == 0);
    MHF_CHECK(calls[1].first == 9 && calls[1].count == 3 && calls[1].texture == 17);
    draw_calls(ranges, true, false, calls);
    MHF_CHECK(calls.size() == 1 && calls[0].first == 12 && calls[0].player);
    // What is fixed is left out when only what moves is drawn, and a gap splits the rest.
    ranges = {{.first = 0, .count = 3}, {.first = 3, .count = 3, .fixed = true}, {.first = 6, .count = 3}, {.first = 9, .count = 3}};
    draw_calls(ranges, false, true, calls);
    MHF_CHECK(calls.size() == 2 && calls[0].count == 3 && calls[1].first == 6 && calls[1].count == 6);
    draw_calls(ranges, false, false, calls);
    MHF_CHECK(calls.size() == 3);

    // A retained buffer is reused across frames, including frames without casters.
    pack_vertices(captured, {}, packed);
    MHF_CHECK(packed.empty());
    return mhf::test::finish("shadow_geometry");
}
