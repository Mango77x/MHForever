#include "texture_pack.hpp"

#include "base/dds.hpp"
#include "gs/gs_pages.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "texture_images.hpp"

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mhf::ps2 {

namespace {

namespace textures = mhf::psp::textures;

// Of a texture along one axis, the texels CLAMP lets it use, as PCSX2 decides it: none when it is all of them.
struct Part {
    std::uint32_t from = 0, size = 0;
};
Part part_of(std::uint32_t mode, std::uint32_t low, std::uint32_t high, std::uint32_t whole) {
    if (mode == 2 && high >= low) { // held between the two
        const std::uint32_t size = high - low + 1;
        if (size < whole || high >= whole) return {low, size};
    } else if (mode == 3 && low != 0) { // repeated: `low` is a mask, `high` what is added
        const std::uint32_t size = (low | high) - high + 1;
        if (size < whole || (high != 0 && size <= whole)) return {high, size};
    }
    return {};
}

struct Level {
    std::uint32_t base, width64, format; // where it is, its row in 64 texels, and its format
    std::uint32_t width, height;
    Part x, y;
};

using Read = std::uint32_t (*)(std::uint8_t*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
Read read_of(std::uint32_t format) {
    switch (format) {
    case GS_PSM_CT32: return GSMem::ReadCT32;
    case GS_PSM_CT24: return GSMem::ReadCT24;
    case GS_PSM_CT16: return GSMem::ReadCT16;
    case GS_PSM_CT16S: return GSMem::ReadCT16S;
    case GS_PSM_T8: return GSMem::ReadP8;
    case GS_PSM_T4: return GSMem::ReadP4;
    case GS_PSM_T8H: return GSMem::ReadP8H;
    case GS_PSM_T4HL: return GSMem::ReadP4HL;
    case GS_PSM_T4HH: return GSMem::ReadP4HH;
    default: return nullptr; // depth is not replaced
    }
}
bool indexed(std::uint32_t format) { return format == GS_PSM_T8 || format == GS_PSM_T4 || format == GS_PSM_T8H || format == GS_PSM_T4HL || format == GS_PSM_T4HH; }

std::uint32_t rgba(std::uint32_t raw, std::uint32_t format, const GSTexaReg& texa) {
    if (format == GS_PSM_CT24) {
        raw &= 0xFFFFFFu;
        return raw | (texa.aem && raw == 0 ? 0u : static_cast<std::uint32_t>(texa.ta0) << 24);
    }
    if (format == GS_PSM_CT16 || format == GS_PSM_CT16S) {
        const std::uint32_t color = (raw & 0x1Fu) << 3 | (raw & 0x3E0u) << 6 | (raw & 0x7C00u) << 9;
        return color | ((raw & 0x8000u) != 0 ? static_cast<std::uint32_t>(texa.ta1) : texa.aem && raw == 0 ? 0u : static_cast<std::uint32_t>(texa.ta0)) << 24;
    }
    return raw;
}

// What PCSX2 hashes of a level: its blocks as they are in memory when it is made of whole ones, else its texels.
void hash_level(XXH3_state_t& hash, const Level& level, const GSTexaReg& texa, const std::uint8_t* vram, std::vector<std::uint8_t>& row) {
    const ps2_pages::Layout l = ps2_pages::layoutOf(level.format);
    const std::uint32_t width = level.x.size != 0 ? level.x.size : level.width, height = level.y.size != 0 ? level.y.size : level.height;
    const bool whole_words = level.format == GS_PSM_CT32 || level.format == GS_PSM_T8 || level.format == GS_PSM_T4;
    if (width >= l.blockW && height >= l.blockH && whole_words && level.x.size == 0 && level.y.from == 0) {
        const std::uint32_t stride = std::max(1u, std::max(level.width64, 1u) * 64u / l.pageW);
        for (std::uint32_t y = 0; y < height; y += l.blockH) {
            for (std::uint32_t x = 0; x < width; x += l.blockW) {
                const std::uint32_t in_page = l.blocks[(y % l.pageH) / l.blockH * l.across + (x % l.pageW) / l.blockW];
                const std::uint32_t block = (level.base + ((y / l.pageH) * stride + x / l.pageW) * 32u + in_page) & 0x3FFFu;
                XXH3_64bits_update(&hash, vram + static_cast<std::size_t>(block) * 256u, 256);
            }
        }
        return;
    }
    const Read read = read_of(level.format);
    const bool indices = indexed(level.format);
    auto* memory = const_cast<std::uint8_t*>(vram); // reading takes it as the writes do
    // The rows start where the block does; for colours PCSX2 then skips a byte, not a texel, for each one before the first.
    const std::uint32_t skipped = level.x.from % l.blockW, start = level.x.from - skipped;
    const std::size_t texel = indices ? 1 : 4;
    row.resize(static_cast<std::size_t>(width + skipped) * texel);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width + skipped; ++x) {
            const std::uint32_t raw = read(memory, level.base, std::max(level.width64, 1u), start + x, level.y.from + y);
            if (indices) {
                row[x] = static_cast<std::uint8_t>(raw);
            } else {
                const std::uint32_t color = rgba(raw, level.format, texa);
                std::memcpy(row.data() + static_cast<std::size_t>(x) * 4, &color, 4);
            }
        }
        XXH3_64bits_update(&hash, row.data() + skipped, width * texel);
    }
}

bool decode(const std::vector<std::filesystem::path>& files, textures::Image& image, std::string& error, bool astc) {
    if (files.empty() || (files.front().extension() != ".dds" && files.front().extension() != ".DDS")) return textures::decode_levels(files, image, error, astc);
    std::ifstream in(files.front(), std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    DdsImage dds;
    if (!read_dds(bytes, dds)) {
        error = "an image that cannot be read: " + files.front().filename().string();
        return false;
    }
    image.width = dds.width;
    image.height = dds.height;
    image.compressed = dds.compressed;
    image.levels = std::move(dds.levels);
    return true;
}

unsigned loading_threads() { return std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 3u); }

class TexturePack final : public GSTexturePack {
public:
    TexturePack(const TexturePackOptions& options, TextureFiles files) : options_(options), loader_(loading_threads(), 512u << 20, decode) {
        for (auto& [name, path] : files.images) {
            const std::uint64_t id = images_.size() + 1;
            ids_.emplace(name, id);
            images_.push_back(std::move(path));
        }
    }

    Found Find(const GSDrawState& state, std::uint8_t* vram, const std::uint32_t* palette) override {
        const std::uint32_t format = state.context.tex0.psm;
        if (read_of(format) == nullptr || (indexed(format) && palette == nullptr)) return {};
        const TextureName name = texture_name(state, vram, palette, false);
        if (!options_.dump.empty()) dump(name, state, vram, palette);
        auto found = ids_.find(name);
        if (found == ids_.end() && (state.context.tex1 >> 6 & 7u) >= 2 && (state.context.tex1 >> 2 & 7u) != 0) found = ids_.find(texture_name(state, vram, palette, true));
        if (found == ids_.end()) return {};
        const std::uint64_t clamp = state.context.clamp;
        const Part x = part_of(clamp & 3u, clamp >> 4 & 0x3FFu, clamp >> 14 & 0x3FFu, state.textureWidth), y = part_of(clamp >> 2 & 3u, clamp >> 24 & 0x3FFu, clamp >> 34 & 0x3FFu, state.textureHeight);
        return {found->second, x.from, y.from, x.size != 0 ? x.size : state.textureWidth, y.size != 0 ? y.size : state.textureHeight};
    }

    std::shared_ptr<const GSPackImage> Get(std::uint64_t image, bool& failed) override {
        std::shared_ptr<const textures::Image> loaded;
        const textures::Loader::State state = loader_.get(std::to_string(image), {images_[image - 1]}, loaded);
        failed = state == textures::Loader::State::Failed;
        if (state != textures::Loader::State::Ready || !loaded) return nullptr;
        auto out = std::make_shared<GSPackImage>();
        out->width = loaded->width;
        out->height = loaded->height;
        out->compressed = loaded->compressed;
        out->levels = loaded->levels;
        if (++used_ <= 3 || used_ % 200 == 0) std::fprintf(stderr, "[textures] %llu images of the pack drawn with\n", static_cast<unsigned long long>(used_));
        return out;
    }
    void Forget(std::uint64_t image) override { loader_.forget(std::to_string(image)); }
    bool MakeLevels() const override { return options_.mipmaps; }
    int Anisotropy() const override { return options_.anisotropy; }

private:
    void dump(const TextureName& name, const GSDrawState& state, std::uint8_t* vram, const std::uint32_t* palette) {
        if (!dumped_.insert(name).second) return;
        const std::filesystem::path file = options_.dump / (name.text() + ".png");
        std::error_code ignored;
        if (std::filesystem::exists(file, ignored)) return;
        const std::uint64_t clamp = state.context.clamp;
        const Part px = part_of(clamp & 3u, clamp >> 4 & 0x3FFu, clamp >> 14 & 0x3FFu, state.textureWidth), py = part_of(clamp >> 2 & 3u, clamp >> 24 & 0x3FFu, clamp >> 34 & 0x3FFu, state.textureHeight);
        const std::uint32_t width = px.size != 0 ? px.size : state.textureWidth, height = py.size != 0 ? py.size : state.textureHeight;
        const GSTex0Reg& tex = state.context.tex0;
        const Read read = read_of(tex.psm);
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint32_t raw = read(vram, tex.tbp0, std::max<std::uint32_t>(tex.tbw, 1u), px.from + x, py.from + y);
                pixels[static_cast<std::size_t>(y) * width + x] = indexed(tex.psm) ? palette[raw & 0xFFu] : rgba(raw, tex.psm, state.texa);
            }
        }
        textures::write_png(file, width, height, pixels.data());
    }

    TexturePackOptions options_;
    std::unordered_map<TextureName, std::uint64_t, TextureNameHash> ids_; // from 1, the image's place in the list
    std::vector<std::filesystem::path> images_;
    std::unordered_set<TextureName, TextureNameHash> dumped_;
    std::uint64_t used_ = 0;
    textures::Loader loader_;
};

} // namespace

