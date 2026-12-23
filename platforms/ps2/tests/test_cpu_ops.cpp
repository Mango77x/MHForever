// The console's processors on this one: every operation that a recompiled game uses, over many values, must give the same
// bits on every system. The expected sums are from a PC; on ARM (phones) the operations come from third_party/sse2neon.
#include "ps2_runtime_macros.h"

#include <cfenv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace {

constexpr int kRounds = 20000;
int failures = 0;

struct Random {
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    std::uint32_t next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<std::uint32_t>(state >> 32);
    }
    // Ordinary numbers most of the time, and now and then the ones that processors treat differently.
    float number() {
        static constexpr std::uint32_t special[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F7FFFFFu, 0xFF7FFFFFu,
                                                    0x00800000u, 0x80800000u, 0x4F000000u, 0xCF000000u, 0x4EFFFFFFu, 0x34000000u};
        const std::uint32_t r = next();
        std::uint32_t bits = r % 16 == 0 ? special[(r >> 8) % 12] : (next() & 0x807FFFFFu) | ((r % 3 == 0 ? 1u + (r >> 8) % 254u : 107u + (r >> 8) % 40u) << 23);
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }
    __m128 numbers() {
        const float x = number(), y = number(), z = number(), w = number();
        return _mm_setr_ps(x, y, z, w);
    }
    __m128i integers() {
        std::uint32_t v[4] = {next(), next(), next(), next()};
        if (v[0] % 5 == 0) v[1] = 0x7FFFFFFFu, v[2] = 0x80000000u;
        return _mm_loadu_si128(reinterpret_cast<const __m128i*>(v));
    }
};

struct Sum {
    std::uint64_t value = 0xCBF29CE484222325ull;
    void add(const void* data, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) value = (value ^ static_cast<const unsigned char*>(data)[i]) * 0x100000001B3ull;
    }
    void add(float f) { add(&f, sizeof f); }
    void add(std::int32_t i) { add(&i, sizeof i); }
    void add(__m128 v) {
        float f[4];
        _mm_storeu_ps(f, v);
        add(f, sizeof f);
    }
    void add(__m128i v) {
        unsigned char b[16];
        _mm_storeu_si128(reinterpret_cast<__m128i*>(b), v);
        add(b, sizeof b);
    }
};

template <typename F>
void check(std::string_view name, std::uint64_t expected, F&& operation) {
    Random random;
    Sum sum;
    for (int i = 0; i < kRounds; ++i) sum.add(operation(random));
    if (sum.value == expected) return;
    ++failures;
    std::printf("%.*s: 0x%016llXull, not 0x%016llXull\n", static_cast<int>(name.size()), name.data(), static_cast<unsigned long long>(sum.value),
                static_cast<unsigned long long>(expected));
}

#define FLOAT2(name, sum) check(#name, sum, [](Random& r) { const float a = r.number(), b = r.number(); return static_cast<float>(name(a, b)); })
#define COMPARE(name, sum) check(#name, sum, [](Random& r) { const float a = r.number(), b = r.next() % 4 == 0 ? a : r.number(); return static_cast<std::int32_t>(name(a, b)); })
#define VECTOR2(name, sum) check(#name, sum, [](Random& r) { const __m128 a = r.numbers(), b = r.numbers(); return name(a, b); })
#define INTEGER2(name, sum) check(#name, sum, [](Random& r) { const __m128i a = r.integers(), b = r.integers(); return name(a, b); })
#define INTEGER1(label, sum, expression) check(label, sum, [](Random& r) { const __m128i a = r.integers(); return expression; })

