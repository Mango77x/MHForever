// Four floats at a time for the processors without SSE (ARM): the few of its operations the shader units use
// (pica_shader.cpp), under their usual names, over the compiler's own vectors. MHF_VECTOR4_PORTABLE builds this on x86 too,
// where the tests can hold it against the scalar path.

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace mhf::ctr {

using __m128 = float __attribute__((vector_size(16)));
using __m128i = std::int32_t __attribute__((vector_size(16)));

inline __m128i _mm_castps_si128(__m128 v) { return reinterpret_cast<__m128i>(v); }
inline __m128 _mm_castsi128_ps(__m128i v) { return reinterpret_cast<__m128>(v); }

inline __m128 _mm_setzero_ps() { return __m128{0, 0, 0, 0}; }
inline __m128i _mm_setzero_si128() { return __m128i{0, 0, 0, 0}; }
inline __m128 _mm_set1_ps(float v) { return __m128{v, v, v, v}; }
inline __m128i _mm_set1_epi32(std::int32_t v) { return __m128i{v, v, v, v}; }
inline __m128 _mm_setr_ps(float a, float b, float c, float d) { return __m128{a, b, c, d}; }
inline __m128i _mm_set_epi32(std::int32_t d, std::int32_t c, std::int32_t b, std::int32_t a) { return __m128i{a, b, c, d}; }

inline __m128 _mm_loadu_ps(const float* p) { __m128 v; std::memcpy(&v, p, sizeof v); return v; }
inline __m128 _mm_load_ps(const float* p) { return _mm_loadu_ps(p); }
inline void _mm_storeu_ps(float* p, __m128 v) { std::memcpy(p, &v, sizeof v); }
inline void _mm_store_ps(float* p, __m128 v) { _mm_storeu_ps(p, v); }
inline void _mm_store_si128(__m128i* p, __m128i v) { *p = v; }

inline __m128 _mm_add_ps(__m128 a, __m128 b) { return a + b; }
inline __m128 _mm_mul_ps(__m128 a, __m128 b) { return a * b; }
inline __m128 _mm_div_ps(__m128 a, __m128 b) { return a / b; }

inline __m128i _mm_and_si128(__m128i a, __m128i b) { return a & b; }
inline __m128i _mm_andnot_si128(__m128i a, __m128i b) { return ~a & b; }
inline __m128i _mm_or_si128(__m128i a, __m128i b) { return a | b; }
inline __m128 _mm_and_ps(__m128 a, __m128 b) { return _mm_castsi128_ps(_mm_castps_si128(a) & _mm_castps_si128(b)); }
inline __m128 _mm_andnot_ps(__m128 a, __m128 b) { return _mm_castsi128_ps(~_mm_castps_si128(a) & _mm_castps_si128(b)); }
inline __m128 _mm_or_ps(__m128 a, __m128 b) { return _mm_castsi128_ps(_mm_castps_si128(a) | _mm_castps_si128(b)); }
inline __m128 _mm_xor_ps(__m128 a, __m128 b) { return _mm_castsi128_ps(_mm_castps_si128(a) ^ _mm_castps_si128(b)); }

inline __m128i _mm_cmpeq_epi32(__m128i a, __m128i b) { return reinterpret_cast<__m128i>(a == b); }
inline __m128 _mm_cmpeq_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a == b); }
inline __m128 _mm_cmpneq_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a != b); }
inline __m128 _mm_cmplt_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a < b); }
inline __m128 _mm_cmple_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a <= b); }
inline __m128 _mm_cmpgt_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a > b); }
inline __m128 _mm_cmpge_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a >= b); }
inline __m128 _mm_cmpunord_ps(__m128 a, __m128 b) { return _mm_or_ps(_mm_cmpneq_ps(a, a), _mm_cmpneq_ps(b, b)); }

// As x86 has them: the second value when either is not a number or both are equal.
inline __m128 _mm_max_ps(__m128 a, __m128 b) { const __m128 m = _mm_cmpgt_ps(a, b); return _mm_or_ps(_mm_and_ps(m, a), _mm_andnot_ps(m, b)); }
inline __m128 _mm_min_ps(__m128 a, __m128 b) { const __m128 m = _mm_cmplt_ps(a, b); return _mm_or_ps(_mm_and_ps(m, a), _mm_andnot_ps(m, b)); }

inline __m128i _mm_cvttps_epi32(__m128 v) { // the lowest integer for what does not fit in one
    const __m128i fits = reinterpret_cast<__m128i>(v >= -2147483648.0f) & reinterpret_cast<__m128i>(v < 2147483648.0f);
    return __builtin_convertvector(reinterpret_cast<__m128>(reinterpret_cast<__m128i>(v) & fits), __m128i) | (~fits & _mm_set1_epi32(INT32_MIN));
}

inline int _mm_movemask_ps(__m128 v) {
    const __m128i bits = (_mm_castps_si128(v) >> 31) & __m128i{1, 2, 4, 8};
#if defined(__aarch64__)
    return vaddvq_s32(reinterpret_cast<int32x4_t>(bits));
#else
    return bits[0] | bits[1] | bits[2] | bits[3];
#endif
}

inline __m128 _mm_sqrt_ps(__m128 v) {
#if defined(__aarch64__)
    return reinterpret_cast<__m128>(vsqrtq_f32(reinterpret_cast<float32x4_t>(v)));
#else
    return __m128{std::sqrt(v[0]), std::sqrt(v[1]), std::sqrt(v[2]), std::sqrt(v[3])};
#endif
}

inline void transpose4(__m128& a, __m128& b, __m128& c, __m128& d) {
    const __m128 ab_low = __builtin_shufflevector(a, b, 0, 4, 1, 5);
    const __m128 ab_high = __builtin_shufflevector(a, b, 2, 6, 3, 7);
    const __m128 cd_low = __builtin_shufflevector(c, d, 0, 4, 1, 5);
    const __m128 cd_high = __builtin_shufflevector(c, d, 2, 6, 3, 7);
    a = __builtin_shufflevector(ab_low, cd_low, 0, 1, 4, 5);
    b = __builtin_shufflevector(ab_low, cd_low, 2, 3, 6, 7);
    c = __builtin_shufflevector(ab_high, cd_high, 0, 1, 4, 5);
    d = __builtin_shufflevector(ab_high, cd_high, 2, 3, 6, 7);
}

// Each byte of the result is the byte of `v` that `mask` says.
inline __m128 shuffle_bytes(__m128 v, const std::uint8_t* mask) {
#if defined(__aarch64__)
    return reinterpret_cast<__m128>(vqtbl1q_u8(reinterpret_cast<uint8x16_t>(v), vld1q_u8(mask)));
#else
    std::uint8_t in[16], out[16];
    std::memcpy(in, &v, 16);
    for (int i = 0; i < 16; ++i) out[i] = in[mask[i] & 15];
    __m128 r;
    std::memcpy(&r, out, 16);
    return r;
#endif
}

} // namespace mhf::ctr
