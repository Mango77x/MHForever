// The shader units' fast paths against the plain one: random programs over random registers have to come out the same, bit for
// bit. Built twice, for the processor's own instructions and for the compiler's vectors ARM runs on (vector4.hpp).

#include "pica.hpp"

#include "check.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <random>

namespace {

using mhf::ctr::Pica;
using Vec4 = Pica::Vec4;
using Registers = std::array<Vec4, 16>;

bool same(const Registers& a, const Registers& b) {
    for (std::size_t r = 0; r < 16; ++r) {
        for (std::size_t i = 0; i < 4; ++i) {
            if (std::isnan(a[r][i]) && std::isnan(b[r][i])) continue; // which one is the processor's own business
            if (std::bit_cast<std::uint32_t>(a[r][i]) != std::bit_cast<std::uint32_t>(b[r][i])) return false;
        }
    }
    return true;
}

} // namespace

int main() {
    std::mt19937 random{4};
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    const auto number = [&]() -> float {
        switch (below(24)) {
        case 0: return 0.0f;
        case 1: return -0.0f;
        case 2: return INFINITY;
        case 3: return -INFINITY;
        case 4: return NAN;
        case 5: return static_cast<float>(below(5)); // so that some are equal
        default: return (static_cast<float>(below(200001)) - 100000.0f) / 7919.0f;
        }
    };
    // add, dp3, dp4, dph, dst, ex2, lg2, litp, mul, sge, slt, flr, max, min, rcp, rsq, mova, mov, dphi, dsti, sgei, slti, cmp
    static constexpr std::uint32_t kOps[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
                                             0x0E, 0x0F, 0x12, 0x13, 0x18, 0x19, 0x1A, 0x1B, 0x2E, 0x2F};
    int four = 0;
    for (int round = 0; round < 4000; ++round) {
        Pica::ShaderUnit unit;
        for (auto& d : unit.descriptors) d = static_cast<std::uint32_t>(random());
        for (auto& f : unit.floats) f = {number(), number(), number(), number()};
        for (auto& i : unit.integers) i = {static_cast<std::uint8_t>(below(4)), static_cast<std::uint8_t>(below(8)), static_cast<std::uint8_t>(below(3)), 0};
        unit.bools = static_cast<std::uint16_t>(random());
        const auto plain = [&] {
            const std::uint32_t mad = below(4);
            return mad == 0 ? (0x30u + below(16)) << 26 | (static_cast<std::uint32_t>(random()) & 0x3FFFFFF)
                            : kOps[below(std::size(kOps))] << 26 | (static_cast<std::uint32_t>(random()) & 0x3FFFFFF);
        };
        std::uint32_t pc = 0;
        while (pc < 60) {
            if (below(8) == 0) { // an if on the conditions, which the vertices may disagree on
                const std::uint32_t first = 1 + below(4), second = below(4);
                unit.program[pc] = 0x28u << 26 | below(16) << 22 | (pc + 1 + first) << 10 | second;
                for (std::uint32_t i = 0; i < first + second; ++i) unit.program[pc + 1 + i] = plain();
                pc += 1 + first + second;
            } else {
                unit.program[pc++] = plain();
            }
        }
        unit.program[pc] = 0x22u << 26;
        unit.decode();

        Pica::ShaderUnit::Registers4 input, output{};
        std::array<Registers, 4> expected;
        for (std::size_t v = 0; v < 4; ++v) {
            for (auto& r : input[v]) r = {number(), number(), number(), number()};
            unit.run_scalar(input[v], expected[v], nullptr);
            Registers one;
            unit.run(input[v], one);
            MHF_CHECK(same(one, expected[v]));
        }
        if (unit.run4(input, output)) {
            ++four;
            for (std::size_t v = 0; v < 4; ++v) MHF_CHECK(same(output[v], expected[v]));
        }
    }
    std::printf("%d of 4000 programs ran four vertices at a time\n", four);
#if defined(MHF_VECTOR4_PORTABLE) || defined(__aarch64__) || defined(_M_X64) || defined(__x86_64__)
    MHF_CHECK(four > 2000);
#endif
    // The geometry unit keeps its registers: a run draws with what the one before it left, as the games' particles do
    // with the camera, which only the first run of a group brings.
    for (const bool plain : {false, true}) {
        Pica::ShaderUnit unit;
        unit.descriptors[0] = 0xF | 0x1B << 5; // the four components, as they are
        const auto mov = [](std::uint32_t to, std::uint32_t from) { return 0x13u << 26 | to << 21 | from << 12; };
        const auto setemit = [](std::uint32_t slot, bool ends) { return 0x2Bu << 26 | slot << 24 | (ends ? 1u << 23 : 0u); };
        const std::uint32_t emit = 0x2Au << 26;
        const std::uint32_t code[] = {mov(0, 0x10), mov(0x10, 0), setemit(0, false), emit, setemit(1, false), emit, setemit(2, true), emit, 0x22u << 26};
        std::copy(std::begin(code), std::end(code), unit.program.begin());
        unit.decode();
        Pica::Emitter emitter;
        Registers input{}, output{};
        const auto run = [&](const Vec4& value) {
            input[0] = value;
            emitter.triangles.clear();
            plain ? unit.run_scalar(input, output, &emitter) : unit.run(input, output, &emitter);
        };
        run({1, 2, 3, 4});
        run({5, 6, 7, 8});
        MHF_CHECK(emitter.triangles.size() == 1 && emitter.triangles[0][0][0] == (Vec4{1, 2, 3, 4}) && emitter.triangles[0][2][0] == (Vec4{1, 2, 3, 4}));
        run({9, 9, 9, 9});
        MHF_CHECK(emitter.triangles.size() == 1 && emitter.triangles[0][0][0] == (Vec4{5, 6, 7, 8}));
    }
    return mhf::test::finish("ctr_shader");
}
