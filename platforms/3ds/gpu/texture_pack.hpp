#pragma once

// 3DS texture packs in Azahar's format (docs/15-mh4u-plan.md, M9): a folder of images named
// tex1_<width>x<height>_<hash>_<format>[_mip<n>].png (or .dds), anywhere below it, with an optional pack.json whose "options" say
// how its hashes were taken and whose "textures" maps other file names to hashes. A texture the title uploads is found
// by CityHash64 of its bytes in the console's memory (the pack's "use_new_hash"), so a pack made with Azahar works here
// unchanged. Images load on threads of their own: the title's texture shows until its replacement is ready. What each area needs is
// learnt while playing (host/texture_use.hpp) and loaded as soon as the title reads that area's files, so that it is on the GPU when
// the area is first drawn.
//
// The same naming is used to dump the title's textures, for making or checking a pack.

#include "host/texture_use.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mhf::ctr {

class TexturePack {
public:
    // A replacement's pixels, rows in OpenGL's order (the bottom first), as the GPU's own textures are decoded: RGBA, or
    // a DDS's first level as it is in the file (BC1, BC3, BC5 or BC7, `compressed` the OpenGL format), as Azahar takes it.
    struct Image {
        int width{};
        int height{};
        std::vector<std::uint8_t> rgba;
        std::uint32_t compressed{};
    };

    // Reads the folder's names (not its images). Returns null when it holds no image to use; `message` says why, or what
    // was found.
    static std::unique_ptr<TexturePack> open(const std::filesystem::path& folder, std::string& message);
    ~TexturePack();
    TexturePack(const TexturePack&) = delete;
    TexturePack& operator=(const TexturePack&) = delete;

    // Azahar's name for a texture: CityHash64 of its bytes as the console holds them (one level).
    static std::uint64_t hash(const std::uint8_t* data, std::size_t bytes);
    // Azahar's old name for it (packs whose pack.json says "use_new_hash": false, or has none): CityHash64 of its
    // pixels in OpenGL's row order, the colour formats (0 to 4) as their own bytes, the others as RGBA. `rgba` is the
    // texture decoded as the GPU decodes it (Pica::decode_texture).
    static std::uint64_t old_hash(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba);
    // Which of the two this pack's names are.
    [[nodiscard]] bool new_hash() const { return new_hash_; }

    [[nodiscard]] bool has(std::uint64_t hash) const { return files_.find(hash) != files_.end(); }
    // The replacement for `hash` once it has loaded; the first ask starts loading it. Null meanwhile, and for good when
    // its image cannot be read.
    std::shared_ptr<const Image> get(std::uint64_t hash);
    // Lets the image's pixels go once the GPU has its copy; asking again loads it again.
    void forget(std::uint64_t hash);
    // Learns which images each area needs, kept in `file` (empty: only while the game runs). From then on, on the thread that draws:
    // begin_list() at every list (`have`: the images already on the GPU for later), take_expected() for those that have loaded, and
    // drawn() for every texture with an image here, once for each visit().
    void learn(const std::filesystem::path& file);
    void begin_list(const std::function<bool(std::uint64_t)>& have);
    std::shared_ptr<const Image> take_expected(std::uint64_t& hash);
    void drawn(std::uint64_t hash);
    [[nodiscard]] std::uint64_t visit() const { return use_ ? use_->visit() : 0; }
    [[nodiscard]] bool skip_mipmap() const { return skip_mipmap_; }
    [[nodiscard]] std::size_t size() const { return files_.size(); }

private:
    TexturePack() = default;
    void work();
    void start();

    std::filesystem::path folder_;
    std::unordered_map<std::uint64_t, std::filesystem::path> files_;
    bool new_hash_{true};
    bool flip_{true};
    bool skip_mipmap_{};

    enum class State { Waiting, Ready, Failed };
    struct Entry {
        State state{State::Waiting};
        std::shared_ptr<const Image> image;
        bool expected{}; // asked for before anything is drawn with it
    };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::unordered_map<std::uint64_t, Entry> entries_;
    std::deque<std::uint64_t> queue_, later_; // what is drawn goes first
    bool stopping_{};
    std::vector<std::thread> workers_;
    std::unique_ptr<host::TextureUse> use_;
    std::deque<std::uint64_t> expected_; // loaded for later, the oldest first
};

// Writes the textures a title uploads as PNG files named as Azahar names them, each once.
class TextureDump {
public:
    // `old_hash` names them by Azahar's old hashes (and says so in the pack.json it writes).
    explicit TextureDump(std::filesystem::path folder, bool old_hash = false);
    [[nodiscard]] bool old_hash() const { return old_hash_; }
    // `rgba` in OpenGL's order (the bottom row first), as decoded.
    void write(std::uint64_t hash, std::uint32_t width, std::uint32_t height, std::uint32_t format, std::uint32_t level, const std::uint8_t* rgba);

private:
    std::filesystem::path folder_;
    bool old_hash_{};
    std::unordered_map<std::uint64_t, bool> written_;
};

} // namespace mhf::ctr
