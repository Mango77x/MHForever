// Which of a texture pack's images are needed after the game loads something, learnt while playing, so that they are on the GPU
// before the picture that needs them.
//
// A pack is looked up by the bytes of the game's textures, so an image is only known to be needed when something is drawn with it:
// after a loading screen that was dozens at once, seen as the game's own for up to a second. But the game reads the same places of
// its disc every time it loads the same area. What was drawn after each place was read is remembered (in a file, for the next
// time the game is played), and asked for as soon as that place is read again, while the loading screen is still up.

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mhf::host {

class TextureUse {
public:
    using Time = std::chrono::steady_clock::time_point;

    // `file` keeps what is learnt (empty: only while the game runs); `pack` says which pack it is about: another one's is not used.
    TextureUse(std::filesystem::path file, std::string pack);

    // The game began to read its disc at this sector. Returns the images that followed at least half of the times.
    std::vector<std::string> reading(std::uint32_t sector, Time now);
    // An image was drawn. Once a visit is enough: visit() changes with each.
    void drawn(const std::string &image);
    [[nodiscard]] std::uint64_t visit() const { return visit_; }
    // At every flip: a visit ends some seconds after its last read, and is learnt from then.
    void tick(Time now);

private:
    struct Place {
        unsigned visits = 0;
        std::unordered_map<std::uint32_t, unsigned> images; // by its number in names_, how many of the visits drew it
    };
    void learn();
    void count(const std::vector<std::uint32_t> &read, const std::vector<std::uint32_t> &drawn);
    void load();

    std::filesystem::path file_;
    std::string pack_;
    std::vector<std::string> names_;
    std::size_t names_written_ = 0;
    std::unordered_map<std::string, std::uint32_t> numbers_;
    std::unordered_map<std::uint32_t, Place> places_;
    // The visit under way.
    bool open_ = false;
    std::uint64_t visit_ = 0;
    Time began_{}, last_read_{};
    std::vector<std::uint32_t> read_;
    std::unordered_set<std::uint32_t> drawn_;
};

} // namespace mhf::host
