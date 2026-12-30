#include "texture.hpp"

#include "source.hpp"

#include <algorithm>
#include <cstddef>

namespace mhf::mh4u::wiki {
namespace {

// The format byte of the header. The console's own formats, in its 8x8 tiles.
enum Format : std::uint8_t {
    kRgba4 = 1,
    kRgb5a1 = 2,
    kRgba8 = 3,
    kRgb565 = 4,
    kEtc1 = 11,
    kEtc1A4 = 12,
    kA4 = 14,
    kL4 = 15,
    kLa4 = 16,
    kRgb8 = 17,
};

constexpr std::size_t kHeader = 20; // u32 magic, version, sizes, format, and the offset of the level's data

int bits_per_pixel(std::uint8_t format) {
    switch (format) {
    case kEtc1:
    case kA4:
    case kL4: return 4;
    case kEtc1A4:
    case kLa4: return 8;
    case kRgba4:
    case kRgb5a1:
    case kRgb565: return 16;
    case kRgb8: return 24;
    case kRgba8: return 32;
    default: return 0;
    }
}

constexpr std::uint32_t pack(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a) {
    return r | g << 8 | b << 16 | a << 24;
}
constexpr std::uint32_t from4(std::uint32_t v) { return (v & 15) * 17; }
constexpr std::uint32_t from5(std::uint32_t v) { return (v & 31) << 3 | (v & 31) >> 2; }
constexpr std::uint32_t from6(std::uint32_t v) { return (v & 63) << 2 | (v & 63) >> 4; }

// The place of a pixel in its 8x8 tile: the bits of x and y interleaved.
constexpr std::uint32_t morton(std::uint32_t x, std::uint32_t y) {
    std::uint32_t at = 0;
    for (std::uint32_t bit = 0; bit < 3; ++bit) at |= (x >> bit & 1) << (2 * bit) | (y >> bit & 1) << (2 * bit + 1);
    return at;
}

std::uint32_t read_pixel(std::span<const std::uint8_t> data, std::uint8_t format, std::size_t index) {
    switch (format) {
    case kRgba4: {
        const std::uint32_t v = le16(data, index * 2);
        return pack(from4(v >> 12), from4(v >> 8), from4(v >> 4), from4(v));
    }
    case kRgb5a1: {
        const std::uint32_t v = le16(data, index * 2);
        return pack(from5(v >> 11), from5(v >> 6), from5(v >> 1), (v & 1) * 255);
    }
    case kRgb565: {
        const std::uint32_t v = le16(data, index * 2);
        return pack(from5(v >> 11), from6(v >> 5), from5(v), 255);
    }
    case kRgba8: return pack(data[index * 4 + 3], data[index * 4 + 2], data[index * 4 + 1], data[index * 4]);
    case kRgb8: return pack(data[index * 3 + 2], data[index * 3 + 1], data[index * 3], 255);
    case kLa4: {
        const std::uint32_t l = from4(data[index] >> 4);
        return pack(l, l, l, from4(data[index]));
    }
    case kL4: {
        const std::uint32_t l = from4(data[index / 2] >> (index % 2 * 4));
        return pack(l, l, l, 255);
    }
    default: return pack(255, 255, 255, from4(data[index / 2] >> (index % 2 * 4))); // kA4
    }
}

// A 4x4 ETC1 block, stored as a little-endian u64, as 16 pixels row by row.
std::array<std::uint32_t, 16> etc1_block(std::span<const std::uint8_t> data) {
    static constexpr int kModifiers[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    const std::uint32_t pixels = le32(data, 0), head = le32(data, 4);
    const bool flip = head & 1, differential = head & 2;
    int base[2][3];
    for (int c = 0; c < 3; ++c) {
        const std::uint32_t v = head >> (24 - 8 * c) & 0xFF;
        if (differential) {
            const int first = static_cast<int>(v >> 3), delta = static_cast<int>(v & 7);
            const int second = first + (delta >= 4 ? delta - 8 : delta);
            base[0][c] = static_cast<int>(from5(static_cast<std::uint32_t>(first)));
            base[1][c] = static_cast<int>(from5(static_cast<std::uint32_t>(second)));
        } else {
            base[0][c] = static_cast<int>(from4(v >> 4));
            base[1][c] = static_cast<int>(from4(v));
        }
    }
    const std::uint32_t tables[2] = {head >> 5 & 7, head >> 2 & 7};
    std::array<std::uint32_t, 16> out{};
    for (std::uint32_t x = 0; x < 4; ++x) {
        for (std::uint32_t y = 0; y < 4; ++y) {
            const std::uint32_t at = x * 4 + y, half = (flip ? y : x) / 2;
            int add = kModifiers[tables[half]][pixels >> at & 1];
            if (pixels >> (at + 16) & 1) add = -add;
            const auto channel = [&](int c) { return static_cast<std::uint32_t>(std::clamp(base[half][c] + add, 0, 255)); };
            out[y * 4 + x] = pack(channel(0), channel(1), channel(2), 255);
        }
    }
    return out;
}

void decode_etc1(Image &image, std::span<const std::uint8_t> data, bool with_alpha) {
    const std::size_t block = with_alpha ? 16 : 8;
    std::size_t at = 0;
    for (std::uint32_t ty = 0; ty < image.height; ty += 8) {
        for (std::uint32_t tx = 0; tx < image.width; tx += 8) {
            for (std::uint32_t part = 0; part < 4; ++part, at += block) {
                const auto pixels = etc1_block(data.subspan(at + block - 8, 8));
                for (std::uint32_t y = 0; y < 4; ++y) {
                    for (std::uint32_t x = 0; x < 4; ++x) {
                        std::uint32_t pixel = pixels[y * 4 + x];
                        if (with_alpha) { // 4 bits a pixel, column by column, before the block's colours
                            const std::uint32_t n = x * 4 + y;
                            pixel = (pixel & 0x00FFFFFF) | from4(data[at + n / 2] >> (n % 2 * 4)) << 24;
                        }
                        image.rgba[std::size_t{ty + part / 2 * 4 + y} * image.width + tx + part % 2 * 4 + x] = pixel;
                    }
                }
            }
        }
    }
}

} // namespace

std::optional<Image> decode_texture(std::span<const std::uint8_t> tex) {
    if (tex.size() < kHeader || tex[0] != 'T' || tex[1] != 'E' || tex[2] != 'X' || tex[3] != 0) return std::nullopt;
    // Sizes: 6 bits of level count, 13 of width, 13 of height. The format is the byte after the image count.
    const std::uint32_t sizes = le32(tex, 8);
    Image image;
    image.width = sizes >> 6 & 0x1FFF;
    image.height = sizes >> 19;
    const std::uint8_t format = tex[13];
    const int bits = bits_per_pixel(format);
    if (bits == 0 || image.width == 0 || image.height == 0 || image.width % 8 != 0 || image.height % 8 != 0) return std::nullopt;
    const std::size_t count = std::size_t{image.width} * image.height;
    // The offsets of the levels, one u32 each, count from the end of their list.
    const std::size_t levels = std::max<std::size_t>(sizes & 0x3F, 1);
    const std::size_t start = kHeader - 4 + levels * 4;
    if (tex.size() < start) return std::nullopt;
    const std::size_t offset = le32(tex, kHeader - 4), size = count * static_cast<std::size_t>(bits) / 8;
    if (offset > tex.size() - start || size > tex.size() - start - offset) return std::nullopt;
    const auto data = tex.subspan(start + offset, size);
    image.rgba.resize(count);
    if (format == kEtc1 || format == kEtc1A4) {
        decode_etc1(image, data, format == kEtc1A4);
        return image;
    }
    std::size_t tile = 0;
    for (std::uint32_t ty = 0; ty < image.height; ty += 8)
        for (std::uint32_t tx = 0; tx < image.width; tx += 8, tile += 64)
            for (std::uint32_t y = 0; y < 8; ++y)
                for (std::uint32_t x = 0; x < 8; ++x)
                    image.rgba[std::size_t{ty + y} * image.width + tx + x] = read_pixel(data, format, tile + morton(x, y));
    return image;
}

Image crop(const Image &image, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height) {
    Image out{width, height, std::vector<std::uint32_t>(std::size_t{width} * height)};
    if (x >= image.width || y >= image.height) return out;
    const std::uint32_t columns = std::min(width, image.width - x), rows = std::min(height, image.height - y);
    for (std::uint32_t row = 0; row < rows; ++row)
        std::copy_n(image.rgba.begin() + static_cast<std::ptrdiff_t>(std::size_t{y + row} * image.width + x), columns,
                    out.rgba.begin() + static_cast<std::ptrdiff_t>(std::size_t{row} * width));
    return out;
}

std::uint32_t tint(std::uint32_t pixel, std::array<std::uint8_t, 3> colour) {
    const auto channel = [&](int shift, std::uint8_t by) { return (pixel >> shift & 0xFF) * by / 255 << shift; };
    return channel(0, colour[0]) | channel(8, colour[1]) | channel(16, colour[2]) | (pixel & 0xFF000000);
}

} // namespace mhf::mh4u::wiki
