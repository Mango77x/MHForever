#pragma once

// A game's DATA.BIN with files of the player's in place of some of its own (mods). The container on the disc image is
// never written: this answers reads as if it had been built again with the new files.
//
// A file that fits in the blocks the original had takes its place. A longer one goes after the end of the disc image,
// with the neighbours whose size the game works out from where the next file starts: the (id, size) pairs of the header
// only cover files that end inside a block. Every other file stays where it was, so reads of it are untouched.

#include "data_bin.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mhf::mhfu {

class ModdedArchive {
public:
    // Opens the archive of `size` bytes behind `reader`. `end` is the first byte, from the start of the archive, that
    // nothing on the disc image uses: longer files go from there on. Files that cannot be replaced (unknown ids,
    // unreadable files, a code overlay by something that is not the same one) are left as they are, with a line in `problems` each. std::nullopt when
    // the archive cannot be read or nothing in it changes.
    static std::optional<ModdedArchive> open(DataBin::Reader reader, std::uint64_t size, std::uint64_t end,
                                             const std::vector<SubstitutionTable>& candidates,
                                             const std::map<std::uint32_t, std::filesystem::path>& files,
                                             std::vector<std::string>& problems);

    // The archive's size in bytes, with the files that went after its end.
    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t replaced() const noexcept { return replaced_; }

    // The code overlays among the replaced files, as the game had them.
    struct ReplacedOverlay {
        OverlayHeader header;
        std::vector<std::uint8_t> original;
    };
    [[nodiscard]] const std::vector<ReplacedOverlay>& overlays() const noexcept { return overlays_; }

    // Bytes as the game expects them: scrambled when the original archive is.
    [[nodiscard]] std::vector<std::uint8_t> read(std::uint64_t offset, std::size_t size);

private:
    // A file that is new, that moved, or both.
    struct Region {
        std::uint32_t id{};
        std::uint32_t first_block{}; // where the game finds it now
        std::uint32_t blocks{};
        std::filesystem::path file; // the player's; empty when the original only moved
        std::uint64_t file_size{};
        std::optional<bool> plain; // stored unscrambled inside a scrambled archive (movies); looked up when first read
    };

    ModdedArchive(DataBin archive, DataBin::Reader reader, std::uint64_t original_size)
        : archive_(std::move(archive)), reader_(std::move(reader)), original_size_(original_size) {}

    void read_region(Region& region, std::uint64_t offset, std::span<std::uint8_t> out);
    // True when `file` can take the place of file `id`: a code overlay only by another version of itself.
    [[nodiscard]] bool takes_overlay(std::uint32_t id, const std::filesystem::path& file);
    [[nodiscard]] bool stored_plain(std::uint32_t id) const;

    DataBin archive_;
    DataBin::Reader reader_;
    std::uint64_t original_size_{};
    std::uint64_t size_{};
    std::size_t replaced_{};
    std::vector<std::uint8_t> header_;
    std::vector<Region> regions_; // by first_block
    std::vector<ReplacedOverlay> overlays_;
};

} // namespace mhf::mhfu
