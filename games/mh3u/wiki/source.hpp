#pragma once

#include "../../mh4u/wiki/source.hpp"

#include <utility>

namespace mhf::mh3u::wiki {

using mh4u::wiki::Bytes;
using mh4u::wiki::Input;
using mh4u::wiki::le16;
using mh4u::wiki::le32;
using mh4u::wiki::kCodeBase;
using mh4u::wiki::base64;
std::string clean_text(std::string_view text);

inline constexpr std::uint32_t kTypeText = 0x242bb29a, kTypeTexture = 0x241f5deb, kTypeEnemyStatus = 0x4dee8265;

// One resource of an archive (.arc, "ARC\0" version 0x10): 80-byte entries from offset 12.
using mh4u::wiki::ArchiveEntry;
std::vector<ArchiveEntry> list_archive(std::span<const std::uint8_t> archive); // throws std::runtime_error when damaged

// The messages of a text resource ("GMD\0"), UTF-8, by the index the game uses (the same in every language). Throws std::runtime_error when damaged.
std::vector<std::string> parse_text(std::span<const std::uint8_t> file);

// The cartridge, with what was read from it kept.
class Source {
public:
    struct Language {
        std::string code;   // "en"
        std::string folder; // "eng": suffix of localized archives and text resources
    };
    explicit Source(Input input, std::vector<Language> languages = {
        {"en", "eng"}, {"fr", "fre"}, {"de", "ger"}, {"es", "spa"}, {"it", "ita"}});

    [[nodiscard]] const Input &input() const { return input_; }
    [[nodiscard]] const std::vector<Language> &languages() const { return languages_; }

    // `size` bytes of the executable at a guest address. Throws std::runtime_error outside it.
    [[nodiscard]] std::span<const std::uint8_t> code(std::uint32_t address, std::size_t size) const;

    [[nodiscard]] const std::vector<ArchiveEntry> &archive(const std::string &path); // empty when there is none
    void forget(const std::string &path) { archives_.erase(path); } // the monsters' archives are 150 MB together
    // A resource, inflated; empty when the archive does not have it.
    [[nodiscard]] Bytes resource(const std::string &path, std::string_view name, std::uint32_t type);

    // text("/arc/ID/msg/ID_equipmsg_08", "GUI\\font\\Helm") looks up _eng.arc :: _eng, etc.
    // An archive ending in .arc is used literally across languages.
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
    std::map<std::pair<std::string, std::string>, Text> texts_;
};

} // namespace mhf::mh3u::wiki
