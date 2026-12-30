#include "source.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace mhf::mh4u::wiki {
namespace {

void append_utf8(std::string &out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | c >> 6);
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | c >> 12);
        out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | c >> 18);
        out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
        out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

bool holds(std::span<const std::uint8_t> bytes, std::uint64_t offset, std::uint64_t size) {
    return offset <= bytes.size() && size <= bytes.size() - offset;
}

} // namespace

std::vector<ArchiveEntry> list_archive(std::span<const std::uint8_t> archive) {
    constexpr std::size_t kHeader = 12, kEntry = 80, kName = 64;
    if (archive.size() < kHeader || archive[0] != 'A' || archive[1] != 'R' || archive[2] != 'C' || archive[3] != 0)
        throw std::runtime_error("not an archive");
    const std::size_t count = le16(archive, 6);
    if (!holds(archive, kHeader, count * kEntry)) throw std::runtime_error("an archive is cut short");
    std::vector<ArchiveEntry> entries;
    entries.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto e = archive.subspan(kHeader + i * kEntry, kEntry);
        ArchiveEntry entry;
        for (std::size_t n = 0; n < kName && e[n] != 0; ++n) entry.name += static_cast<char>(e[n]);
        entry.type = le32(e, 64);
        entry.packed = le32(e, 68);
        entry.size = le32(e, 72) & 0x1FFFFFFF; // the high bits are flags
        entry.offset = le32(e, 76);
        if (!holds(archive, entry.offset, entry.packed)) throw std::runtime_error("an archive is cut short");
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::vector<std::string> parse_text(std::span<const std::uint8_t> file) {
    // u32 magic, version, counts of messages, commands and texts, offsets of each and of the name. A message is u32 hash
    // and u32 whose low 22 bits are its first command; a command 16 bytes, u32 code and u32 argument first; a text u32
    // offset and its length in UTF-16 units, twice. The game asks for messages: a message's string is what its commands
    // append, up to the end (the others are colours, icons and pauses).
    constexpr std::uint32_t kAppend = 1, kEnd = 22, kFirstCommand = 0x3FFFFF;
    if (file.size() < 36 || file[0] != 'l' || file[1] != 'm' || file[2] != 'd' || file[3] != 0)
        throw std::runtime_error("not a text resource");
    const std::uint32_t messages = le32(file, 8), commands = le32(file, 12), count = le32(file, 16);
    const std::uint32_t message_table = le32(file, 20), command_table = le32(file, 24), text_table = le32(file, 28);
    if (!holds(file, message_table, std::uint64_t{messages} * 8) || !holds(file, command_table, std::uint64_t{commands} * 16) ||
        !holds(file, text_table, std::uint64_t{count} * 12))
        throw std::runtime_error("a text resource is cut short");
    const auto append = [&](std::string &out, std::uint32_t text) {
        if (text >= count) throw std::runtime_error("a message names a text that is not there");
        const std::uint32_t offset = le32(file, text_table + std::size_t{text} * 12), length = le32(file, text_table + std::size_t{text} * 12 + 4);
        if (!holds(file, offset, std::uint64_t{length} * 2)) throw std::runtime_error("a text resource is cut short");
        for (std::uint32_t n = 0; n < length; ++n) {
            std::uint32_t c = le16(file, offset + std::size_t{n} * 2);
            if (c >= 0xD800 && c < 0xDC00 && n + 1 < length) {
                const std::uint32_t low = le16(file, offset + (std::size_t{n} + 1) * 2);
                if (low >= 0xDC00 && low < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                    ++n;
                }
            }
            append_utf8(out, c >= 0xD800 && c < 0xE000 ? 0xFFFD : c);
        }
    };
    std::vector<std::string> strings(messages);
    for (std::uint32_t i = 0; i < messages; ++i) {
        for (std::uint32_t c = le32(file, message_table + std::size_t{i} * 8 + 4) & kFirstCommand; c < commands; ++c) {
            const std::size_t command = command_table + std::size_t{c} * 16;
            const std::uint32_t code = le32(file, command);
            if (code == kEnd) break;
            if (code == kAppend) append(strings[i], le32(file, command + 4));
        }
    }
    return strings;
}

Source::Source(Input input, std::vector<Language> languages) : input_(std::move(input)), languages_(std::move(languages)) {
    if (languages_.empty()) throw std::runtime_error("no language");
}

std::span<const std::uint8_t> Source::code(std::uint32_t address, std::size_t size) const {
    if (address < kCodeBase || !holds(input_.code, address - kCodeBase, size))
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

std::string Source::archive_path(const Language &language, const std::string &archive) {
    return (language.only ? "/data/" : "/" + language.folder + "/data/") + archive + ".arc";
}
std::string Source::resource_name(const Language &language, const std::string &name) {
    return language.only ? name : language.folder + "\\" + name;
}
std::string Source::shared_path(const std::string &archive) const {
    return (languages_.front().only ? "/data/" : "/loc/data/") + archive + ".arc";
}

Bytes Source::texture(const std::string &archive, const std::string &name) {
    return resource(archive_path(languages_.front(), archive), resource_name(languages_.front(), name), kTypeTexture);
}

const Source::Text &Source::text(const std::string &archive, const std::string &table) {
    const std::string key = archive + ':' + table;
    if (const auto it = texts_.find(key); it != texts_.end()) return it->second;
    Text text;
    for (const auto &l : languages_) {
        const Bytes file = resource(archive_path(l, archive), resource_name(l, table + "_" + l.folder), kTypeText);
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

std::string clean_text(std::string_view text) {
    // Trailing spaces and line breaks; the ideographic space (E3 80 80) stands for an empty line of the notebook.
    std::string out(text);
    for (;;) {
        if (!out.empty() && (out.back() == ' ' || out.back() == '\n' || out.back() == '\r')) out.pop_back();
        else if (out.ends_with("\xE3\x80\x80")) out.resize(out.size() - 3);
        else break;
    }
    return out;
}

std::string base64(std::span<const std::uint8_t> bytes) {
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t left = bytes.size() - i;
        const std::uint32_t v = static_cast<std::uint32_t>(bytes[i]) << 16 | (left > 1 ? bytes[i + 1] << 8 : 0) | (left > 2 ? bytes[i + 2] : 0);
        out += kDigits[v >> 18];
        out += kDigits[v >> 12 & 63];
        out += left > 1 ? kDigits[v >> 6 & 63] : '=';
        out += left > 2 ? kDigits[v & 63] : '=';
    }
    return out;
}

} // namespace mhf::mh4u::wiki
