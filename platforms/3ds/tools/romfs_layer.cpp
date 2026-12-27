#include "romfs_layer.hpp"

#include "ctr_image.hpp"

#include <algorithm>
#include <bit>
#include <fstream>
#include <map>
#include <stdexcept>

namespace mhf::ctr {
namespace {

constexpr std::uint32_t kNone = 0xFFFFFFFF;
constexpr std::uint32_t kHeaderSize = 0x28;

struct Entry {
    std::uint64_t size{};
    std::uint64_t image_offset{};
    std::filesystem::path host;
};

struct Folder {
    std::map<std::u16string, Folder> folders;
    std::map<std::u16string, Entry> files;
    std::uint32_t at{};
};

void put32(std::vector<std::uint8_t>& out, std::size_t at, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
}

std::uint32_t get32(const std::vector<std::uint8_t>& in, std::size_t at) {
    return static_cast<std::uint32_t>(in[at] | (in[at + 1] << 8) | (in[at + 2] << 16)) | (static_cast<std::uint32_t>(in[at + 3]) << 24);
}

std::size_t name_bytes(const std::u16string& name) { return (name.size() * 2 + 3) & ~std::size_t{3}; }

void put_name(std::vector<std::uint8_t>& out, std::size_t at, const std::u16string& name) {
    for (std::size_t i = 0; i < name.size(); ++i) {
        out[at + i * 2] = static_cast<std::uint8_t>(name[i]);
        out[at + i * 2 + 1] = static_cast<std::uint8_t>(name[i] >> 8);
    }
}

// How many buckets the SDK gives a table of `count` names.
std::uint32_t buckets(std::uint32_t count) {
    if (count < 3) return 3;
    if (count < 19) return count | 1;
    while (count % 2 == 0 || count % 3 == 0 || count % 5 == 0 || count % 7 == 0 || count % 11 == 0 || count % 13 == 0 || count % 17 == 0) ++count;
    return count;
}

std::uint32_t bucket_of(std::uint32_t parent, const std::u16string& name, std::uint32_t count) {
    std::uint32_t hash = parent ^ 123456789u;
    for (const char16_t c : name) hash = std::rotr(hash, 5) ^ c;
    return hash % count;
}

void insert(Folder& root, const std::u16string& path, Entry entry) {
    Folder* folder = &root;
    std::size_t at = path.find_first_not_of(u'/');
    for (std::size_t slash; (slash = path.find(u'/', at)) != std::u16string::npos; at = slash + 1) folder = &folder->folders[path.substr(at, slash - at)];
    folder->files[path.substr(at)] = std::move(entry);
}

void count(const Folder& f, std::uint32_t& folders, std::uint32_t& files) {
    ++folders;
    files += static_cast<std::uint32_t>(f.files.size());
    for (const auto& [name, child] : f.folders) count(child, folders, files);
}

} // namespace

RomFsLayer::RomFsLayer(CtrImage& image, const std::vector<std::filesystem::path>& mods, bool add_files) : image_(image) {
    std::map<std::u16string, Entry> all;
    for (const auto& f : image.romfs()) all[std::filesystem::path(std::u8string(f.path.begin(), f.path.end())).generic_u16string()] = {f.size, f.offset, {}};
    const std::size_t own = all.size();
    std::map<std::u16string, Entry> over;
    for (const auto& folder : mods) {
        for (const auto& e : std::filesystem::recursive_directory_iterator(folder)) {
            if (e.is_regular_file()) over[u"/" + e.path().lexically_relative(folder).generic_u16string()] = {e.file_size(), 0, e.path()};
        }
    }
    for (auto& [path, entry] : over) {
        const auto original = all.find(path);
        if (original != all.end()) {
            original->second = std::move(entry);
            ++replaced_;
        } else if (add_files) {
            all[path] = std::move(entry);
        }
    }
    added_ = all.size() - own;
    Folder root;
    for (auto& [path, entry] : all) insert(root, path, std::move(entry));

    std::uint32_t folder_count = 0, file_count = 0;
    count(root, folder_count, file_count);
    std::vector<std::uint32_t> folder_buckets(buckets(folder_count), kNone), file_buckets(buckets(file_count), kNone);
    std::vector<std::uint8_t> folders, files;
    std::uint64_t data = 0;

    // A folder's entry, its files', and then its folders', each pointing at the next one of its kind.
    const auto add = [&](const auto& self, Folder& f, const std::u16string& name, std::uint32_t parent) -> void {
        f.at = static_cast<std::uint32_t>(folders.size());
        const std::uint32_t up = f.at == 0 ? 0 : parent;
        folders.resize(folders.size() + 0x18 + name_bytes(name));
        put32(folders, f.at, up);
        put32(folders, f.at + 0x04, kNone);
        put32(folders, f.at + 0x08, kNone);
        put32(folders, f.at + 0x0C, kNone);
        std::uint32_t& bucket = folder_buckets[bucket_of(up, name, static_cast<std::uint32_t>(folder_buckets.size()))];
        put32(folders, f.at + 0x10, bucket);
        bucket = f.at;
        put32(folders, f.at + 0x14, static_cast<std::uint32_t>(name.size() * 2));
        put_name(folders, f.at + 0x18, name);
        std::uint32_t last = kNone;
        for (auto& [file_name, entry] : f.files) {
            const auto at = static_cast<std::uint32_t>(files.size());
            files.resize(files.size() + 0x20 + name_bytes(file_name));
            data = (data + 15) & ~std::uint64_t{15};
            put32(files, at, f.at);
            put32(files, at + 0x04, kNone);
            put32(files, at + 0x08, static_cast<std::uint32_t>(data));
            put32(files, at + 0x0C, static_cast<std::uint32_t>(data >> 32));
            put32(files, at + 0x10, static_cast<std::uint32_t>(entry.size));
            put32(files, at + 0x14, static_cast<std::uint32_t>(entry.size >> 32));
            std::uint32_t& file_bucket = file_buckets[bucket_of(f.at, file_name, static_cast<std::uint32_t>(file_buckets.size()))];
            put32(files, at + 0x18, file_bucket);
            file_bucket = at;
            put32(files, at + 0x1C, static_cast<std::uint32_t>(file_name.size() * 2));
            put_name(files, at + 0x20, file_name);
            if (last == kNone) put32(folders, f.at + 0x0C, at);
            else put32(files, last + 0x04, at);
            last = at;
            if (entry.size != 0) extents_.push_back({data, entry.size, entry.image_offset, std::move(entry.host)});
            data += entry.size;
        }
        last = kNone;
        for (auto& [child_name, child] : f.folders) {
            self(self, child, child_name, f.at);
            if (last == kNone) put32(folders, f.at + 0x08, child.at);
            else put32(folders, last + 0x04, child.at);
            last = child.at;
        }
    };
    add(add, root, u"", 0);

    head_.resize(kHeaderSize);
    put32(head_, 0, kHeaderSize);
    const auto table = [&](std::size_t field, const std::vector<std::uint8_t>& bytes) {
        put32(head_, field, static_cast<std::uint32_t>(head_.size()));
        put32(head_, field + 4, static_cast<std::uint32_t>(bytes.size()));
        head_.insert(head_.end(), bytes.begin(), bytes.end());
    };
    const auto words = [](const std::vector<std::uint32_t>& in) {
        std::vector<std::uint8_t> out(in.size() * 4);
        for (std::size_t i = 0; i < in.size(); ++i) put32(out, i * 4, in[i]);
        return out;
    };
    table(0x04, words(folder_buckets));
    table(0x0C, folders);
    table(0x14, words(file_buckets));
    table(0x1C, files);
    head_.resize((head_.size() + 15) & ~std::size_t{15});
    put32(head_, 0x24, static_cast<std::uint32_t>(head_.size()));
    for (Extent& e : extents_) e.start += head_.size();
    size_ = head_.size() + data;
}

std::vector<std::uint8_t> RomFsLayer::read_bytes(std::uint64_t offset, std::size_t size) {
    if (offset > size_ || size_ - offset < size) throw std::runtime_error("read past the end of the RomFS");
    std::vector<std::uint8_t> out(size, 0);
    if (offset < head_.size()) {
        const std::size_t n = std::min<std::size_t>(size, head_.size() - static_cast<std::size_t>(offset));
        std::copy_n(head_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
    }
    const std::uint64_t end = offset + size;
    auto e = std::upper_bound(extents_.begin(), extents_.end(), offset, [](std::uint64_t at, const Extent& x) { return at < x.start + x.size; });
    for (; e != extents_.end() && e->start < end; ++e) {
        const std::uint64_t from = std::max(offset, e->start);
        const auto n = static_cast<std::size_t>(std::min(end, e->start + e->size) - from);
        const auto to = static_cast<std::ptrdiff_t>(from - offset);
        if (e->host.empty()) {
            const auto bytes = image_.read_bytes(e->image_offset + (from - e->start), n);
            std::copy(bytes.begin(), bytes.end(), out.begin() + to);
        } else {
            if (open_ != &*e) { // a file is read in many pieces, one after another
                in_ = std::ifstream(e->host, std::ios::binary);
                open_ = &*e;
            }
            in_.clear();
            in_.seekg(static_cast<std::streamoff>(from - e->start));
            if (!in_.read(reinterpret_cast<char*>(out.data()) + to, static_cast<std::streamsize>(n))) throw std::runtime_error("a mod's file cannot be read");
        }
    }
    return out;
}

} // namespace mhf::ctr
