#pragma once

// Four floats worked on at once: SSE2 on x86-64, NEON on arm64, one by one elsewhere. Only plain sums and products, each
// rounded on its own as the scalar code's are, so both give the same numbers.

#include <cstring>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace mhf::psp::gpu {

#if defined(__SSE2__) || defined(_M_X64)
struct Four {
    __m128 v;
    static Four load(const float *p) { return {_mm_loadu_ps(p)}; }
    static Four all(float f) { return {_mm_set1_ps(f)}; }
    void store(float *p) const { _mm_storeu_ps(p, v); }
    // Each of p[0..3], kept within 0 and 255 and rounded, as a byte.
    static void bytes(const float *p, unsigned char *out) {
        const __m128 in = _mm_min_ps(_mm_max_ps(_mm_loadu_ps(p), _mm_setzero_ps()), _mm_set1_ps(255.0f));
        const __m128i whole = _mm_cvttps_epi32(_mm_add_ps(in, _mm_set1_ps(0.5f)));
        const __m128i halves = _mm_packs_epi32(whole, whole);
        const int four = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
        std::memcpy(out, &four, 4);
    }
    friend Four operator+(Four a, Four b) { return {_mm_add_ps(a.v, b.v)}; }
    friend Four operator*(Four a, Four b) { return {_mm_mul_ps(a.v, b.v)}; }
    friend Four operator/(Four a, Four b) { return {_mm_div_ps(a.v, b.v)}; }
};
#elif defined(__ARM_NEON) && defined(__aarch64__)
struct Four {
    float32x4_t v;
    static Four load(const float *p) { return {vld1q_f32(p)}; }
    static Four all(float f) { return {vdupq_n_f32(f)}; }
    void store(float *p) const { vst1q_f32(p, v); }
    // Each of p[0..3], kept within 0 and 255 and rounded, as a byte.
    static void bytes(const float *p, unsigned char *out) {
        const float32x4_t in = vminq_f32(vmaxq_f32(vld1q_f32(p), vdupq_n_f32(0.0f)), vdupq_n_f32(255.0f));
        const uint16x4_t halves = vmovn_u32(vcvtq_u32_f32(vaddq_f32(in, vdupq_n_f32(0.5f))));
        const uint32_t four = vget_lane_u32(vreinterpret_u32_u8(vmovn_u16(vcombine_u16(halves, halves))), 0);
        std::memcpy(out, &four, 4);
    }
    friend Four operator+(Four a, Four b) { return {vaddq_f32(a.v, b.v)}; }
    friend Four operator*(Four a, Four b) { return {vmulq_f32(a.v, b.v)}; }
    friend Four operator/(Four a, Four b) { return {vdivq_f32(a.v, b.v)}; }
};
#else
struct Four {
    float v[4];
    static Four load(const float *p) {
        Four r;
        std::memcpy(r.v, p, sizeof r.v);
        return r;
    }
    static Four all(float f) { return {{f, f, f, f}}; }
    void store(float *p) const { std::memcpy(p, v, sizeof v); }
    // Each of p[0..3], kept within 0 and 255 and rounded, as a byte.
    static void bytes(const float *p, unsigned char *out) {
        for (int i = 0; i < 4; ++i) out[i] = static_cast<unsigned char>((p[i] > 0.0f ? (p[i] < 255.0f ? p[i] : 255.0f) : 0.0f) + 0.5f);
    }
    friend Four operator+(Four a, Four b) { return {{a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3]}}; }
    friend Four operator*(Four a, Four b) { return {{a.v[0] * b.v[0], a.v[1] * b.v[1], a.v[2] * b.v[2], a.v[3] * b.v[3]}}; }
    friend Four operator/(Four a, Four b) { return {{a.v[0] / b.v[0], a.v[1] / b.v[1], a.v[2] / b.v[2], a.v[3] / b.v[3]}}; }
};
#endif

} // namespace mhf::psp::gpu
