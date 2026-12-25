// The sharpness gauge on the game's blade (frontend/sharpness_blade.hpp): finding the blade's sprite, its columns in a
// texture, and cutting the sprite to the worn part.

#include "sharpness_blade.hpp"

#include "check.hpp"

#include <array>
#include <vector>

using namespace mhf::psp;

namespace {

struct Box {
    float x1, y1, x2, y2;
};
struct Vertex {
    float x, y, u, v;
};

// A sprite as the GE's two triangles, x from x1 to x2 with u from u1 to u2.
std::array<Vertex, 6> sprite(float x1, float x2, float u1, float u2) {
    const Vertex tl{x1, 32, u1, 0}, tr{x2, 32, u2, 0}, bl{x1, 40, u1, 1}, br{x2, 40, u2, 1};
    return {tl, tr, br, tl, br, bl};
}

bool near(float a, float b) { return a > b - 1e-4f && a < b + 1e-4f; }

} // namespace

int main() {
    // The blade's sprite, and nothing else in its corner (its outline is taller, the clock elsewhere).
    MHF_CHECK(is_sharpness_blade(Box{60, 32, 104, 40}));
    MHF_CHECK(is_sharpness_blade(Box{60.5f, 31.5f, 104, 40}));
    MHF_CHECK(!is_sharpness_blade(Box{60, 29, 104, 41}));
    MHF_CHECK(!is_sharpness_blade(Box{8, 8, 60, 56}));
    // Portable 3rd's, and not its outline or its clock.
    MHF_CHECK(is_third_sharpness_blade(Box{66, 22, 117, 32}));
    MHF_CHECK(!is_third_sharpness_blade(Box{73, 19, 120, 35}));
    MHF_CHECK(!is_third_sharpness_blade(Box{2, 4, 69, 50}));
    MHF_CHECK(!is_third_sharpness_blade(Box{60, 32, 104, 40}));

    // Its columns: the first and past-the-last column with a texel more than a quarter opaque.
    {
        const int w = 10, h = 2;
        std::vector<std::uint8_t> rgba(w * h * 4, 0);
        rgba[(0 * w + 3) * 4 + 3] = 255;  // row 0, column 3
        rgba[(1 * w + 7) * 4 + 3] = 128;  // row 1, column 7
        rgba[(1 * w + 9) * 4 + 3] = 40;   // too faint
        const auto columns = blade_columns(rgba, w, h);
        MHF_CHECK(columns && near((*columns)[0], 0.3f) && near((*columns)[1], 0.8f));
        MHF_CHECK(!blade_columns(std::vector<std::uint8_t>(w * h * 4, 0), w, h));
        MHF_CHECK(!blade_columns(rgba, w, h + 1)); // fewer texels than it says
    }

    // Cut to columns: x follows u, also when u runs against x.
    {
        auto s = sprite(60, 104, 0.0f, 1.0f);
        MHF_CHECK(cut_sprite_to_columns(std::span<Vertex>(s), 0.5f, 0.75f));
        for (const Vertex &v : s) MHF_CHECK((near(v.u, 0.5f) && near(v.x, 82)) || (near(v.u, 0.75f) && near(v.x, 93)));
        auto flipped = sprite(60, 104, 1.0f, 0.0f);
        MHF_CHECK(cut_sprite_to_columns(std::span<Vertex>(flipped), 0.75f, 0.5f));
        for (const Vertex &v : flipped) MHF_CHECK((near(v.u, 0.5f) && near(v.x, 82)) || (near(v.u, 0.75f) && near(v.x, 71)));
        auto outside = sprite(60, 104, 0.2f, 0.4f);
        MHF_CHECK(!cut_sprite_to_columns(std::span<Vertex>(outside), 0.5f, 0.75f)); // misses it: left alone
        MHF_CHECK(near(outside[0].x, 60) && near(outside[0].u, 0.2f));
        auto slanted = sprite(60, 104, 0.0f, 1.0f);
        slanted[1].x = 100; // not a rectangle
        MHF_CHECK(!cut_sprite_to_columns(std::span<Vertex>(slanted), 0.5f, 0.75f));
    }

    // What the handle covers is no part of the blade, whichever way u runs; a blade that starts past it keeps its start.
    {
        const auto covered = blade_past_handle({0.1f, 0.6f}, 0.1f, 0.6f, 0.2f);
        MHF_CHECK(near(covered[0], 0.2f) && near(covered[1], 0.6f));
        const auto reversed = blade_past_handle({0.6f, 0.1f}, 0.6f, 0.1f, 0.2f);
        MHF_CHECK(near(reversed[0], 0.5f) && near(reversed[1], 0.1f));
        const auto smaller = blade_past_handle({0.3f, 0.6f}, 0.1f, 0.6f, 0.2f);
        MHF_CHECK(near(smaller[0], 0.3f) && near(smaller[1], 0.6f));
    }

    // The parts: worn from where what is left ends to the tip, the edge across that point.
    {
        const BladeParts quarter = blade_parts({0.2f, 0.6f}, 0.25f, 0.02f); // hilt at 0.2, tip at 0.6
        MHF_CHECK(quarter.worn && near((*quarter.worn)[0], 0.3f) && near((*quarter.worn)[1], 0.6f));
        MHF_CHECK(quarter.edge && near((*quarter.edge)[0], 0.29f) && near((*quarter.edge)[1], 0.31f));
        const BladeParts reversed = blade_parts({0.6f, 0.2f}, 0.25f, 0.02f); // u runs from the tip to the hilt
        MHF_CHECK(reversed.worn && near((*reversed.worn)[0], 0.5f) && near((*reversed.worn)[1], 0.2f));
        const BladeParts whole = blade_parts({0.2f, 0.6f}, 1.0f, 0.02f);
        MHF_CHECK(!whole.worn && !whole.edge);
        const BladeParts gone = blade_parts({0.2f, 0.6f}, 0.0f, 0.02f);
        MHF_CHECK(gone.worn && near((*gone.worn)[0], 0.2f) && !gone.edge);
    }
    return 0;
}
