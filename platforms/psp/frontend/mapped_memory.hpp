// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SSE4_1__) || defined(__AVX__)
#include <immintrin.h>
#endif

namespace mhf::psp {

// Copies what the GPU wrote out of a mapped buffer. A driver may map it in memory the processor does not cache (Intel's integrated
// graphics do), where every read goes out to the memory chips: a picture read there pixel by pixel took some 40 ms. Copied whole
// first it takes well under one, so nothing else may read such a buffer directly.
inline void copy_mapped(std::uint8_t *to, const std::uint8_t *from, std::size_t bytes) {
#if defined(__SSE4_1__) || defined(__AVX__)
    // Streaming loads take a whole cache line at a time from such memory. They need an address of 16.
    if (reinterpret_cast<std::uintptr_t>(from) % 16 == 0) {
        for (; bytes >= 64; bytes -= 64, from += 64, to += 64) {
            auto *const lines = reinterpret_cast<__m128i *>(const_cast<std::uint8_t *>(from));
            const __m128i a = _mm_stream_load_si128(lines), b = _mm_stream_load_si128(lines + 1);
            const __m128i c = _mm_stream_load_si128(lines + 2), d = _mm_stream_load_si128(lines + 3);
            auto *const out = reinterpret_cast<__m128i *>(to);
            _mm_storeu_si128(out, a);
            _mm_storeu_si128(out + 1, b);
            _mm_storeu_si128(out + 2, c);
            _mm_storeu_si128(out + 3, d);
        }
    }
#endif
    if (bytes != 0) std::memcpy(to, from, bytes);
}

} // namespace mhf::psp
