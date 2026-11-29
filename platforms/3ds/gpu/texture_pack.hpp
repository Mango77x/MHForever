#pragma once

// 3DS texture packs in Azahar's format (docs/15-mh4u-plan.md, M9): a folder of images named
// tex1_<width>x<height>_<hash>_<format>[_mip<n>].png, anywhere below it, with an optional pack.json whose "options" say
// how its hashes were taken and whose "textures" maps other file names to hashes. A texture the title uploads is found
// by CityHash64 of its bytes in the console's memory (the pack's "use_new_hash"), so a pack made with Azahar works here
// unchanged. Images load on a thread of their own: the title's texture shows until its replacement is ready.
//
// The same naming is used to dump the title's textures, for making or checking a pack.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mhf::ctr {

class TexturePack {
public:
    // A replacement's pixels, RGBA, rows in OpenGL's order (the bottom first), as the GPU's own textures are decoded.
    struct Image {
        int width{};
        int height{};
        std::vector<std::uint8_t> rgba;
    };

    // Reads the folder's names (not its images). Returns null when it holds no image to use; `message` says why, or what
    // was found.
    static std::unique_ptr<TexturePack> open(const std::filesystem::path& folder, std::string& message);
    ~TexturePack();
    TexturePack(const TexturePack&) = delete;
    TexturePack& operator=(const TexturePack&) = delete;

    // Azahar's name for a texture: CityHash64 of its bytes as the console holds them (one level).
    static std::uint64_t hash(const std::uint8_t* data, std::size_t bytes);

    [[nodiscard]] bool has(std::uint64_t hash) const { return files_.find(hash) != files_.end(); }
    // The replacement for `hash` once it has loaded; the first ask starts loading it. Null meanwhile, and for good when
    // its image cannot be read.
    std::shared_ptr<const Image> get(std::uint64_t hash);
    [[nodiscard]] bool skip_mipmap() const { return skip_mipmap_; }
    [[nodiscard]] std::size_t size() const { return files_.size(); }

private:
    TexturePack() = default;
    void work();

    std::unordered_map<std::uint64_t, std::filesystem::path> files_;
    bool flip_{true};
    bool skip_mipmap_{};

    enum class State { Waiting, Ready, Failed };
    struct Entry {
        State state{State::Waiting};
        std::shared_ptr<const Image> image;
    };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::unordered_map<std::uint64_t, Entry> entries_;
    std::deque<std::uint64_t> queue_;
    bool stopping_{};
    std::thread worker_;
};

// Writes the textures a title uploads as PNG files named as Azahar names them, each once.
class TextureDump {
public:
    explicit TextureDump(std::filesystem::path folder);
    // `rgba` in OpenGL's order (the bottom row first), as decoded.
    void write(std::uint64_t hash, std::uint32_t width, std::uint32_t height, std::uint32_t format, std::uint32_t level, const std::uint8_t* rgba);

private:
    std::filesystem::path folder_;
    std::unordered_map<std::uint64_t, bool> written_;
};

} // namespace mhf::ctr
