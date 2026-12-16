// The GE works a draw's vertices out together (Ge::fast_vertices, Ge::place_vertices). They must be the ones the plain way
// gives, one vertex at a time: random draws in every vertex format go through both, and every triangle, rectangle and
// unclipped triangle the backend gets has to be the same.

#include "gpu/ge.hpp"

#include "check.hpp"

#include <bit>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace mhf::psp;

namespace {

struct Recorder final : gpu::Backend {
    std::vector<float> got;
    void add(const gpu::Vertex &v) {
        got.insert(got.end(), {v.x, v.y, v.z, v.w, v.u, v.v, v.r, v.g, v.b, v.a, v.sr, v.sg, v.sb, v.fog, v.world[0], v.world[1],
                               v.world[2], v.has_world ? 1.0f : 0.0f, static_cast<float>(v.source & 0xFFFFFu)});
    }
    void mark(float what) { got.push_back(what); }
    void triangle(const gpu::Ge &, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) override { mark(1); add(a); add(b); add(c); }
    void triangle_unclipped(const gpu::Ge &, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) override { mark(2); add(a); add(b); add(c); }
    void sprite(const gpu::Ge &, const gpu::Vertex &a, const gpu::Vertex &b) override { mark(3); add(a); add(b); }
    void block_transfer(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                        std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) override {}
    void flush() override {}
    void present(std::uint32_t, std::uint32_t, std::uint32_t) override {}
};

constexpr std::uint32_t kList = 0x08800000u, kVertices = 0x08900000u, kIndices = 0x08980000u;

bool same(const std::vector<float> &a, const std::vector<float> &b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!(a[i] == b[i] || (std::isnan(a[i]) && std::isnan(b[i])))) return false;
    }
    return true;
}

} // namespace

