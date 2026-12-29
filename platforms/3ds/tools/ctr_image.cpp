#include "ctr_image.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kNcchHeaderSize = 0x200;
constexpr std::uint32_t kExHeaderSize = 0x400;
constexpr std::uint32_t kExeFsHeaderSize = 0x200;
constexpr std::uint32_t kExeFsEntries = 10;
constexpr std::uint32_t kRomFsLevel3HeaderSize = 0x28;
constexpr std::uint32_t kNoEntry = 0xFFFFFFFF;
constexpr std::uint8_t kNoCrypto = 0x04; // NCCH flags[7]
constexpr int kMaxDepth = 32;
constexpr std::uint32_t kCiaHeaderSize = 0x2020; // the size a .cia gives first, of its own header
constexpr std::uint64_t kCiaAlignment = 64;

std::uint16_t read_le16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint32_t read_le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t read_le64(const std::uint8_t* p) {
    return read_le32(p) | (static_cast<std::uint64_t>(read_le32(p + 4)) << 32);
}

std::string ascii(const std::uint8_t* p, std::size_t max) {
    std::size_t length = 0;
    while (length < max && p[length] != 0) {
        ++length;
    }
    return {reinterpret_cast<const char*>(p), length};
}

// RomFS names are UTF-16; the game's own are ASCII, anything else is kept as UTF-8.
std::string utf16_name(const std::uint8_t* p, std::uint32_t bytes) {
    std::string out;
    for (std::uint32_t i = 0; i + 1 < bytes; i += 2) {
        const std::uint16_t c = read_le16(p + i);
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

CtrImage::Segment read_segment(const std::uint8_t* p) {
    return {read_le32(p), read_le32(p + 4), read_le32(p + 8)};
}

// The RomFS level 3 tables: directories and files, each a list of entries that link to each other by offset.
struct RomFsTables {
    std::vector<std::uint8_t> dirs;
    std::vector<std::uint8_t> files;
    std::uint64_t data{};
};

const std::uint8_t* table_entry(const std::vector<std::uint8_t>& table, std::uint32_t offset, std::uint32_t fixed) {
    if (offset > table.size() || table.size() - offset < fixed) {
        throw std::runtime_error("malformed RomFS entry");
    }
    const std::uint8_t* entry = table.data() + offset;
    const std::uint32_t name_bytes = read_le32(entry + fixed - 4);
    if (table.size() - offset - fixed < name_bytes) {
        throw std::runtime_error("malformed RomFS entry name");
    }
    return entry;
}

void walk_romfs(const RomFsTables& tables, std::uint32_t dir, const std::string& prefix, int depth,
                std::vector<CtrImage::RomFsFile>& out) {
    if (depth > kMaxDepth) {
        throw std::runtime_error("RomFS directory tree too deep");
    }
    constexpr std::uint32_t kDirFixed = 0x18;
    constexpr std::uint32_t kFileFixed = 0x20;
    const std::uint8_t* d = table_entry(tables.dirs, dir, kDirFixed);
    std::size_t guard = 0;
    for (std::uint32_t file = read_le32(d + 0x0C); file != kNoEntry; ++guard) {
        if (guard > tables.files.size()) {
            throw std::runtime_error("RomFS file list loops");
        }
        const std::uint8_t* f = table_entry(tables.files, file, kFileFixed);
        out.push_back({prefix + "/" + utf16_name(f + kFileFixed, read_le32(f + 0x1C)), tables.data + read_le64(f + 0x08),
                       read_le64(f + 0x10)});
        file = read_le32(f + 0x04);
    }
    guard = 0;
    for (std::uint32_t child = read_le32(d + 0x08); child != kNoEntry; ++guard) {
        if (guard > tables.dirs.size()) {
            throw std::runtime_error("RomFS directory list loops");
        }
        const std::uint8_t* c = table_entry(tables.dirs, child, kDirFixed);
        walk_romfs(tables, child, prefix + "/" + utf16_name(c + kDirFixed, read_le32(c + 0x14)), depth + 1, out);
        child = read_le32(c + 0x04);
    }
}

CtrImage::ExHeader parse_exheader(const std::vector<std::uint8_t>& exh) {
    CtrImage::ExHeader out;
    out.title = ascii(exh.data(), 8);
    out.code_compressed = (exh[0x0D] & 0x01) != 0;
    out.remaster_version = read_le16(exh.data() + 0x0E);
    out.text = read_segment(exh.data() + 0x10);
    out.stack_size = read_le32(exh.data() + 0x1C);
    out.ro = read_segment(exh.data() + 0x20);
    out.data = read_segment(exh.data() + 0x30);
    out.bss_size = read_le32(exh.data() + 0x3C);
    // Access control info, from 0x200: the ARM11 local capabilities, then 28 kernel capability descriptors at 0x370.
    out.system_mode = static_cast<std::uint8_t>(exh[0x20E] >> 4);
    out.main_thread_priority = exh[0x20F];
    for (std::uint32_t i = 0; i < 28; ++i) {
        const std::uint32_t desc = read_le32(exh.data() + 0x370 + i * 4);
        if ((desc >> 25) == 0x7E) { // 0b1111110: the kernel release version
            out.kernel_version = static_cast<std::uint16_t>(desc);
        }
    }
    return out;
}

} // namespace

CtrImage::CtrImage(const std::filesystem::path& path, bool index_romfs) : file_(path, std::ios::binary) {
    if (!file_) {
        throw std::runtime_error("cannot open image: " + path.string());
    }
    file_.seekg(0, std::ios::end);
    image_size_ = static_cast<std::uint64_t>(file_.tellg());

    const auto first = read_bytes(0, kNcchHeaderSize);
    std::uint64_t ncch = 0;
    if (std::memcmp(first.data() + 0x100, "NCSD", 4) == 0) {
        cartridge_ = true;
        ncch = static_cast<std::uint64_t>(read_le32(first.data() + 0x120)) * kMediaUnit; // partition 0, the game
    } else if (std::memcmp(first.data() + 0x100, "NCCH", 4) != 0) {
        if (read_le32(first.data()) != kCiaHeaderSize || read_le32(first.data() + 4) != 0) {
            throw std::runtime_error("not a 3DS cartridge image or title (no NCSD, NCCH or CIA header)");
        }
        ncch = cia_content(first);
    }
    const auto header = ncch == 0 ? first : read_bytes(ncch, kNcchHeaderSize);
    if (std::memcmp(header.data() + 0x100, "NCCH", 4) != 0) {
        if (!cartridge_) {
            throw std::runtime_error("the .cia is encrypted; it has to be decrypted first");
        }
        throw std::runtime_error("the game partition has no NCCH header");
    }
    if ((header[0x18F] & kNoCrypto) == 0) {
        throw std::runtime_error("the image is encrypted; it has to be decrypted first");
    }
    program_id_ = read_le64(header.data() + 0x118);
    product_code_ = ascii(header.data() + 0x150, 16);

    if (read_le32(header.data() + 0x180) < kExHeaderSize) {
        throw std::runtime_error("the game partition has no ExHeader");
    }
    const auto exh = read_bytes(ncch + kNcchHeaderSize, kExHeaderSize);
    exheader_ = parse_exheader(exh);

    read_exefs(ncch, header);
    if (index_romfs) {
        read_romfs(ncch, header);
    }
}

// Where a .cia's first content, the title itself, starts: after the header, the certificates, the ticket and the title
// metadata, each on a 64-byte boundary. Its contents follow one another in the metadata's order, the title's own first.
std::uint64_t CtrImage::cia_content(const std::vector<std::uint8_t>& start) {
    std::uint64_t at = align_up(kCiaHeaderSize, kCiaAlignment);
    for (const std::uint32_t size : {read_le32(start.data() + 0x08), read_le32(start.data() + 0x0C), read_le32(start.data() + 0x10)}) {
        at = align_up(at + size, kCiaAlignment);
    }
    if (at > image_size_ || image_size_ - at < kNcchHeaderSize) {
        throw std::runtime_error("the .cia is cut short");
    }
    return at;
}

void CtrImage::read_exefs(std::uint64_t ncch, const std::vector<std::uint8_t>& header) {
    const std::uint64_t exefs = ncch + static_cast<std::uint64_t>(read_le32(header.data() + 0x1A0)) * kMediaUnit;
    const std::uint64_t exefs_size = static_cast<std::uint64_t>(read_le32(header.data() + 0x1A4)) * kMediaUnit;
    if (exefs_size < kExeFsHeaderSize) {
        throw std::runtime_error("the game partition has no ExeFS");
    }
    const auto table = read_bytes(exefs, kExeFsHeaderSize);
    for (std::uint32_t i = 0; i < kExeFsEntries; ++i) {
        const std::uint8_t* entry = table.data() + i * 16;
        std::string name = ascii(entry, 8);
        if (name.empty()) {
            continue;
        }
        const std::uint32_t offset = read_le32(entry + 8);
        const std::uint32_t size = read_le32(entry + 12);
        if (kExeFsHeaderSize + static_cast<std::uint64_t>(offset) + size > exefs_size) {
            throw std::runtime_error("ExeFS file outside the ExeFS: " + name);
        }
        exefs_.push_back({std::move(name), exefs + kExeFsHeaderSize + offset, size});
    }
}

void CtrImage::read_romfs(std::uint64_t ncch, const std::vector<std::uint8_t>& header) {
    const std::uint32_t romfs_units = read_le32(header.data() + 0x1B4);
    if (romfs_units == 0) {
        return; // a title without a RomFS
    }
    const std::uint64_t romfs = ncch + static_cast<std::uint64_t>(read_le32(header.data() + 0x1B0)) * kMediaUnit;
    const auto ivfc = read_bytes(romfs, 0x60);
    if (std::memcmp(ivfc.data(), "IVFC", 4) != 0) {
        throw std::runtime_error("the RomFS has no IVFC header");
    }
    // Level 3, the file system itself, starts after the header and the master hash, on a block of its own size.
    const std::uint32_t master_hash = read_le32(ivfc.data() + 0x08);
    const std::uint32_t block_log2 = std::min<std::uint32_t>(read_le32(ivfc.data() + 0x4C), 31);
    const std::uint64_t level3 = romfs + align_up(0x60 + static_cast<std::uint64_t>(master_hash), 1ull << block_log2);
    const auto l3 = read_bytes(level3, kRomFsLevel3HeaderSize);
    if (read_le32(l3.data()) != kRomFsLevel3HeaderSize) {
        throw std::runtime_error("malformed RomFS level 3 header");
    }
    romfs_level3_ = level3;
    romfs_level3_size_ = std::min(read_le64(ivfc.data() + 0x44), image_size_ - level3);
    RomFsTables tables;
    tables.dirs = read_bytes(level3 + read_le32(l3.data() + 0x0C), read_le32(l3.data() + 0x10));
    tables.files = read_bytes(level3 + read_le32(l3.data() + 0x1C), read_le32(l3.data() + 0x20));
    tables.data = level3 + read_le32(l3.data() + 0x24);
    walk_romfs(tables, 0, "", 0, romfs_);
    for (const auto& f : romfs_) {
        if (f.offset > image_size_ || image_size_ - f.offset < f.size) {
            throw std::runtime_error("RomFS file outside the image: " + f.path);
        }
    }
}

std::optional<CtrImage::ExeFsFile> CtrImage::find_exefs(std::string_view name) const {
    const auto it = std::find_if(exefs_.begin(), exefs_.end(), [&](const ExeFsFile& f) { return f.name == name; });
    if (it == exefs_.end()) {
        return std::nullopt;
    }
    return *it;
}

std::optional<CtrImage::RomFsFile> CtrImage::find(std::string_view path) const {
    const auto it = std::find_if(romfs_.begin(), romfs_.end(), [&](const RomFsFile& f) { return f.path == path; });
    if (it == romfs_.end()) {
        return std::nullopt;
    }
    return *it;
}

void CtrImage::use_executable(std::vector<std::uint8_t> code, const std::vector<std::uint8_t>& exheader) {
    if (!exheader.empty()) {
        if (exheader.size() < kExHeaderSize) {
            throw std::runtime_error("the mod's exheader.bin is cut short");
        }
        exheader_ = parse_exheader(exheader);
    }
    exheader_.code_compressed = false;
    other_code_ = std::move(code);
}

std::vector<std::uint8_t> CtrImage::code() {
    if (!other_code_.empty()) return other_code_;
    const auto entry = find_exefs(".code");
    if (!entry) {
        throw std::runtime_error("the ExeFS has no .code");
    }
    auto bytes = read_bytes(entry->offset, entry->size);
    return exheader_.code_compressed ? decompress_code(bytes) : bytes;
}

std::vector<std::uint8_t> CtrImage::read_bytes(std::uint64_t offset, std::size_t size) {
    if (offset > image_size_ || image_size_ - offset < size) {
        throw std::runtime_error("read past the end of the image");
    }
    std::vector<std::uint8_t> out(size);
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset));
    file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (!file_) {
        throw std::runtime_error("short read from the image");
    }
    return out;
}

