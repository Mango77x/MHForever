#include "title_mods.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace mhf::ctr {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kProgramId = 0x200; // in the ExHeader: the access control information starts with it
constexpr const char* kOtherVersion = "Its code is for another version of the game.";
constexpr const char* kDamaged = "Its code patch is damaged.";

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string name_of(const fs::path& path) {
    const std::u8string name = path.filename().u8string();
    return {name.begin(), name.end()};
}

std::vector<std::uint8_t> read_all(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("One of the mod's files cannot be read: " + name_of(file));
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::uint32_t crc32(const std::uint8_t* bytes, std::size_t size) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) c = table[(c ^ bytes[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

// Where the parts of an executable are in its file: text, ro and data, each in whole pages.
std::array<std::uint64_t, 4> bounds(const CtrImage::ExHeader& h) {
    constexpr std::uint64_t page = 0x1000;
    const std::uint64_t ro = h.text.pages * page, data = ro + h.ro.pages * page;
    return {0, ro, data, data + h.data.pages * page};
}

void apply_ips(std::vector<std::uint8_t>& code, const std::vector<std::uint8_t>& p, const CtrImage::ExHeader& original,
               const CtrImage::ExHeader& now) {
    const bool wide = std::memcmp(p.data(), "IPS32", 5) == 0;
    const std::size_t offset_bytes = wide ? 4 : 3;
    const std::string_view end = wide ? "EEOF" : "EOF";
    const auto from = bounds(original), to = bounds(now);
    std::size_t at = 5;
    const auto take = [&](std::size_t bytes) {
        if (p.size() - at < bytes) throw std::runtime_error(kDamaged);
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < bytes; ++i) value = value << 8 | p[at + i];
        at += bytes;
        return value;
    };
    for (;;) {
        if (p.size() - at < end.size()) throw std::runtime_error(kDamaged);
        if (std::memcmp(p.data() + at, end.data(), end.size()) == 0) return;
        std::uint64_t offset = take(offset_bytes);
        std::size_t size = take(2);
        const bool repeated = size == 0;
        if (repeated) size = take(2);
        const std::uint8_t* bytes = p.data() + at;
        const auto value = static_cast<std::uint8_t>(repeated ? take(1) : 0);
        if (!repeated) {
            if (p.size() - at < size) throw std::runtime_error(kDamaged);
            at += size;
        }
        for (std::size_t part = 0; part < 3; ++part) { // the parts may start elsewhere in a mod's executable
            if (offset >= from[part] && offset < from[part + 1]) {
                offset = offset - from[part] + to[part];
                break;
            }
        }
        if (offset > code.size() || code.size() - offset < size) throw std::runtime_error(kOtherVersion);
        if (repeated) std::fill_n(code.begin() + static_cast<std::ptrdiff_t>(offset), size, value);
        else std::copy_n(bytes, size, code.begin() + static_cast<std::ptrdiff_t>(offset));
    }
}

void apply_bps(std::vector<std::uint8_t>& code, const std::vector<std::uint8_t>& p) {
    if (p.size() < 4 + 3 + 12) throw std::runtime_error(kDamaged);
    const std::size_t end = p.size() - 12;
    const auto le32 = [&](std::size_t at) {
        return static_cast<std::uint32_t>(p[at]) | static_cast<std::uint32_t>(p[at + 1]) << 8 | static_cast<std::uint32_t>(p[at + 2]) << 16 |
               static_cast<std::uint32_t>(p[at + 3]) << 24;
    };
    if (crc32(p.data(), p.size() - 4) != le32(p.size() - 4)) throw std::runtime_error(kDamaged);
    std::size_t at = 4;
    const auto number = [&] {
        std::uint64_t value = 0, shift = 1;
        for (int i = 0; i < 9; ++i) {
            if (at >= end) break;
            const std::uint8_t b = p[at++];
            value += (b & 0x7F) * shift;
            if (b & 0x80) return value;
            shift <<= 7;
            value += shift;
        }
        throw std::runtime_error(kDamaged);
    };
    const std::uint64_t source_size = number(), target_size = number(), metadata = number();
    if (source_size != code.size() || crc32(code.data(), code.size()) != le32(end)) throw std::runtime_error(kOtherVersion);
    if (metadata > end - at || target_size > 0x10000000) throw std::runtime_error(kDamaged);
    at += static_cast<std::size_t>(metadata);
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>(target_size));
    std::uint64_t source_at = 0, target_at = 0;
    const auto moved = [&](std::uint64_t from) {
        const std::uint64_t n = number();
        return (n & 1) != 0 ? from - (n >> 1) : from + (n >> 1);
    };
    while (at < end) {
        const std::uint64_t action = number(), length = (action >> 2) + 1;
        if (length > target_size - out.size()) throw std::runtime_error(kDamaged);
        const auto n = static_cast<std::ptrdiff_t>(length);
        const auto from_source = [&](std::uint64_t offset) {
            if (offset > code.size() || code.size() - offset < length) throw std::runtime_error(kDamaged);
            const auto first = code.begin() + static_cast<std::ptrdiff_t>(offset);
            out.insert(out.end(), first, first + n);
        };
        switch (action & 3) {
        case 0: from_source(out.size()); break;
        case 1:
            if (end - at < length) throw std::runtime_error(kDamaged);
            out.insert(out.end(), p.begin() + static_cast<std::ptrdiff_t>(at), p.begin() + static_cast<std::ptrdiff_t>(at) + n);
            at += static_cast<std::size_t>(length);
            break;
        case 2:
            source_at = moved(source_at);
            from_source(source_at);
            source_at += length;
            break;
        default:
            target_at = moved(target_at);
            if (target_at >= out.size()) throw std::runtime_error(kDamaged);
            for (std::uint64_t i = 0; i < length; ++i) out.push_back(out[static_cast<std::size_t>(target_at++)]); // may overlap
            break;
        }
    }
    if (out.size() != target_size || crc32(out.data(), out.size()) != le32(end + 4)) throw std::runtime_error(kDamaged);
    code = std::move(out);
}

} // namespace