int main() {
    psprecomp::GuestMemory memory;
    std::mt19937 random(245);
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    const auto real = [&](float from, float to) { return std::uniform_real_distribution<float>(from, to)(random); };

    // The same two from the first round to the last: what one draw worked out has to be dropped when a command changes it.
    Recorder plain, fast;
    gpu::Ge plain_ge(memory), fast_ge(memory);
    plain_ge.set_backend(&plain);
    plain_ge.set_reference_vertices(true);
    fast_ge.set_backend(&fast);

    std::size_t compared = 0, clipped_draws = 0;
    for (int round = 0; round < 4000; ++round) {
        const bool through = below(5) == 0;
        const std::uint32_t tc = below(4), color = below(2) == 0 ? 0u : 4u + below(4), normal = below(4), position = 1u + below(3);
        const std::uint32_t weight = through ? 0u : below(4), weights = below(8), index = below(4), morph = below(8) == 0 ? 1u + below(3) : 0u;
        const std::uint32_t vt = tc | (color << 2u) | (normal << 5u) | (position << 7u) | (weight << 9u) | (index << 11u) |
                                 (weights << 14u) | (morph << 18u) | (through ? 1u << 23u : 0u);
        // Vertex bytes: small floats where floats are read, anything elsewhere.
        const bool floats = tc == 3 || normal == 3 || position == 3 || weight == 3;
        for (std::uint32_t a = 0; a < 0x8000u; a += 4u) {
            memory.store32(kVertices + a, floats ? std::bit_cast<std::uint32_t>(real(-3.0f, 3.0f)) : static_cast<std::uint32_t>(random()));
        }
        const std::uint32_t count = 1u + below(40);
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t at = below(30);
            if (index == 1) memory.store8(kIndices + i, static_cast<std::uint8_t>(at));
            else if (index == 2) memory.store16(kIndices + i * 2u, static_cast<std::uint16_t>(at));
            else memory.store32(kIndices + i * 4u, at);
        }

        std::uint32_t pc = kList;
        const auto put = [&](std::uint32_t command, std::uint32_t data) {
            memory.store32(pc, (command << 24u) | (data & 0xFFFFFFu));
            pc += 4u;
        };
        const auto put_float = [&](std::uint32_t command, float v) { put(command, std::bit_cast<std::uint32_t>(v) >> 8u); };
        // A round may leave any group of state as the one before it did.
        const auto again = [&] { return round == 0 || below(2) == 0; };
        const auto put_matrix = [&](std::uint32_t command, unsigned count_of, float spread) {
            if (!again()) return;
            put(command, 0);
            for (unsigned i = 0; i < count_of; ++i) put_float(command + 1u, real(-spread, spread));
        };
        put_matrix(0x3A, 12, 1.0f); // world
        put_matrix(0x3C, 12, 1.0f); // view
        put_matrix(0x3E, 16, 1.0f); // projection
        put_matrix(0x40, 12, 1.0f); // texture
        put_matrix(0x2A, 96, 1.0f); // bones
        if (below(4) == 0) { // and one bone alone
            put(0x2A, below(8) * 12u);
            for (unsigned i = 0; i < 12; ++i) put_float(0x2B, real(-1.0f, 1.0f));
        }
        for (std::uint32_t i = 0; i < 8; ++i) put_float(0x2C + i, real(0.0f, 1.0f));
        if (again()) put(0x17, below(2)); // lighting
        if (again()) for (std::uint32_t i = 0; i < 4; ++i) put(0x18 + i, below(2));
        put(0x1E, 1);
        if (again()) put(0x1F, below(2)); // fog
        if (again()) for (std::uint32_t i = 0; i < 2; ++i) put_float(0x42 + i, real(50.0f, 900.0f));
        put_float(0x44, -30000.0f);
        for (std::uint32_t i = 0; i < 2; ++i) put_float(0x45 + i, 2048.0f);
        put_float(0x47, 32000.0f);
        if (again()) for (std::uint32_t i = 0; i < 4; ++i) put_float(0x48 + i, real(-2.0f, 2.0f));
        put(0x4C, (2048u - 240u) << 4u);
        put(0x4D, (2048u - 136u) << 4u);
        if (again()) put(0x51, below(2));
        if (again()) put(0x53, below(8));
        if (again()) for (std::uint32_t c : {0x54u, 0x55u, 0x56u, 0x57u, 0x58u, 0x5Cu, 0x5Du}) put(c, static_cast<std::uint32_t>(random()));
        if (again()) put_float(0x5B, real(0.0f, 8.0f));
        if (again()) put(0x5E, below(2));
        if (again()) for (std::uint32_t i = 0; i < 4; ++i) put(0x5F + i, below(3) | (below(3) << 8u));
        if (again()) for (std::uint32_t c = 0x63; c < 0x8F; ++c) put_float(c, real(-1.0f, 1.0f));
        if (again()) for (std::uint32_t c = 0x8F; c < 0x9B; ++c) put(c, static_cast<std::uint32_t>(random()));
        if (again()) put(0xC0, below(2) | (below(4) << 8u));
        if (again()) put_float(0xCD, real(-1.0f, 1.0f));
        if (again()) put_float(0xCE, real(-1.0f, 1.0f));
        put(0x10, (kVertices >> 8u) & 0xFF0000u);
        put(0x12, vt);
        // Now and then past the end of memory, where what cannot be read is 0.
        const std::uint32_t vertices = below(40) == 0 ? 0x08000000u + memory.size() - 64u : kVertices;
        put(0x10, (vertices >> 8u) & 0xFF0000u);
        put(0x01, vertices & 0xFFFFFFu);
        put(0x10, (kIndices >> 8u) & 0xFF0000u);
        if (index != 0) put(0x02, kIndices & 0xFFFFFFu);
        put(0x04, (below(7) << 16u) | count);
        put(0x0F, 0);
        put(0x0C, 0);

        plain.got.clear();
        fast.got.clear();
        (void)plain_ge.run(kList, 0, [](bool, std::uint32_t) {});
        (void)fast_ge.run(kList, 0, [](bool, std::uint32_t) {});
        if (!same(plain.got, fast.got)) {
            std::fprintf(stderr, "round %d: vertex type %06X differs\n", round, vt);
            MHF_CHECK(false);
        }
        compared += plain.got.size();
        clipped_draws += !plain.got.empty() && plain.got.front() == 2.0f ? 1u : 0u;
    }
    std::printf("%zu values compared, %zu 3D draws\n", compared, clipped_draws);
    MHF_CHECK(compared > 1'000'000u && clipped_draws > 500u);
    return 0;
}
