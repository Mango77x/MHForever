// widen_culling (games/shared/widescreen.hpp): who the games draw follows the picture's shape and field of view.
#include "check.hpp"
#include "widescreen.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <map>

namespace {

constexpr float kPsp = 480.0f / 272.0f;
constexpr std::uint32_t kCamera = 0x08900000u, kPlanes = 0xBB0u;

struct Memory {
    std::map<std::uint32_t, std::uint32_t> words;
    static bool contains(std::uint32_t at, std::uint32_t = 1) { return at >= kCamera && at < kCamera + 0x1000u; }
    std::uint32_t load32(std::uint32_t at) { return words[at]; }
    void store32(std::uint32_t at, std::uint32_t v) { words[at] = v; }
    void put(std::uint32_t at, float v) { store32(kCamera + at, std::bit_cast<std::uint32_t>(v)); }
    float get(std::uint32_t at) { return std::bit_cast<float>(load32(kCamera + at)); }
};

// The planes as the games make them in a village: the sides from the field of view, the rest from the sides and the shape.
Memory camera(float aspect, float fov) {
    Memory m;
    const float side = 1.0f / std::tan(fov / 2) / 2.75f, up = side / aspect;
    const float a = std::sqrt(1 + side * side), b = std::sqrt(1 + up * up);
    m.put(8, aspect);
    m.put(12, fov);
    const std::array<std::array<float, 3>, 4> n{{{-1 / a, 0, side / a}, {1 / a, 0, side / a}, {0, 1 / b, up / b}, {0, -1 / b, up / b}}};
    for (std::uint32_t p = 0; p < 4; ++p) {
        for (std::uint32_t c = 0; c < 3; ++c) m.put(kPlanes + 16 * p + 4 * c, n[p][c]);
    }
    return m;
}

// The game's test: whether it draws a sphere (view space).
bool drawn(Memory &m, float x, float y, float z, float radius) {
    for (std::uint32_t p = 0; p < 4; ++p) {
        const std::uint32_t at = kPlanes + 16 * p;
        if (m.get(at) * x + m.get(at + 4) * y + m.get(at + 8) * z > radius) return false;
    }
    return true;
}

} // namespace

int main() {
    using mhf::shared::widen_culling;
    { // the PSP's picture with the field of view of its usual camera: as the game made them
        Memory m = camera(kPsp, 0.854f);
        const auto before = m.words;
        widen_culling(m, kCamera, kPlanes);
        for (std::uint32_t at = 0; at < 64; at += 4) {
            const float was = std::bit_cast<float>(before.at(kCamera + kPlanes + (at % 16 == 12 ? at - 4 : at)));
            if (at % 16 != 12) MHF_CHECK(std::fabs(m.get(kPlanes + at) - was) < 0.005f);
        }
    }
    { // 21:9: someone far away near the top of the picture, whom the game leaves out
        const float fov = 0.854f, aspect = 2.371f, z = -2000.0f, top = 0.43f * 2000.0f;
        Memory m = camera(aspect, fov);
        MHF_CHECK(!drawn(m, 0, top, z, 105));
        widen_culling(m, kCamera, kPlanes);
        MHF_CHECK(drawn(m, 0, top, z, 105));
        MHF_CHECK(drawn(m, 0, -top, z, 105));
        MHF_CHECK(!drawn(m, 0, 1300, z, 105)); // well above the picture: still left out
    }
    // Nothing inside the picture is ever left out, whatever its shape and field of view.
    for (const float aspect : {4.0f / 3.0f, 1.6f, kPsp, 16.0f / 9.0f, 2.371f, 32.0f / 9.0f}) {
        for (const float fov : {0.7f, 0.854f, 0.96f, 1.3f, 1.8f}) {
            Memory m = camera(aspect, fov);
            widen_culling(m, kCamera, kPlanes);
            const float up = std::tan(fov / 2) * 0.999f * 1000, side = up * aspect;
            for (const float x : {-side, 0.0f, side}) {
                for (const float y : {-up, 0.0f, up}) MHF_CHECK(drawn(m, x, y, -1000.0f, 1.0f));
            }
        }
    }
    { // no camera there: nothing is touched
        Memory m;
        widen_culling(m, kCamera, kPlanes);
        widen_culling(m, 0x100u, kPlanes);
        widen_culling(m, kCamera, 0u);
        for (const auto &[at, v] : m.words) MHF_CHECK(v == 0);
    }
    return mhf::test::finish("test_widen_culling");
}