TitleMod find_title_mod(const fs::path& folder) {
    TitleMod mod;
    const auto look = [&](const auto& self, const fs::path& in, bool top) -> void {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(in, ec)) {
            const std::string name = lower(name_of(e.path()));
            if (e.is_directory(ec)) {
                if (top && name == "romfs") mod.romfs = e.path();
                else if (top && name == "exefs") self(self, e.path(), false);
            } else if (name == "code.bin" || name == ".code") mod.code = e.path();
            else if (name == "exheader.bin") mod.exheader = e.path();
            else if (name == "code.ips" || name == "code.bps") mod.patch = e.path();
        }
    };
    look(look, folder, true);
    return mod;
}

std::uint64_t exheader_title(const fs::path& exheader) {
    std::array<std::uint8_t, kProgramId + 8> bytes{};
    std::ifstream in(exheader, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return 0;
    std::uint64_t id = 0;
    for (int i = 7; i >= 0; --i) id = id << 8 | bytes[kProgramId + static_cast<std::size_t>(i)];
    return (id >> 32) == 0x0004000E ? id & ~CtrImage::kUpdateBits : id;
}

std::string title_mod_problem(CtrImage& program, const TitleMod& mod) {
    try {
        TitleMods one;
        one.code = mod.code;
        one.exheader = mod.exheader;
        if (!mod.exheader.empty() && !mod.code.empty()) {
            const std::uint64_t title = exheader_title(mod.exheader);
            if (title != 0 && title != program.base_program_id()) return "It is made for another game, or for its release in another region.";
            const auto header = read_all(mod.exheader);
            if (header.size() < 0x10) return "Its exheader.bin is damaged.";
            const auto version = static_cast<std::uint16_t>(header[0x0E] | header[0x0F] << 8);
            if (version != program.exheader().remaster_version) {
                return version > program.exheader().remaster_version ? "It is made for a newer version of the game. Add the game's update first."
                                                                     : "It is made for the game without its update.";
            }
        } else if (!mod.code.empty()) {
            std::error_code ec;
            if (fs::file_size(mod.code, ec) != program.code().size() || ec) return kOtherVersion;
        }
        if (!mod.patch.empty()) {
            auto code = program.code();
            apply_patch(code, read_all(mod.patch), program.exheader(), program.exheader());
        }
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

TitleMods read_title_mods(const fs::path& list) {
    TitleMods mods;
    std::ifstream in(list, std::ios::binary);
    if (!in) throw std::runtime_error("the list of mods cannot be read");
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string part = line.substr(0, equals);
        const fs::path path{std::u8string(line.begin() + static_cast<std::ptrdiff_t>(equals) + 1, line.end())};
        if (part == "romfs") mods.romfs.push_back(path);
        else if (part == "code") mods.code = path;
        else if (part == "exheader") mods.exheader = path;
        else if (part == "patch") mods.patches.push_back(path);
    }
    return mods;
}

void apply_patch(std::vector<std::uint8_t>& code, const std::vector<std::uint8_t>& patch, const CtrImage::ExHeader& original,
                 const CtrImage::ExHeader& now) {
    const auto starts = [&](const char* with, std::size_t size) { return patch.size() >= size && std::memcmp(patch.data(), with, size) == 0; };
    if (starts("PATCH", 5) || starts("IPS32", 5)) apply_ips(code, patch, original, now);
    else if (starts("BPS1", 4)) apply_bps(code, patch);
    else throw std::runtime_error(kDamaged);
}

void apply_title_code(CtrImage& program, const TitleMods& mods) {
    if (mods.code.empty() && mods.patches.empty()) return;
    const CtrImage::ExHeader original = program.exheader();
    if (!mods.code.empty()) {
        const std::size_t size = mods.exheader.empty() ? program.code().size() : 0;
        auto code = read_all(mods.code);
        if (size != 0 && code.size() != size) throw std::runtime_error(kOtherVersion);
        program.use_executable(std::move(code), mods.exheader.empty() ? std::vector<std::uint8_t>{} : read_all(mods.exheader));
    }
    if (mods.patches.empty()) return;
    auto code = program.code();
    for (const fs::path& patch : mods.patches) apply_patch(code, read_all(patch), original, program.exheader());
    program.use_executable(std::move(code), {});
}

} // namespace mhf::ctr
