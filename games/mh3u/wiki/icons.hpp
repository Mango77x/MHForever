#pragma once

// 3 Ultimate's icons (docs/26-wiki-mh3u.md): the textures the game draws them from and the colours it gives them.

#include "source.hpp"

#include "../../mh4u/wiki/texture.hpp"

namespace mhf::mh3u::wiki {

using mh4u::wiki::Image;
using Colour = std::array<std::uint8_t, 3>;

// The item and weapon icons: squares of 22 pixels, ten to a row.
inline constexpr std::uint32_t kIconSize = 22;

// A texture of the menus' archives; std::nullopt without a PNG encoder or when the cartridge does not have it (the wiki goes on
// without the icons).
std::optional<Image> icon_texture(Source &source, const char *archive, const char *name);

std::vector<Colour> item_colours(Source &source);   // by the colour of an item's record
std::vector<Colour> rarity_colours(Source &source); // by rarity - 1

// A sheet of equal squares, `columns` to a row.
struct Sheet {
    std::uint32_t size, columns;
    std::vector<Image> squares;

    // As a data: URL, "" when it cannot be encoded.
    [[nodiscard]] std::string url(const Source &source) const;
};

// Icon `icon` of the texture in a colour; std::nullopt outside it.
std::optional<Image> icon(const Image &texture, std::uint32_t number, Colour colour);

} // namespace mhf::mh3u::wiki
