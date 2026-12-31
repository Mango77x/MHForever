// Reading a .wua: a ZArchive, 64 KB blocks of zstd with a tree of names. The format's own description is public
// (https://github.com/Exzap/ZArchive); numbers are big-endian.
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>

#include "wua_archive.hpp"
#include "zstd.h"

namespace mhf::wiiu {
namespace {
uint32_t be32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
uint64_t be64(const uint8_t* p) { return static_cast<uint64_t>(be32(p)) << 32 | be32(p + 4); }
std::string lower(std::string s) {
    for (char& c : s) c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
}  // namespace

WuaArchive::WuaArchive(const std::filesystem::path& path) : file_(path, std::ios::binary) {
    if (!file_) throw std::runtime_error("the file cannot be opened");
    file_.seekg(0, std::ios::end);
    const uint64_t size = file_.tellg();
    if (size < 144) throw std::runtime_error("not a .wua file");
    const auto footer = read_raw(size - 144, 144);
    if (be32(footer.data() + 140) != 0x169f52d6) throw std::runtime_error("not a .wua file");
    const auto section = [&](int i) { return std::pair{be64(&footer[i * 16]), be64(&footer[i * 16 + 8])}; };
    data_ = section(0).first;
    records_ = read_raw(section(1).first, section(1).second);
    const auto names = read_raw(section(2).first, section(2).second);
    const auto tree = read_raw(section(3).first, section(3).second);
    const auto name = [&](uint32_t at) -> std::string {
        if (at == 0x7fffffff) return {};
        uint32_t n = names.at(at);
        if (n & 0x80) n = (n & 0x7f) | names.at(++at) << 7;
        return {reinterpret_cast<const char*>(&names.at(at + 1)), n};
    };
    size_t left = tree.size() / 16;  // each entry is in one folder: a damaged tree that goes round ends here
    const std::function<void(uint32_t, const std::string&)> walk = [&](uint32_t index, const std::string& parent) {
        if (left-- == 0) throw std::runtime_error("the .wua file is damaged");
        const uint8_t* e = &tree.at(index * 16);
        const uint32_t kind = be32(e), a = be32(e + 4), b = be32(e + 8), tail = be32(e + 12);
        const std::string path_here = parent + name(kind & 0x7fffffff);
        if (kind >> 31) {
            files_[lower(path_here)] = {static_cast<uint64_t>(tail & 0xffff) << 32 | a, static_cast<uint64_t>(tail >> 16) << 32 | b, path_here};
        } else {
            folders_.insert(lower(path_here));
            for (uint32_t i = a; i < a + b; ++i) walk(i, path_here.empty() ? "" : path_here + "/");
        }
    };
    walk(0, "");
}

std::vector<uint8_t> WuaArchive::read_raw(uint64_t at, uint64_t size) {
    std::vector<uint8_t> out(size);
    file_.seekg(static_cast<std::streamoff>(at));
    file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (!file_) throw std::runtime_error("the .wua file is cut short");
    return out;
}

const std::vector<uint8_t>& WuaArchive::block(uint64_t index) {
    for (auto& b : cache_)
        if (b.index == index) return b.used = ++clock_, b.data;
    auto& slot = *std::min_element(cache_.begin(), cache_.end(), [](auto& a, auto& b) { return a.used < b.used; });
    const uint8_t* record = &records_.at(index / 16 * 40);
    uint64_t at = data_ + be64(record);
    const auto size = [&](unsigned i) { return (record[8 + i * 2] << 8 | record[9 + i * 2]) + 1u; };
    for (unsigned i = 0; i < index % 16; ++i) at += size(i);
    auto raw = read_raw(at, size(index % 16));
    if (raw.size() < 65536) {
        std::vector<uint8_t> out(65536);
        const size_t n = ZSTD_decompress(out.data(), out.size(), raw.data(), raw.size());
        if (ZSTD_isError(n)) throw std::runtime_error("a damaged block in the .wua file");
        raw = std::move(out);
    }
    slot = {index, ++clock_, std::move(raw)};
    return slot.data;
}

const WuaArchive::File* WuaArchive::find(const std::string& path) const {
    const auto found = files_.find(lower(path));
    return found == files_.end() ? nullptr : &found->second;
}

const WuaArchive::File* WuaArchive::find_ending(const std::string& ending) const {
    for (const auto& [path, file] : files_)
        if (path.ends_with(lower(ending))) return &file;
    return nullptr;
}

std::vector<std::string> WuaArchive::titles() const {
    std::vector<std::string> out;
    for (const std::string& folder : folders_)
        if (!folder.empty() && folder.find('/') == std::string::npos) out.push_back(folder);
    return out;
}

bool WuaArchive::is_folder(const std::string& path) const { return folders_.contains(lower(path)); }

std::vector<std::pair<std::string, const WuaArchive::File*>> WuaArchive::list(const std::string& folder) const {
    std::vector<std::pair<std::string, const File*>> out;
    const std::string prefix = lower(folder) + "/";
    for (auto it = files_.lower_bound(prefix); it != files_.end() && it->first.starts_with(prefix); ++it)
        if (it->first.find('/', prefix.size()) == std::string::npos) out.emplace_back(it->second.name.substr(prefix.size()), &it->second);
    for (auto it = folders_.lower_bound(prefix); it != folders_.end() && it->starts_with(prefix); ++it)
        if (it->find('/', prefix.size()) == std::string::npos) out.emplace_back(it->substr(prefix.size()), nullptr);
    return out;
}

size_t WuaArchive::read(const File& file, uint64_t at, void* into, size_t size) {
    if (at >= file.size) return 0;
    size = static_cast<size_t>(std::min<uint64_t>(size, file.size - at));
    for (size_t done = 0; done < size;) {
        const uint64_t from = file.offset + at + done;
        const auto& b = block(from >> 16);
        const size_t n = std::min<size_t>(size - done, 65536 - (from & 65535));
        std::memcpy(static_cast<uint8_t*>(into) + done, b.data() + (from & 65535), n);
        done += n;
    }
    return size;
}
}  // namespace mhf::wiiu
