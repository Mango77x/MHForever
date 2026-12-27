#include "base/dds.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace mhf {

bool read_dds(const std::vector<std::uint8_t>& file, DdsImage& out, std::uint32_t most) {
    const auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        if (at + 4 <= file.size()) std::memcpy(&v, file.data() + at, 4);
        return v;
    };
    if (file.size() < 128 || std::memcmp(file.data(), "DDS ", 4) != 0) return false;
    const std::uint32_t height = u32(12), width = u32(16), format = u32(80), four_cc = u32(84), bits = u32(88), red_mask = u32(92);
    // Mip levels are counted only when a flag says so.
    const std::uint32_t levels = std::clamp((u32(8) & 0x20000u) != 0 ? u32(28) : 1u, 1u, std::max(most, 1u));
    std::size_t data = 128;
    constexpr std::uint32_t kDxt1 = 0x31545844, kDxt3 = 0x33545844, kDxt5 = 0x35545844, kAti2 = 0x32495441, kBc5u = 0x55354342, kDx10 = 0x30315844;
    enum { Rgba, Bgra, Bc1, Bc2, Bc3, Bc5, Bc7, Unknown } kind = Unknown;
    if ((format & 4) != 0) { // a four-character code
        if (four_cc == kDxt1) kind = Bc1;
        else if (four_cc == kDxt3) kind = Bc2;
        else if (four_cc == kDxt5) kind = Bc3;
        else if (four_cc == kAti2 || four_cc == kBc5u) kind = Bc5;
        else if (four_cc == kDx10) {
            data += 20;
            switch (u32(128)) {
            case 28: case 29: kind = Rgba; break;
            case 87: case 91: kind = Bgra; break;
            case 71: case 72: kind = Bc1; break;
            case 74: case 75: kind = Bc2; break;
            case 77: case 78: kind = Bc3; break;
            case 83: case 84: kind = Bc5; break;
            case 98: case 99: kind = Bc7; break;
            default: break;
            }
        }
    } else if ((format & 0x40) != 0 && bits == 32) { // uncompressed RGB(A)
        kind = red_mask == 0x000000FF ? Rgba : Bgra;
    }
    if (kind == Unknown || width == 0 || height == 0 || width > 32768 || height > 32768) return false;
    out = {};
    for (std::uint32_t level = 0; level < levels; ++level) {
        const std::size_t w = std::max(width >> level, 1u), h = std::max(height >> level, 1u);
        const std::size_t size = kind == Rgba || kind == Bgra ? w * h * 4 : (w + 3) / 4 * ((h + 3) / 4) * (kind == Bc1 ? 8 : 16);
        if (data + size > file.size()) break;
        std::vector<std::uint8_t>& pixels = out.levels.emplace_back(file.begin() + static_cast<std::ptrdiff_t>(data), file.begin() + static_cast<std::ptrdiff_t>(data + size));
        if (kind == Bgra) {
            for (std::size_t i = 0; i < size; i += 4) std::swap(pixels[i], pixels[i + 2]);
        }
        data += size;
        if (w == 1 && h == 1) break;
    }
    if (out.levels.empty()) return false;
    out.width = width;
    out.height = height;
    // OpenGL's compressed formats: S3TC DXT1, DXT3 and DXT5, RGTC2, BPTC.
    out.compressed = kind == Bc1 ? 0x83F1 : kind == Bc2 ? 0x83F2 : kind == Bc3 ? 0x83F3 : kind == Bc5 ? 0x8DBD : kind == Bc7 ? 0x8E8C : 0;
    return true;
}

} // namespace mhf
