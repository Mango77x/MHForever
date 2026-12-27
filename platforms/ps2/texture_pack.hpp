// Texture packs in PCSX2's format (tools/texture_names.hpp) for the runtime's renderer, and writing the game's textures out with
// their names, for making one.

#pragma once

#include "runtime/gs/gs_texture_pack.h"
#include "texture_names.hpp"

#include <filesystem>
#include <memory>

namespace mhf::ps2 {

struct TexturePackOptions {
    std::filesystem::path folder;
    std::filesystem::path dump; // where the game's textures are written, each once
    bool mipmaps = false;       // levels made for images that ship none: softer far away, without shimmer
    int anisotropy = 16;
};
// Null when there is nothing to do.
std::unique_ptr<GSTexturePack> open_texture_pack(const TexturePackOptions& options);

// PCSX2's name for a texture as a primitive uses it. `levels`: with the mip levels its registers have, as PCSX2 names one that is
// drawn small enough to need them.
TextureName texture_name(const GSDrawState& state, const std::uint8_t* vram, const std::uint32_t* palette, bool levels);

} // namespace mhf::ps2
