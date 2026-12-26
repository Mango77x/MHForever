#include "archive.hpp"

#include "utf8_path.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG // its decompressor is what is used
#define STBI_NO_STDIO
#include "stb_image.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>
#include <vector>

namespace mhf::launcher::archive {

namespace fs = std::filesystem;

namespace {

using Bytes = std::vector<std::uint8_t>;

// What all the files of an archive may add up to: far beyond any mod, short of filling a disk.
constexpr std::uint64_t kMostBytes = std::uint64_t{2} << 30;
constexpr const char *kDamaged = "The archive is damaged.";

std::uint32_t le(const Bytes &b, std::size_t at, std::size_t bytes) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) value |= static_cast<std::uint32_t>(b[at + i]) << (8 * i);
    return value;
}

std::uint32_t crc32(const Bytes &bytes) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (const std::uint8_t b : bytes) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
    return ~c;
}

// Where a file of the archive goes under `folder`; empty when its name leads out of it.
fs::path inside(const fs::path &folder, std::string name) {
    for (char &c : name) {
        if (c == '\\') c = '/';
        // Names not written in UTF-8 (their letters depend on the computer that made them), and what Windows refuses.
        else if (static_cast<unsigned char>(c) < 0x20 || std::strchr(":*?\"<>|", c) != nullptr) c = '_';
    }
    const fs::path relative = path_from_utf8(name);
    if (name.empty() || name.front() == '/' || relative.is_absolute() || relative.has_root_name()) return {};
    for (const fs::path &part : relative) {
        if (part == "..") return {};
    }
    return folder / relative;
}

bool valid_utf8(const std::string &text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 9;
        if (more == 9 || more >= text.size() - i) return false;
        for (std::size_t k = 1; k <= more; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
        }
        i += more + 1;
    }
    return true;
}

std::string extract_zip(const fs::path &file, const fs::path &folder) {
    std::error_code ec;
    const std::uint64_t size = fs::file_size(file, ec);
    std::ifstream in(file, std::ios::binary);
    if (ec || !in) return "The archive cannot be read.";
    const auto read = [&](std::uint64_t at, std::size_t bytes, Bytes &out) {
        if (at > size || bytes > size - at) return false;
        out.resize(bytes);
        in.clear();
        in.seekg(static_cast<std::streamoff>(at));
        in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(bytes));
        return static_cast<std::size_t>(in.gcount()) == bytes;
    };
    // The directory at the end: its record is the last thing in the file but for a comment of up to 64 KB.
    Bytes tail;
    const auto tail_size = static_cast<std::size_t>(std::min<std::uint64_t>(size, 22 + 65535));
    if (tail_size < 22 || !read(size - tail_size, tail_size, tail)) return kDamaged;
    std::size_t end = tail_size - 22;
    while (le(tail, end, 4) != 0x06054B50u) {
        if (end-- == 0) return kDamaged;
    }
    const std::uint32_t count = le(tail, end + 10, 2), directory_size = le(tail, end + 12, 4), directory = le(tail, end + 16, 4);
    if (count == 0xFFFF || directory == 0xFFFFFFFFu) return "This archive is too large. Extract it and choose its folder.";
    Bytes entries;
    if (!read(directory, directory_size, entries)) return kDamaged;
    std::uint64_t total = 0;
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (at + 46 > entries.size() || le(entries, at, 4) != 0x02014B50u) return kDamaged;
        const std::uint32_t flags = le(entries, at + 8, 2), method = le(entries, at + 10, 2), crc = le(entries, at + 16, 4);
        const std::uint32_t packed = le(entries, at + 20, 4), unpacked = le(entries, at + 24, 4), local = le(entries, at + 42, 4);
        const std::size_t name_size = le(entries, at + 28, 2);
        const std::size_t next = at + 46 + name_size + le(entries, at + 30, 2) + le(entries, at + 32, 2);
        if (next > entries.size()) return kDamaged;
        std::string name(reinterpret_cast<const char *>(entries.data()) + at + 46, name_size);
        at = next;
        if (name.ends_with('/') || name.ends_with('\\')) continue; // a folder: made for its files
        if (!valid_utf8(name)) {
            for (char &c : name) {
                if (static_cast<unsigned char>(c) >= 0x80) c = '_';
            }
        }
        if ((flags & 1) != 0) return "The archive has a password. Extract it and choose its folder.";
        if (method != 0 && method != 8) return "The archive uses a compression MHForever does not read. Extract it and choose its folder.";
        total += unpacked;
        constexpr std::uint32_t kLargest = static_cast<std::uint32_t>(std::numeric_limits<int>::max());
        if (total > kMostBytes || packed > kLargest || unpacked > kLargest) return "The archive is too large for a mod.";
        const fs::path to = inside(folder, name);
        if (to.empty()) return kDamaged;
        Bytes header, data;
        if (!read(local, 30, header) || le(header, 0, 4) != 0x04034B50u) return kDamaged;
        if (!read(std::uint64_t{local} + 30 + le(header, 26, 2) + le(header, 28, 2), packed, data)) return kDamaged;
        if (method == 8) {
            Bytes plain(unpacked);
            if (unpacked != 0 && stbi_zlib_decode_noheader_buffer(reinterpret_cast<char *>(plain.data()), static_cast<int>(unpacked),
                                                                  reinterpret_cast<const char *>(data.data()),
                                                                  static_cast<int>(packed)) != static_cast<int>(unpacked)) {
                return kDamaged;
            }
            data = std::move(plain);
        }
        if (data.size() != unpacked || crc32(data) != crc) return kDamaged;
        fs::create_directories(to.parent_path(), ec);
        std::ofstream out(to, std::ios::binary);
        out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();
        if (!out) return "The mod's files cannot be written. Check the free space.";
    }
    return {};
}

} // namespace

Kind kind_of(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 6> head{};
    in.read(head.data(), head.size());
    const std::string_view h(head.data(), static_cast<std::size_t>(in.gcount()));
    if (h.starts_with("PK\3\4") || h.starts_with("PK\5\6")) return Kind::zip;
    if (h.starts_with("Rar!\x1A\x07")) return Kind::rar;
    if (h.starts_with("7z\xBC\xAF\x27\x1C")) return Kind::seven_zip;
    return Kind::none;
}

std::string extract(const fs::path &file, const fs::path &folder) {
    switch (kind_of(file)) {
    case Kind::zip: return extract_zip(file, folder);
    case Kind::rar: return "MHForever does not read .rar archives. Extract it and choose its folder.";
    case Kind::seven_zip: return "MHForever does not read .7z archives. Extract it and choose its folder.";
    case Kind::none: break;
    }
    return "That file is not a mod's archive.";
}

} // namespace mhf::launcher::archive
