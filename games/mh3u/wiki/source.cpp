#include "source.hpp"

#include <stdexcept>

namespace mhf::mh3u::wiki {

std::vector<ArchiveEntry> list_archive(std::span<const std::uint8_t> archive) {
    // Same directory and size flags as MH4U. Its reader checks magic and bounds, not version.
    if (archive.size() < 12 || le16(archive, 4) != 0x10) throw std::runtime_error("not a 3 Ultimate archive");
    return mh4u::wiki::list_archive(archive);
}

std::vector<std::string> parse_text(std::span<const std::uint8_t> file) {
    constexpr std::size_t kHeader = 32;
    if (file.size() < kHeader || le32(file, 0) != 0x00444d47 || le32(file, 4) != 0x00010201)
        throw std::runtime_error("not a 3 Ultimate GMD");
    // The label directory is variable length. The UTF-8 pool occupies the last `size` bytes.
    const std::size_t count = le32(file, 16), size = le32(file, 24);
    if (size > file.size() - kHeader || count > size) throw std::runtime_error("invalid GMD text size");
    std::string_view pool(reinterpret_cast<const char *>(file.data() + file.size() - size), size);
    std::vector<std::string> messages;
    while (!pool.empty()) {
        const auto end = pool.find('\0');
        if (end == std::string_view::npos || messages.size() == count) throw std::runtime_error("invalid GMD message");
        messages.emplace_back(pool.substr(0, end));
        pool.remove_prefix(end + 1);
    }
    if (messages.size() != count) throw std::runtime_error("missing GMD messages");
    return messages;
}

std::string clean_text(std::string_view text) {
    // Remove colour controls only. Runtime substitutions have no static value.
    std::string out;
    while (!text.empty()) {
        const auto start = text.find('<');
        if (start == std::string_view::npos) break;
        const auto end = text.find('>', start);
        if (end == std::string_view::npos) break;
        const auto tag = text.substr(start, end - start + 1);
        out += text.substr(0, start);
        if (!tag.starts_with("<COL ") && !tag.starts_with("<COLO ") && tag != "</COL>" && tag != "</COLO>")
            out += tag;
        text.remove_prefix(end + 1);
    }
    out += text;
    return mh4u::wiki::clean_text(out);
}

Source::Source(Input input, std::vector<Language> languages) : input_(std::move(input)), languages_(std::move(languages)) {
    if (languages_.empty()) throw std::runtime_error("no language");
}

std::span<const std::uint8_t> Source::code(std::uint32_t address, std::size_t size) const {
    if (address < kCodeBase || address - kCodeBase > input_.code.size() ||
        size > input_.code.size() - (address - kCodeBase))
        throw std::runtime_error("a table is outside the executable");
    return input_.code.subspan(address - kCodeBase, size);
}

const Source::Archive &Source::open(const std::string &path) {
    if (const auto it = archives_.find(path); it != archives_.end()) return it->second;
    Archive archive;
    archive.bytes = input_.file ? input_.file(path) : Bytes{};
    if (!archive.bytes.empty()) archive.entries = list_archive(archive.bytes);
    return archives_.emplace(path, std::move(archive)).first->second;
}

const std::vector<ArchiveEntry> &Source::archive(const std::string &path) { return open(path).entries; }

Bytes Source::resource(const std::string &path, std::string_view name, std::uint32_t type) {
    const Archive &archive = open(path);
    for (const auto &e : archive.entries) {
        if (e.type != type || e.name != name) continue;
        const auto packed = std::span<const std::uint8_t>(archive.bytes).subspan(e.offset, e.packed);
        if (e.packed == e.size) return {packed.begin(), packed.end()};
        Bytes bytes = input_.inflate ? input_.inflate(packed, e.size) : Bytes{};
        if (bytes.size() != e.size) throw std::runtime_error("a resource is damaged: " + e.name);
        return bytes;
    }
    return {};
}

const Source::Text &Source::text(const std::string &archive, const std::string &table) {
    const std::pair key{archive, table};
    if (const auto it = texts_.find(key); it != texts_.end()) return it->second;
    Text text;
    for (const auto &l : languages_) {
        const auto path = archive.ends_with(".arc") ? archive : archive + "_" + l.folder + ".arc";
        const Bytes file = resource(path, table + "_" + l.folder, kTypeText);
        if (!file.empty()) text.emplace(l.code, parse_text(file));
    }
    return texts_.emplace(key, std::move(text)).first->second;
}

std::map<std::string, std::string> Source::string(const std::string &archive, const std::string &table, std::size_t index) {
    std::map<std::string, std::string> out;
    for (const auto &[language, strings] : text(archive, table))
        if (index < strings.size()) out.emplace(language, clean_text(strings[index]));
    return out;
}

} // namespace mhf::mh3u::wiki
