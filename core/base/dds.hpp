// DDS files, for texture packs: RGBA8, or the blocks graphics cards take as they are (BC1, BC2, BC3, BC5 and BC7).

#pragma once

#include <cstdint>
#include <vector>

namespace mhf {

struct DdsImage {
    std::uint32_t width = 0, height = 0;
    std::uint32_t compressed = 0;                       // OpenGL's name for the blocks; 0: RGBA8
    std::vector<std::vector<std::uint8_t>> levels;      // the rows in the file's order
};
// Up to `most` mip levels. False when the file is not one of these.
bool read_dds(const std::vector<std::uint8_t>& file, DdsImage& out, std::uint32_t most = 16);

} // namespace mhf
