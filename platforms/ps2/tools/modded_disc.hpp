#pragma once

// A PlayStation 2 disc image with files of the player's in place of some of its own (mods). The image is never written:
// this answers reads as if the disc had been made again with the new files.
//
// A file is named by its path on the disc, and one inside an AFS archive (CRI's, which most games of the console pack
// their files in) by its number there: "DATA.BIN/0/123" is file 123 of the archive that is file 0 of DATA.BIN. Archives
// may be inside each other.
//
// Inside an archive the files that follow one of another size move, as in an archive made again: CRI's library keeps only
// the sizes and adds them up. A file of the disc itself that no longer fits in its place goes after the disc's end.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::ps2 {

// Bytes made of pieces of others: of the disc, of the player's files, of memory.
class Layout {
public:
    using Reader = std::function<bool(std::uint64_t offset, void* out, std::size_t size)>;
    using Source = std::shared_ptr<const Reader>;

    Layout() = default;
    Layout(Source source, std::uint64_t offset, std::uint64_t size);
    static Layout bytes(std::vector<std::uint8_t> data);

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    [[nodiscard]] bool read(std::uint64_t offset, void* out, std::size_t size) const;
    [[nodiscard]] Layout part(std::uint64_t offset, std::uint64_t size) const;
    // Puts `with` over the bytes from `offset` on; it must end within the layout.
    void put(std::uint64_t offset, const Layout& with);
    // Adds zeros up to `size`.
    void grow(std::uint64_t size);
    void append(const Layout& more);

private:
    struct Piece {
        std::uint64_t at{}; // where it goes
        std::uint64_t size{};
        Source source; // null: zeros
        std::uint64_t offset{};
    };
    std::vector<Piece> pieces_; // by `at`, one after another
    std::uint64_t size_{};
};

class ModdedDisc {
public:
    struct Entry {
        std::uint64_t sector{};
        std::uint64_t size{};
    };
    // Where a file is on the disc, by its path in lower case with '/' between folders; nothing when it has no such file.
    using Find = std::function<std::optional<Entry>(const std::string& path)>;

    // Files that cannot be replaced (not on the disc, unreadable) are left as they are, with a line in `problems` each.
    // std::nullopt when nothing changes.
    static std::optional<ModdedDisc> open(Layout::Reader disc, std::uint64_t size, const Find& find,
                                          const std::map<std::string, std::filesystem::path>& files, std::vector<std::string>& problems);

    [[nodiscard]] std::uint64_t size() const noexcept { return disc_.size(); }
    [[nodiscard]] bool read(std::uint64_t offset, void* out, std::size_t size) const { return disc_.read(offset, out, size); }
    [[nodiscard]] std::size_t replaced() const noexcept { return replaced_; }
    // The files of the disc that moved or have another size, by the path find() takes.
    [[nodiscard]] const std::map<std::string, Entry>& entries() const noexcept { return entries_; }

private:
    Layout disc_;
    std::map<std::string, Entry> entries_;
    std::size_t replaced_{};
};

// Whether the disc has that file, inside archives too. `path` as disc_file_name() gives it.
[[nodiscard]] bool disc_has(const Layout::Reader& disc, const ModdedDisc::Find& find, const std::string& path);

// The files of a mod, from a folder laid out as the disc: "DATA.BIN/0/123.tm2" is what takes the place of
// "data.bin/0/123". Inside an archive (.BIN, .AFS) the file's extension is the author's own.
[[nodiscard]] std::map<std::string, std::filesystem::path> files_for_disc(const std::filesystem::path& folder);

// "DATA.BIN/0/00123" -> "data.bin/0/123"; empty when it is not such a path.
[[nodiscard]] std::string disc_file_name(std::string_view text);

} // namespace mhf::ps2
