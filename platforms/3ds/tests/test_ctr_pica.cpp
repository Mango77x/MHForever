// The PICA200 in software (docs/15-mh4u-plan.md, M2): a command list with its own vertex shader draws a triangle.

#include "guest_memory.hpp"
#include "pica.hpp"

#include "check.hpp"

#include <array>
#include <memory>

#include <bit>
#include <cstdint>
#include <vector>

namespace {

using mhf::ctr::Pica;

constexpr std::uint32_t kBuffer = 0x20000000;
constexpr std::uint32_t kList = 0x20040000;
constexpr std::uint32_t kSize = 64;

std::uint32_t to_float24(float f) {
    if (f == 0) {
        return 0;
    }
    const auto bits = std::bit_cast<std::uint32_t>(f);
    return (bits >> 31) << 23 | (((bits >> 23) & 0xFF) - 64) << 16 | (bits >> 7 & 0xFFFF);
}

struct List {
    std::vector<std::uint32_t> words;
    void set(std::uint32_t reg, std::uint32_t value) {
        words.push_back(value);
        words.push_back(reg | 0xFu << 16);
    }
    // One attribute of an immediate-mode vertex: four 24-bit floats in three words, w first.
    void attribute(float x, float y, float z, float w) {
        const std::uint32_t fx = to_float24(x), fy = to_float24(y), fz = to_float24(z), fw = to_float24(w);
        set(0x233, fw << 8 | fz >> 16);
        set(0x234, fz << 16 | fy >> 8);
        set(0x235, fy << 24 | fx);
    }
};

// The pixel at (x, y), y going up, of the tiled RGBA8 buffer: red, green, blue.
std::uint32_t pixel(mhf::ctr::GuestMemory& memory, std::uint32_t x, std::uint32_t y) {
    static constexpr std::uint32_t xs[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
    static constexpr std::uint32_t ys[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
    const std::uint32_t row = kSize - 1 - y;
    const std::uint32_t at = ((row / 8) * (kSize / 8) + x / 8) * 64 + xs[x % 8] + ys[row % 8];
    return memory.read32(kBuffer + at * 4) >> 8;
}

} // namespace

int main() {
    MHF_CHECK(Pica::float24(63u << 16) == 1.0f);
    MHF_CHECK(Pica::float24(1u << 23 | 62u << 16) == -0.5f);
    MHF_CHECK(Pica::float24(to_float24(0.75f)) == 0.75f);

    mhf::ctr::GuestMemory memory;
    memory.map(kBuffer, 0x80000, true, "linear heap");
    Pica pica{memory, [](std::uint32_t physical) { return physical; }};

    List l;
    // The vertex shader: o0 = v0, o1 = v1, end. Descriptor 0 writes xyzw with the swizzle xyzw.
    l.set(0x2CB, 0);
    l.set(0x2CC, 0x13u << 26 | 0u << 21 | 0u << 12);
    l.set(0x2CC, 0x13u << 26 | 1u << 21 | 1u << 12);
    l.set(0x2CC, 0x22u << 26);
    l.set(0x2D5, 0);
    l.set(0x2D6, 0x1Bu << 5 | 0xF);
    l.set(0x2BA, 0);          // entry point
    l.set(0x2B9, 1);          // two input attributes
    l.set(0x2BB, 0x10);       // attribute 0 to v0, attribute 1 to v1
    l.set(0x2BD, 3);          // outputs o0 and o1
    l.set(0x04F, 2);          // two output attributes:
    l.set(0x050, 0x03020100); // position
    l.set(0x051, 0x0B0A0908); // color
    // A 64 x 64 RGBA8 buffer, the viewport over all of it, the primary color straight through the combiners.
    l.set(0x11D, kBuffer >> 3);
    l.set(0x117, 0);
    l.set(0x11E, kSize | (kSize - 1) << 12 | 1u << 24);
    l.set(0x113, 0xF);
    l.set(0x107, 0xF00);
    l.set(0x102, 3); // logic op: copy
    l.set(0x041, to_float24(32));
    l.set(0x043, to_float24(32));
    l.set(0x04D, to_float24(1));
    // A red triangle over the lower left half, sent in immediate mode.
    l.set(0x25E, 0);
    l.set(0x242, 1);
    l.set(0x232, 0xF);
    l.attribute(-1, -1, -0.5f, 1);
    l.attribute(1, 0, 0, 1);
    l.attribute(1, -1, -0.5f, 1);
    l.attribute(1, 0, 0, 1);
    l.attribute(-1, 1, -0.5f, 1);
    l.attribute(1, 0, 0, 1);
    l.set(0x0E0, 0); // anything else draws the vertices waiting

    memory.write(kList, l.words.data(), l.words.size() * 4);
    pica.run_list(kList, static_cast<std::uint32_t>(l.words.size() * 4));

    MHF_CHECK(pica.counters().lists == 1);
    MHF_CHECK(pica.counters().triangles == 1);
    MHF_CHECK(pica.counters().pixels > 1500 && pica.counters().pixels < 2500); // half of 64 x 64
    MHF_CHECK(pixel(memory, 8, 8) == 0xFF0000);
    MHF_CHECK(pixel(memory, 60, 60) == 0);

    // The lighting tables take a value and a signed step, and move on to the next entry.
    auto tables = std::make_unique<mhf::ctr::Pica::LightTables>();
    std::uint32_t light_index = 3 << 8;
    tables->write(light_index, 4095);
    tables->write(light_index, 0x800000 | 2047 << 12);
    MHF_CHECK(tables->entries[3][0][0] == 1.0f);
    MHF_CHECK(tables->entries[3][1][1] == -1.0f);
    MHF_CHECK(light_index == (3u << 8 | 2));

    // A light straight ahead of a surface facing the eye gives its diffuse color, and nothing behind it.
    std::array<std::uint32_t, 0x300> regs{};
    regs[0x08F] = 1;
    regs[0x1C4] = 0xFFFFFFFF;       // every table and shadow off
    regs[0x142] = 255u << 20;       // light 0: red diffuse
    regs[0x145] = 0x3C00;           // at z = 1
    regs[0x149] = 1;                // directional
    mhf::ctr::Pica::Lighting lighting{};
    MHF_CHECK(lighting.read(regs));
    mhf::ctr::Pica::Vec4 diffuse{};
    mhf::ctr::Pica::Vec4 specular{};
    lighting.shade(*tables, {0, 0, 0, 1}, {0, 0, -1}, {}, diffuse, specular);
    MHF_CHECK(diffuse[0] == 1.0f && diffuse[1] == 0.0f);
    lighting.shade(*tables, {0, 1, 0, 0}, {0, 0, -1}, {}, diffuse, specular); // turned half way round
    MHF_CHECK(diffuse[0] == 0.0f);
    regs[0x1C6] = 1;
    MHF_CHECK(!lighting.read(regs));

    // Fog's table takes a factor over a signed step.
    mhf::ctr::Pica::FogTable fog;
    std::uint32_t fog_index = 5;
    fog.write(fog_index, 1024u << 13 | (0x2000 - 512));
    MHF_CHECK(fog.entries[5][0] == 0.5f && fog.entries[5][1] == -0.25f);
    MHF_CHECK(fog_index == 6);
    return mhf::test::finish("ctr_pica");
}
