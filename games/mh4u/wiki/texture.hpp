#pragma once

// The game's TEX textures ("TEX\0", archive type kTypeTexture) as RGBA8 pixels, for the wiki's icons (docs/17-wiki.md).

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace mhf::mh4u::wiki {

// Pixels row by row from the top left, each the bytes R, G, B, A in memory order (R is the low byte).
struct Image {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> rgba;
};

// The largest level of a texture; std::nullopt when its format is unknown or it is damaged.
std::optional<Image> decode_texture(std::span<const std::uint8_t> tex);

// A rectangle of an image; what is outside the image is transparent.
Image crop(const Image &image, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height);

// A pixel with its R, G and B multiplied by a colour, as the game tints its grey icons.
std::uint32_t tint(std::uint32_t pixel, std::array<std::uint8_t, 3> colour);

} // namespace mhf::mh4u::wiki
