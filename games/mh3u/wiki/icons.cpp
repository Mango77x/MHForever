#include "icons.hpp"

#include "../../mh4u/wiki/initialiser.hpp"

#include <algorithm>
#include <stdexcept>

namespace mhf::mh3u::wiki {
namespace {

// The tables of colours are built when the game starts, not stored: this is the code that does it, and where it puts them.
struct ColourTable {
    std::uint32_t code, end, address, count;
};
constexpr ColourTable kItemColours{0xA5197C, 0xA51C54, 0xCB9964, 14}, kRarityColours{0xA501A4, 0xA503B0, 0xCB986C, 10};
constexpr std::uint32_t kIconsPerRow = 10;

std::vector<Colour> colours(Source &source, const ColourTable &table) {
    const auto stored = mh4u::wiki::run_initialiser([&](std::uint32_t at) { return le32(source.code(at, 4), 0); }, table.code, table.end);
    std::vector<Colour> out;
    for (std::uint32_t i = 0; i < table.count; ++i) {
        const auto it = stored.find(table.address + 4 * i);
        if (it == stored.end()) throw std::runtime_error("the icon colours do not look as expected");
        const auto c = it->second; // bytes R, G, B, A
        out.push_back({static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c >> 16)});
    }
    return out;
}

} // namespace

std::optional<Image> icon_texture(Source &source, const char *archive, const char *name) {
    if (!source.input().encode_png) return std::nullopt;
    return mh4u::wiki::decode_texture(source.resource(archive, name, kTypeTexture));
}

std::vector<Colour> item_colours(Source &source) { return colours(source, kItemColours); }
std::vector<Colour> rarity_colours(Source &source) { return colours(source, kRarityColours); }

std::string Sheet::url(const Source &source) const {
    if (squares.empty() || !source.input().encode_png) return {};
    const auto count = static_cast<std::uint32_t>(squares.size()), width = columns * size, height = (count + columns - 1) / columns * size;
    std::vector<std::uint32_t> rgba(std::size_t{width} * height);
    for (std::uint32_t n = 0; n < count; ++n)
        for (std::uint32_t y = 0; y < size; ++y)
            std::copy_n(squares[n].rgba.begin() + std::size_t{y} * size, size,
                        rgba.begin() + std::size_t{n / columns * size + y} * width + n % columns * size);
    const auto png = source.input().encode_png(width, height, rgba);
    return png.empty() ? std::string{} : "data:image/png;base64," + base64(png);
}

std::optional<Image> icon(const Image &texture, std::uint32_t number, Colour colour) {
    const auto x = number % kIconsPerRow * kIconSize, y = number / kIconsPerRow * kIconSize;
    if (x + kIconSize > texture.width || y + kIconSize > texture.height) return std::nullopt;
    auto square = mh4u::wiki::crop(texture, x, y, kIconSize, kIconSize);
    for (auto &pixel : square.rgba) pixel = mh4u::wiki::tint(pixel, colour);
    return square;
}

} // namespace mhf::mh3u::wiki