void main_processor() {
    std::fesetround(FE_TOWARDZERO); // as the thread that runs the game
    FLOAT2(FPU_ADD_S, 0x4DA63F4779C43068ull);
    FLOAT2(FPU_SUB_S, 0x25621DE819474E0Bull);
    FLOAT2(FPU_MUL_S, 0x576BD8994871D7D7ull);
    FLOAT2(FPU_DIV_S, 0xC75FF9E19CA1C417ull);
    check("FPU_SQRT_S", 0xE6A78A531E7BE8C6ull, [](Random& r) { return static_cast<float>(FPU_SQRT_S(r.number())); });
    check("FPU_CVT_W_S", 0x5D871C1DFA886FB1ull, [](Random& r) { return static_cast<std::int32_t>(FPU_CVT_W_S(r.number())); });
    check("FPU_CVT_S_W", 0x0296816E98DED790ull, [](Random& r) { return static_cast<float>(FPU_CVT_S_W(static_cast<std::int32_t>(r.next()))); });
    check("FPU_NEG_S", 0x878DD1FF97D21423ull, [](Random& r) { return static_cast<float>(FPU_NEG_S(r.number())); });
    COMPARE(FPU_C_EQ_S, 0xE20C7A144050A605ull);
    COMPARE(FPU_C_OLT_S, 0x8A41DF04F2E08DA5ull);
    COMPARE(FPU_C_OLE_S, 0x9D0ECBE7EEDB3545ull);
    VECTOR2(PS2_VADD, 0xF431A87905E7E5B3ull);
    VECTOR2(PS2_VSUB, 0xF3702273BFE33A2Dull);
    VECTOR2(PS2_VMUL, 0x288640872766D5B9ull);
    VECTOR2(_mm_min_ps, 0x14799D3A5C5657B0ull);
    VECTOR2(_mm_max_ps, 0xA0800FB24F92F89Aull);
    check("PS2_VBLEND", 0x418591E465220FDBull, [](Random& r) {
        const __m128 a = r.numbers(), b = r.numbers();
        return PS2_VBLEND(a, b, _mm_castsi128_ps(r.integers()));
    });
    check("_mm_cvttps_epi32", 0xB1962E53D0DBD2CDull, [](Random& r) { return _mm_cvttps_epi32(r.numbers()); });
    check("_mm_cvtepi32_ps", 0xA80B92308A0B163Eull, [](Random& r) { return _mm_cvtepi32_ps(r.integers()); });
    INTEGER2(PS2_PADDH, 0xA6E901EFA0648E33ull);
    INTEGER2(PS2_PMINH, 0xB7997EC650BA2834ull);
    INTEGER2(PS2_PMAXH, 0x70D99831F532F28Cull);
    INTEGER2(PS2_PCGTH, 0xCD73414AA49BD649ull);
    INTEGER2(PS2_PNOR, 0x14F0A04FE1EDCC9Full);
    INTEGER2(PS2_POR, 0xEEDE9276D8AD65E3ull);
    INTEGER2(PS2_PEXTLW, 0x4E4261223175E513ull);
    INTEGER2(PS2_PEXTLB, 0x6BDAF5BB678D0501ull);
    INTEGER2(PS2_PEXTUB, 0x17673CF4CEC6011Full);
    INTEGER2(PS2_PPACB, 0x3860E89FB4C241FBull);
    INTEGER2(PS2_PCPYLD, 0xAF7DA3CC31B8EE93ull);
    INTEGER2(PS2_PADDSW, 0xEDAD7087D8C64BB3ull);
    INTEGER2(ps2_paddu32, 0x4A0269D351381F8Cull);
    INTEGER2(_mm_adds_epu8, 0xF06B4CCF5A9AB5A4ull);
    INTEGER2(_mm_sub_epi16, 0xE6556EDC546C6162ull);
    INTEGER2(_mm_madd_epi16, 0x8DE2D2C941EFCF51ull);
    check("PS2_QFSRV", 0x414E30975B5CC0FBull, [](Random& r) {
        const __m128i a = r.integers(), b = r.integers();
        return PS2_QFSRV(a, b, r.next() % 16);
    });
    check("ps2_plzcw32", 0x13F5D2945EB95A06ull, [](Random& r) { return static_cast<std::int32_t>(ps2_plzcw32(r.next() >> (r.next() % 32))); });
    INTEGER1("shifts of 16 bits", 0x1B82FC69CFAA2FC3ull, _mm_xor_si128(_mm_slli_epi16(a, 5), _mm_xor_si128(_mm_srli_epi16(a, 3), _mm_srai_epi16(a, 7))));
    INTEGER1("shifts of 32 and 128 bits", 0x390727C364B3AA1Cull, _mm_xor_si128(_mm_srli_epi32(a, 9), _mm_srli_si128(a, 5)));
    INTEGER1("lanes", 0xA511A164B19BC945ull, _mm_set_epi32(PS2_EXTRACT_EPI32_0(a), PS2_EXTRACT_EPI32_3(a), static_cast<int>(PS2_EXTRACT_EPI64_1(a) >> 7), _mm_cvtsi128_si32(a)));
}

// The vector units: toward zero, with the numbers too small to be normal taken as zero.
void vector_units() {
    const unsigned saved = _mm_getcsr();
    _mm_setcsr(0xFFC0u);
    VECTOR2(_mm_add_ps, 0xF431A87905E7E5B3ull);
    VECTOR2(_mm_sub_ps, 0xF3702273BFE33A2Dull);
    VECTOR2(_mm_mul_ps, 0x288640872766D5B9ull);
    // The game's code looks for a zero before it divides: 0 / 0 is not a number on both, but of another sign on ARM.
    check("_mm_div_ps", 0x06F4102EF65FC17Eull, [](Random& r) {
        const __m128 a = r.numbers(), b = r.numbers();
        return _mm_div_ps(a, PS2_VBLEND(b, _mm_set1_ps(1.0f), _mm_cmpeq_ps(b, _mm_setzero_ps())));
    });
    check("_mm_sqrt_ss", 0x221CBA701AEC948Eull, [](Random& r) { return _mm_sqrt_ss(_mm_andnot_ps(_mm_set1_ps(-0.0f), r.numbers())); });
    check("_mm_blend_ps", 0xE7CD1959DF48452Eull, [](Random& r) {
        const __m128 a = r.numbers(), b = r.numbers();
        return _mm_blend_ps(_mm_blend_ps(a, b, 0x9), a, 0x4);
    });
    check("flags", 0x5ABEE2513F370315ull, [](Random& r) {
        const __m128 a = r.numbers(), b = r.numbers();
        return static_cast<std::int32_t>(_mm_movemask_ps(a) | _mm_movemask_ps(_mm_cmpeq_ps(a, _mm_setzero_ps())) << 4 | _mm_movemask_ps(_mm_cmpge_ps(a, b)) << 8 |
                                         _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(_mm_castps_si128(a), _mm_castps_si128(b)))) << 12);
    });
    check("largest numbers", 0x08064E1E14A23A32ull, [](Random& r) {
        const __m128i a = r.integers();
        return _mm_min_epu32(_mm_min_epi32(a, _mm_set1_epi32(0x7F7FFFFF)), _mm_max_epi32(a, _mm_set1_epi32(static_cast<int>(0xFF7FFFFFu))));
    });
    _mm_setcsr(saved);
}

} // namespace

int main() {
    main_processor();
    vector_units();
    if (failures != 0) std::printf("%d operations differ\n", failures);
    return failures == 0 ? 0 : 1;
}