std::vector<std::uint8_t> CtrImage::read_file(const RomFsFile& file, std::uint64_t offset, std::size_t size) {
    if (offset > file.size || file.size - offset < size) {
        throw std::runtime_error("read past the end of " + file.path);
    }
    return read_bytes(file.offset + offset, size);
}

std::vector<std::uint8_t> decompress_code(std::span<const std::uint8_t> compressed) {
    const std::size_t size = compressed.size();
    if (size < 8) {
        throw std::runtime_error("compressed code shorter than its footer");
    }
    const std::size_t out_size = size + read_le32(compressed.data() + size - 4);
    const std::uint32_t footer = read_le32(compressed.data() + size - 8);
    // The high byte counts the footer and its padding; the rest says how far back from the end the compressed part
    // starts. Everything before it is stored as is.
    const std::size_t footer_size = footer >> 24;
    const std::size_t span = footer & 0x00FFFFFF;
    if (footer_size > size || span > size || footer_size > span) {
        throw std::runtime_error("the compressed code's footer points outside it");
    }

    std::vector<std::uint8_t> out(out_size, 0);
    std::copy(compressed.begin(), compressed.end(), out.begin());
    std::size_t index = size - footer_size;
    const std::size_t stop = size - span;
    std::size_t cursor = out_size;
    while (index > stop) {
        std::uint8_t control = compressed[--index];
        for (int bit = 0; bit < 8 && index > stop && cursor > 0; ++bit, control = static_cast<std::uint8_t>(control << 1)) {
            if ((control & 0x80) == 0) {
                out[--cursor] = compressed[--index];
                continue;
            }
            if (index < 2) {
                throw std::runtime_error("a back reference in the compressed code is cut short");
            }
            index -= 2;
            const std::uint16_t pair = read_le16(compressed.data() + index);
            // Runs are never shorter than three bytes, nor closer than two.
            const std::size_t length = (pair >> 12) + 3;
            const std::size_t distance = (pair & 0x0FFF) + 2;
            if (cursor < length) {
                throw std::runtime_error("a run in the compressed code goes past its start");
            }
            for (std::size_t i = 0; i < length; ++i) {
                if (cursor + distance >= out_size) {
                    throw std::runtime_error("a run in the compressed code reads past its end");
                }
                const std::uint8_t byte = out[cursor + distance];
                out[--cursor] = byte;
            }
        }
    }
    return out;
}

} // namespace mhf::ctr