TextureName texture_name(const GSDrawState& state, const std::uint8_t* vram, const std::uint32_t* palette, bool levels) {
    const GSContext& c = state.context;
    const std::uint32_t format = c.tex0.psm;
    TextureName out;
    Level level{c.tex0.tbp0, c.tex0.tbw, format, state.textureWidth, state.textureHeight, {}, {}};
    level.x = part_of(c.clamp & 3u, c.clamp >> 4 & 0x3FFu, c.clamp >> 14 & 0x3FFu, level.width);
    level.y = part_of(c.clamp >> 2 & 3u, c.clamp >> 24 & 0x3FFu, c.clamp >> 34 & 0x3FFu, level.height);
    out.region_width = level.x.size;
    out.region_height = level.y.size;
    out.bits = format | static_cast<std::uint32_t>(c.tex0.tw & 15u) << 6 | static_cast<std::uint32_t>(c.tex0.th & 15u) << 10;
    if (format == GS_PSM_CT24 || format == GS_PSM_CT16 || format == GS_PSM_CT16S) {
        out.bits |= static_cast<std::uint32_t>(state.texa.ta0) << 15 | (state.texa.aem ? 1u << 23 : 0u) | static_cast<std::uint32_t>(state.texa.ta1) << 24;
    }
    if (indexed(format)) out.palette = XXH3_64bits(palette, format == GS_PSM_T8 || format == GS_PSM_T8H ? 1024 : 64);

    XXH3_state_t hash;
    XXH3_64bits_reset(&hash);
    std::vector<std::uint8_t> row;
    hash_level(hash, level, state.texa, vram, row);
    if (levels) {
        const std::uint32_t count = std::min<std::uint32_t>(c.tex1 >> 2 & 7u, 6u);
        for (std::uint32_t i = 1; i <= count; ++i) {
            const std::uint64_t at = (i <= 3 ? c.miptbp1 : c.miptbp2) >> ((i - 1) % 3 * 20);
            Level next = level;
            next.base = at & 0x3FFFu;
            next.width64 = at >> 14 & 0x3Fu;
            next.width = std::max(level.width >> i, 1u);
            next.height = std::max(level.height >> i, 1u);
            if (level.x.size != 0) next.x = {level.x.from >> i, std::max(level.x.size >> i, 1u)};
            if (level.y.size != 0) next.y = {level.y.from >> i, std::max(level.y.size >> i, 1u)};
            hash_level(hash, next, state.texa, vram, row);
        }
    }
    out.texture = XXH3_64bits_digest(&hash);
    return out;
}

std::unique_ptr<GSTexturePack> open_texture_pack(const TexturePackOptions& options) {
    if (options.folder.empty() && options.dump.empty()) return nullptr;
    TextureFiles files;
    if (!options.folder.empty()) {
        files = find_textures(options.folder);
        std::fprintf(stderr, "[textures] %zu images in the pack\n", files.images.size());
    }
    if (!options.dump.empty()) {
        std::error_code ignored;
        std::filesystem::create_directories(options.dump, ignored);
    }
    if (files.images.empty() && options.dump.empty()) return nullptr;
    return std::make_unique<TexturePack>(options, std::move(files));
}

} // namespace mhf::ps2
