#pragma once

// What the 4 Ultimate wiki reads from (docs/17-wiki.md): the player's own cartridge, through functions its host gives.
// Nothing from the game is stored in the repository: this module only knows where the tables are and how they are laid out.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::mh4u::wiki {

using Bytes = std::vector<std::uint8_t>;

inline std::uint16_t le16(std::span<const std::uint8_t> b, std::size_t o) {
    return static_cast<std::uint16_t>(b[o] | b[o + 1] << 8);
}
inline std::uint32_t le32(std::span<const std::uint8_t> b, std::size_t o) {
    return static_cast<std::uint32_t>(b[o] | b[o + 1] << 8 | b[o + 2] << 16) | static_cast<std::uint32_t>(b[o + 3]) << 24;
}

struct Input {
    // The executable, decompressed, as loaded at kCodeBase.
    std::span<const std::uint8_t> code;
    // A RomFS file by its path ("/eng/data/core_common.arc"); empty when there is none.
    std::function<Bytes(const std::string &path)> file;
    // Inflates a zlib stream to `size` bytes; empty when it is damaged.
    std::function<Bytes(std::span<const std::uint8_t> data, std::size_t size)> inflate;
    // Encodes RGBA8 pixels (bytes R, G, B, A) as a PNG; without it the file has no icons.
    std::function<Bytes(std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba)> encode_png;
    std::string disc_id; // "CTR-P-BFGP"
};

inline constexpr std::uint32_t kCodeBase = 0x00100000;

// The types of the resources in the archives (a hash of the engine's class name).
inline constexpr std::uint32_t kTypeText = 0x62440501, kTypeTexture = 0x241f5deb, kTypeQuest = 0x1bbfd18e,
                               kTypeEnemyData = 0x0a0e48d4, kTypeEnemyTune = 0x3d8bbbac;

// One resource of an archive (.arc, "ARC\0" version 0x13): 80-byte entries from offset 12.
struct ArchiveEntry {
    std::string name; // "eng\\msg\\itemName_eng"
    std::uint32_t type{}, packed{}, size{}, offset{};
};
std::vector<ArchiveEntry> list_archive(std::span<const std::uint8_t> archive); // throws std::runtime_error when damaged

// The messages of a text resource ("lmd\0"), UTF-8, by the index the game uses (the same in every language). Throws std::runtime_error when damaged.
std::vector<std::string> parse_text(std::span<const std::uint8_t> file);

// The cartridge, with what was read from it kept.
class Source {
public:
    struct Language {
        std::string code;   // "en"
        std::string folder; // "eng": the RomFS folder and the suffix of the text resources
        bool only = false;  // a release of one language (4G) has no folder for it, only the suffix
    };
    Source(Input input, std::vector<Language> languages); // the first language is the reference

    [[nodiscard]] const Input &input() const { return input_; }
    [[nodiscard]] const std::vector<Language> &languages() const { return languages_; }
    // A language's archive ("/eng/data/core_common.arc"), the name of a resource in it ("eng\\lyt\\..."), and an archive
    // that all the languages share ("/loc/data/quest00.arc"). In a release of one language: "/data/..." and "lyt\\...".
    [[nodiscard]] static std::string archive_path(const Language &language, const std::string &archive);
    [[nodiscard]] static std::string resource_name(const Language &language, const std::string &name);
    [[nodiscard]] std::string shared_path(const std::string &archive) const;
    // A texture of the reference language, as an archive entry holds it.
    [[nodiscard]] Bytes texture(const std::string &archive, const std::string &name);

    // `size` bytes of the executable at a guest address. Throws std::runtime_error outside it.
    [[nodiscard]] std::span<const std::uint8_t> code(std::uint32_t address, std::size_t size) const;

    [[nodiscard]] const std::vector<ArchiveEntry> &archive(const std::string &path); // empty when there is none
    // A resource, inflated; empty when the archive does not have it.
    [[nodiscard]] Bytes resource(const std::string &path, std::string_view name, std::uint32_t type);

    // A text table in every language, by language code: text("core_common", "msg\\itemName") reads
    // "/eng/data/core_common.arc" :: "eng\\msg\\itemName_eng" and so on. A language without it is left out.
    using Text = std::map<std::string, std::vector<std::string>>;
    [[nodiscard]] const Text &text(const std::string &archive, const std::string &table);
    // String `index` of a table, by language code, cleaned (clean_text); languages where it is missing are left out.
    [[nodiscard]] std::map<std::string, std::string> string(const std::string &archive, const std::string &table,
                                                            std::size_t index);

private:
    struct Archive {
        Bytes bytes;
        std::vector<ArchiveEntry> entries;
    };
    const Archive &open(const std::string &path);
    Input input_;
    std::vector<Language> languages_;
    std::map<std::string, Archive> archives_;
    std::map<std::string, Text> texts_;
};

// Removes the game's markup and trailing spaces; keeps line breaks (the launcher joins the lines).
std::string clean_text(std::string_view text);

std::string base64(std::span<const std::uint8_t> bytes);

} // namespace mhf::mh4u::wiki
