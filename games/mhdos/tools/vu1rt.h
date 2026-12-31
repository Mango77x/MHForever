// Helpers for the C++ that vu1_programs.py writes. The rounding mode is set for the whole program: toward zero, denormals
// read and written as zero, which also makes an overflow stop at the largest float like the VU does.
#pragma once
#include "runtime/ps2_vu1_compiled.h"
#include <cmath>
#include <cstring>
#if defined(USE_SSE2NEON) // ARM
#include "sse2neon.h"
#else
#include <immintrin.h>
#endif

namespace vu1rt
{
using V = __m128;
struct RoundingScope
{
    unsigned saved = _mm_getcsr();
    RoundingScope() { _mm_setcsr(0xFFC0u); }
    ~RoundingScope() { _mm_setcsr(saved); }
};
// Exponent 255 (infinity, NaN) is the largest float on the VU.
static inline V N(V v)
{
    __m128i i = _mm_castps_si128(v);
    i = _mm_min_epi32(i, _mm_set1_epi32(0x7F7FFFFF));
    i = _mm_min_epu32(i, _mm_set1_epi32(static_cast<int>(0xFF7FFFFFu)));
    return _mm_castsi128_ps(i);
}
static inline float F(uint32_t bits)
{
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
static inline float normal(float f) { return _mm_cvtss_f32(N(_mm_set_ss(f))); }
#define LANE(v, c) _mm_cvtss_f32(_mm_shuffle_ps(v, v, _MM_SHUFFLE(c, c, c, c)))
#define BC(v, c) _mm_shuffle_ps(v, v, _MM_SHUFFLE(c, c, c, c))
#define YZX(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1))
#define ZXY(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 1, 0, 2))
#define MR32(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 3, 2, 1))
#define INT16(v, c) static_cast<int16_t>(_mm_extract_epi16(_mm_castps_si128(v), (c) * 2))
static inline V LD(const uint8_t *m, int32_t a) { return _mm_loadu_ps(reinterpret_cast<const float *>(m + (static_cast<uint32_t>(a) & 0x3FFu) * 16u)); }
static inline void ST(uint8_t *m, int32_t a, V v) { _mm_storeu_ps(reinterpret_cast<float *>(m + (static_cast<uint32_t>(a) & 0x3FFu) * 16u), v); }
static inline int32_t LW(const uint8_t *m, int32_t a, int c)
{
    int16_t v;
    std::memcpy(&v, m + (static_cast<uint32_t>(a) & 0x3FFu) * 16u + c * 4, 2);
    return v;
}
static inline void SW(uint8_t *m, int32_t a, int c, int32_t value)
{
    const uint32_t v = static_cast<uint16_t>(value);
    std::memcpy(m + (static_cast<uint32_t>(a) & 0x3FFu) * 16u + c * 4, &v, 4);
}
static inline V itof(V v, float scale) { return _mm_mul_ps(_mm_cvtepi32_ps(_mm_castps_si128(v)), _mm_set1_ps(scale)); }
static inline V ftoi(V v, float scale)
{
    const V scaled = _mm_mul_ps(v, _mm_set1_ps(scale));
    const __m128i high = _mm_castps_si128(_mm_cmpge_ps(scaled, _mm_set1_ps(2147483648.0f)));
    return _mm_castsi128_ps(_mm_xor_si128(_mm_cvttps_epi32(scaled), high)); // 0x80000000 becomes 0x7FFFFFFF
}
static inline V fabs4(V v) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), v); }
// The MAC register's sign (bits 4-7) and zero (bits 0-3) flags, w in the low bit of each. The game only ever masks a
// sign out of it, so underflow and overflow are left out.
static inline uint32_t macFlags(V v, uint32_t dest)
{
    static constexpr uint8_t reversed[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
    const uint32_t sign = static_cast<uint32_t>(_mm_movemask_ps(v)) & dest;
    const uint32_t zero = static_cast<uint32_t>(_mm_movemask_ps(_mm_cmpeq_ps(v, _mm_setzero_ps()))) & dest;
    return static_cast<uint32_t>(reversed[sign]) << 4 | reversed[zero];
}
static inline uint32_t clipFlags(V value, V planes)
{
    const __m128i w = _mm_shuffle_epi32(_mm_castps_si128(planes), 0xFF);
    const __m128i magnitude = _mm_and_si128(w, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i limit = _mm_max_epi32(magnitude, _mm_set1_epi32(0x007FFFFF));
    const __m128i v = _mm_castps_si128(value);
    const int above = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(v, limit)));
    const int below = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(_mm_xor_si128(v, _mm_set1_epi32(static_cast<int>(0x80000000u))), limit)));
    static constexpr uint8_t spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return spread[above & 7] | (static_cast<uint32_t>(spread[below & 7]) << 1);
}
constexpr uint32_t kMaxBits = 0x7F7FFFFFu;
static inline float ssqrt(float v) { return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v))); }
static inline float sdiv(float a, float b) { return _mm_cvtss_f32(_mm_div_ss(_mm_set_ss(a), _mm_set_ss(b))); }
static inline float smul(float a, float b) { return _mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(a), _mm_set_ss(b))); }
static inline float sadd(float a, float b) { return _mm_cvtss_f32(_mm_add_ss(_mm_set_ss(a), _mm_set_ss(b))); }
static inline bool negative(float v) { return (_mm_movemask_ps(_mm_set_ss(v)) & 1) != 0; }
static inline float vuDiv(float a, float b)
{
    if (b == 0.0f)
        return F(kMaxBits | (negative(a) != negative(b) ? 0x80000000u : 0u));
    return sdiv(a, b);
}
static inline float vuSqrt(float v) { return ssqrt(std::fabs(v)); }
static inline float vuRsqrt(float a, float b)
{
    const float root = ssqrt(std::fabs(b));
    if (root == 0.0f)
        return F(kMaxBits | (negative(a) ? 0x80000000u : 0u));
    return sdiv(a, root);
}
static inline float squares(V v)
{
    return sadd(sadd(smul(LANE(v, 0), LANE(v, 0)), smul(LANE(v, 1), LANE(v, 1))), smul(LANE(v, 2), LANE(v, 2)));
}
static inline float esadd(V v) { return squares(v); }
static inline float ersadd(V v) { const float s = squares(v); return s != 0.0f ? normal(sdiv(1.0f, s)) : s; }
static inline float eleng(V v) { return ssqrt(squares(v)); }
static inline float erleng(V v) { const float s = ssqrt(squares(v)); return s != 0.0f ? sdiv(1.0f, s) : s; }
static inline float esqrt(float v) { return v >= 0.0f ? ssqrt(v) : v; }
static inline float ersqrt(float v)
{
    if (!(v >= 0.0f))
        return v;
    const float s = ssqrt(v);
    return s != 0.0f ? sdiv(1.0f, s) : s;
}
static inline float ercpr(float v) { return v != 0.0f ? normal(sdiv(1.0f, v)) : v; }
}
