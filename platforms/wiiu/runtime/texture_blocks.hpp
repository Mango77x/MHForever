// Pictures in the blocks of four by four that desktop graphics cards read (BC1 to BC5), as plain pixels: many phones do not
// read them.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace mhf::wiiu {

// Eight bytes of a BC4 block, as in BC3's alpha and each half of BC5: sixteen values.
inline void decode_ramp(const uint8_t* from, bool is_signed, uint8_t out[16]) {
    int v[8];
    const int least = is_signed ? -127 : 0, most = is_signed ? 127 : 255;
    v[0] = is_signed ? std::max<int>(static_cast<int8_t>(from[0]), -127) : from[0], v[1] = is_signed ? std::max<int>(static_cast<int8_t>(from[1]), -127) : from[1];
    if (v[0] > v[1])
        for (int i = 1; i < 7; ++i) v[i + 1] = ((7 - i) * v[0] + i * v[1]) / 7;
    else {
        for (int i = 1; i < 5; ++i) v[i + 1] = ((5 - i) * v[0] + i * v[1]) / 5;
        v[6] = least, v[7] = most;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<uint64_t>(from[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i) out[i] = static_cast<uint8_t>(v[bits >> (3 * i) & 7]);
}

// Sixteen colours, four bytes each. `clear`: BC1, where one of the four may be see-through.
inline void decode_colours(const uint8_t* from, bool clear, uint8_t out[64]) {
    const uint32_t a = from[0] | from[1] << 8, b = from[2] | from[3] << 8;
    int c[4][4];
    for (int i = 0; i < 2; ++i) {
        const uint32_t v = i ? b : a, red = v >> 11, green = v >> 5 & 63, blue = v & 31;
        c[i][0] = static_cast<int>(red << 3 | red >> 2), c[i][1] = static_cast<int>(green << 2 | green >> 4), c[i][2] = static_cast<int>(blue << 3 | blue >> 2), c[i][3] = 255;
    }
    const bool four = a > b || !clear;
    for (int k = 0; k < 3; ++k) {
        c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2;
        c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
    }
    c[2][3] = 255, c[3][3] = four ? 255 : 0;
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 4; ++k) out[4 * i + k] = static_cast<uint8_t>(c[from[4 + i / 4] >> (2 * (i % 4)) & 3][k]);
}

// `kind` 1 to 5. Four bytes a pixel for the first three, one for BC4 and two for BC5.
inline void decode_blocks(int kind, bool is_signed, const uint8_t* from, uint8_t* to, uint32_t width, uint32_t height) {
    const uint32_t bytes = kind <= 3 ? 4 : kind == 4 ? 1 : 2, size = kind == 1 || kind == 4 ? 8 : 16;
    for (uint32_t y = 0; y < height; y += 4)
        for (uint32_t x = 0; x < width; x += 4, from += size) {
            uint8_t block[64], ramp[16];
            if (kind <= 3) {
                decode_colours(from + (kind == 1 ? 0 : 8), kind == 1, block);
                if (kind == 2)
                    for (int i = 0; i < 16; ++i) block[4 * i + 3] = static_cast<uint8_t>((from[i / 2] >> (4 * (i % 2)) & 15) * 17);
                if (kind == 3) {
                    decode_ramp(from, false, ramp);
                    for (int i = 0; i < 16; ++i) block[4 * i + 3] = ramp[i];
                }
            } else
                for (uint32_t half = 0; half < bytes; ++half) {
                    decode_ramp(from + 8 * half, is_signed, ramp);
                    for (uint32_t i = 0; i < 16; ++i) block[bytes * i + half] = ramp[i];
                }
            const uint32_t columns = std::min(width - x, 4u);
            for (uint32_t row = 0; row < std::min(height - y, 4u); ++row) std::memcpy(to + (static_cast<size_t>(y + row) * width + x) * bytes, block + row * 4 * bytes, columns * bytes);
        }
}

}  // namespace mhf::wiiu
