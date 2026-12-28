// How the chip lays out a picture in memory: 8x8 micro tiles, in larger ones spread over its 2 pipes and 4 banks.
#include <algorithm>
#include <bit>
#include <cstring>

#include "latte.hpp"

namespace mhf::wiiu {
namespace {
constexpr uint32_t kPipes = 2, kBanks = 4;
uint32_t align(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }
uint32_t thickness(uint32_t mode) { return mode == 3 || mode == 7 || mode == 11 || mode == 13 || mode == 15 ? 4 : 1; }
bool is_macro(uint32_t mode) { return mode >= 4 && mode <= 15; }

uint32_t index_in_micro_tile(uint32_t x, uint32_t y, uint32_t z, uint32_t bits, uint32_t thick, bool depth) {
    const uint32_t x0 = x & 1, x1 = x >> 1 & 1, x2 = x >> 2 & 1, y0 = y & 1, y1 = y >> 1 & 1, y2 = y >> 2 & 1;
    const auto pack = [](uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) { return a | b << 1 | c << 2 | d << 3 | e << 4 | f << 5; };
    uint32_t i;
    if (depth || thick > 1) i = pack(x0, y0, x1, y1, x2, y2);
    else if (bits == 8) i = pack(x0, x1, x2, y1, y0, y2);
    else if (bits == 16) i = pack(x0, x1, x2, y0, y1, y2);
    else if (bits == 64) i = pack(x0, y0, x1, x2, y1, y2);
    else if (bits == 128) i = pack(y0, x0, x1, x2, y1, y2);
    else i = pack(x0, x1, y0, x2, y1, y2);
    if (thick > 1) i = pack(x0, y0, z & 1, x1, y1, z >> 1 & 1) | x2 << 6 | y2 << 7;
    return i;
}
}  // namespace

uint32_t format_bits(uint32_t format) {
    static const uint8_t bits[64] = {0,  8, 8, 0, 0,  16, 16, 16, 16, 16, 16, 16, 16, 32, 32, 32, 32, 32, 32, 32, 32, 32,  32,  32, 32, 32, 32, 32, 64, 64, 64, 64,
                                     64, 0, 128, 128, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 96, 96, 64, 128, 128, 64, 128, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    return bits[format & 63];
}

SurfaceShape surface_shape(uint32_t format, uint32_t mode, uint32_t width, uint32_t height, uint32_t slices, uint32_t level, bool volume) {
    const uint32_t bits = std::max(format_bits(format), 8u);
    if (mode == 0) mode = volume ? 7 : 4;
    if (level) {
        const auto smaller = [&](uint32_t v) { return std::max(v >> level, 1u); };
        width = std::bit_ceil(smaller(width)), height = std::bit_ceil(smaller(height));
        if (volume) slices = std::bit_ceil(smaller(slices));
    }
    if (is_block_format(format)) width = (width + 3) / 4, height = (height + 3) / 4;
    if (thickness(mode) > 1 && slices < 4) mode = mode == 3 ? 2 : 4;
    uint32_t t = thickness(mode);
    if (level && is_macro(mode)) {
        const uint32_t pitch_unit = std::max(8 * kBanks, kBanks * (256 / bits / t));
        if (width < pitch_unit || height < 8 * kPipes) mode = t > 1 && slices >= 4 ? 3 : 2, t = thickness(mode);
    }
    uint32_t pitch_unit, height_unit, base;
    if (mode == 1 || mode == 16) pitch_unit = std::max(64u, 2048 / bits), height_unit = 1, base = 256;
    else if (!is_macro(mode)) pitch_unit = std::max(8u, 256 / bits / t), height_unit = 8, base = 256;
    else {
        pitch_unit = std::max(8 * kBanks, kBanks * (256 / bits / t)), height_unit = 8 * kPipes;
        base = pitch_unit * height_unit * t * bits / 8;
    }
    const uint32_t pitch = align(width, pitch_unit), rows = align(height, height_unit), depth = align(slices, t);
    return {pitch, rows, depth, mode, static_cast<uint32_t>(static_cast<uint64_t>(pitch) * rows * depth * bits / 8), base};
}

namespace {
template <bool kBack>
void copy(uint8_t* row, uint8_t* tiled, size_t bytes) {
    kBack ? std::memcpy(tiled, row, bytes) : std::memcpy(row, tiled, bytes);
}
template <bool kBack>
void move_tiles(uint8_t* tiled, uint8_t* rows, const SurfaceShape& shape, uint32_t bits, uint32_t swizzle, uint32_t slice, uint32_t width, uint32_t height, bool depth) {
    const uint32_t bytes = bits / 8, t = thickness(shape.tile_mode);
    const uint64_t slice_bytes = static_cast<uint64_t>(shape.pitch) * shape.height * t * bytes, slice_at = slice_bytes * (slice / t);
    width = std::min(width, shape.pitch), height = std::min(height, shape.height);
    if (shape.tile_mode <= 1 || shape.tile_mode == 16) {
        for (uint32_t y = 0; y < height; ++y) copy<kBack>(rows + static_cast<size_t>(y) * width * bytes, tiled + slice_at + static_cast<size_t>(y) * shape.pitch * bytes, static_cast<size_t>(width) * bytes);
        return;
    }
    uint32_t inside[64];
    for (uint32_t i = 0; i < 64; ++i) inside[i] = index_in_micro_tile(i & 7, i >> 3, slice % t, bits, t, depth) * bytes;
    const uint32_t micro = 64 * t * bytes;
    if (!is_macro(shape.tile_mode)) {
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                copy<kBack>(rows + (static_cast<size_t>(y) * width + x) * bytes, tiled + slice_at + static_cast<size_t>(y / 8 * (shape.pitch / 8) + x / 8) * micro + inside[(y & 7) << 3 | (x & 7)], bytes);
        return;
    }
    const uint32_t swizzled = (swizzle >> 8 & 1) + kPipes * (swizzle >> 9 & 3), rotation = kPipes * (kBanks / 2 - 1) * (slice / t);
    const uint32_t macro_bytes = 32 * 16 * t * bytes, per_row = shape.pitch / 32;
    for (uint32_t ty = 0; ty < height; ty += 8) {
        for (uint32_t tx = 0; tx < width; tx += 8) {
            uint32_t pipe = (ty ^ tx) >> 3 & 1;
            uint32_t bank = ((ty / (16 * kPipes) ^ tx >> 3) & 1) | ((ty / (8 * kPipes) ^ tx >> 4) & 1) << 1;
            const uint32_t both = ((pipe + kPipes * bank) ^ (swizzled + rotation)) % (kPipes * kBanks);
            pipe = both % kPipes, bank = both / kPipes;
            const uint64_t macro = static_cast<uint64_t>(macro_bytes) * (tx / 32 + per_row * (ty / 16)) + slice_at;
            for (uint32_t y = ty; y < std::min(ty + 8, height); ++y)
                for (uint32_t x = tx; x < std::min(tx + 8, width); ++x) {
                    const uint64_t total = inside[(y & 7) << 3 | (x & 7)] + (macro >> 3);
                    const uint64_t at = bank << 9 | pipe << 8 | (total & 255) | (total & ~255ull) << 3;
                    copy<kBack>(rows + (static_cast<size_t>(y) * width + x) * bytes, tiled + at, bytes);
                }
        }
    }
}
}  // namespace
void untile(const uint8_t* from, uint8_t* to, const SurfaceShape& shape, uint32_t bits, uint32_t swizzle, uint32_t slice, uint32_t width, uint32_t height, bool depth) {
    move_tiles<false>(const_cast<uint8_t*>(from), to, shape, bits, swizzle, slice, width, height, depth);
}
void tile(const uint8_t* from, uint8_t* to, const SurfaceShape& shape, uint32_t bits, uint32_t swizzle, uint32_t slice, uint32_t width, uint32_t height) {
    move_tiles<true>(to, const_cast<uint8_t*>(from), shape, bits, swizzle, slice, width, height, false);
}
}  // namespace mhf::wiiu
