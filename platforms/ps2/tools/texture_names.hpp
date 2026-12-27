// Texture packs in PCSX2's format: a folder of images, each named by the texture it stands in for.
//
//   <texture>[-<palette>][-r<width>x<height>]-<bits>.png (or .dds), all but the sizes in hexadecimal
//
// <texture> and <palette> are XXH3 of what is in the console's memory, <bits> the texture's format and size as its registers have
// them. The images may be in any folder under it; PCSX2 keeps them in <serial>/replacements. Written from PCSX2's source, whose
// names these are (pcsx2/GS/Renderers/HW/GSTextureReplacements.cpp and GSTextureCache.cpp); ps2/texture_pack.hpp makes the names
// of the game's textures and draws with the images.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mhf::ps2 {

struct TextureName {
    std::uint64_t texture = 0;
    std::uint64_t palette = 0;                          // 0 without one
    std::uint32_t region_width = 0, region_height = 0;  // when only a part of the texture is used
    std::uint32_t bits = 0; // format (6 bits), width and height as powers of two (4 each), 1 unused, TEXA's first alpha (8), its AEM (1) and second alpha (8)

    bool operator==(const TextureName&) const = default;
    [[nodiscard]] std::uint32_t format() const { return bits & 0x3Fu; }
    [[nodiscard]] std::string text() const; // without an extension
    // What a file's name says; nothing when it is not a texture's, or a mip level's (they are made from the first).
    static std::optional<TextureName> read(std::string_view file);
};
struct TextureNameHash {
    std::size_t operator()(const TextureName& n) const {
        return static_cast<std::size_t>(n.texture ^ n.palette * 0x9E3779B97F4A7C15ull ^ (static_cast<std::uint64_t>(n.region_width) << 32 | n.region_height) ^ n.bits);
    }
};

struct TextureFiles {
    std::unordered_map<TextureName, std::filesystem::path, TextureNameHash> images;
    std::uintmax_t bytes = 0;
};
// The images of a pack, from its folder or any above it. A folder named "dumps" is left out: PCSX2 writes the game's own there.
TextureFiles find_textures(const std::filesystem::path& folder);
// The same for a list of paths with '/' (a folder that cannot be read by path): whether this one is an image of a pack.
bool is_texture_file(std::string_view path);

} // namespace mhf::ps2
