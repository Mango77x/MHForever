#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace mhf::ctr {

class CtrImage;

// A title's RomFS with the files of some folders over it, a later folder's over an earlier one's: those of the same path
// take the place of the title's, the rest are added. The file system's header and tables are built again in memory; the
// files stay where they are. The image is only read. `add` false: only what the image has is replaced, for a game's
// update, which holds a few files the game looks for before its own.
class RomFsLayer {
public:
    RomFsLayer(CtrImage& image, const std::vector<std::filesystem::path>& mods, bool add = true);

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t replaced() const noexcept { return replaced_; }
    [[nodiscard]] std::size_t added() const noexcept { return added_; }
    // Reads inside level 3, the part of a RomFS a title opens through fs. What lies between two files reads as zeros.
    [[nodiscard]] std::vector<std::uint8_t> read_bytes(std::uint64_t offset, std::size_t size);

private:
    struct Extent {
        std::uint64_t start{}; // in level 3
        std::uint64_t size{};
        std::uint64_t image_offset{};
        std::filesystem::path host; // empty for a file of the image
    };

    CtrImage& image_;
    std::vector<std::uint8_t> head_; // the header and the tables
    std::vector<Extent> extents_;    // by their start
    const Extent* open_{};           // the file read last
    std::ifstream in_;
    std::uint64_t size_{};
    std::size_t replaced_{};
    std::size_t added_{};
};

} // namespace mhf::ctr
