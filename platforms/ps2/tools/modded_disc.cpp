#include "modded_disc.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <fstream>
#include <list>
#include <mutex>

namespace mhf::ps2 {

namespace {

constexpr std::uint64_t kSector = 2048;
constexpr std::uint32_t kMostFiles = 1u << 20;

std::uint64_t round_up(std::uint64_t size) { return (size + kSector - 1) / kSector * kSector; }

std::uint32_t le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 | static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}

void put_le32(std::uint8_t* p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}

// The player's files, of which only the last ones read are open: a mod may have thousands, more than a system lets a
// program open.
class PlayerFiles {
public:
    // A number for read(). The file is not opened yet: with an antivirus, opening thousands of them takes minutes.
    std::size_t add(const std::filesystem::path& path) {
        paths_.push_back(path);
        return paths_.size() - 1;
    }
    bool read(std::size_t file, std::uint64_t offset, void* out, std::size_t size) {
        const std::lock_guard lock(mutex_);
        auto it = std::ranges::find(open_, file, &Open::file);
        if (it == open_.end()) {
            if (open_.size() == kMost) open_.pop_back();
            open_.push_front({file, std::ifstream(paths_[file], std::ios::binary)});
        } else {
            open_.splice(open_.begin(), open_, it);
        }
        std::ifstream& in = open_.front().in;
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset));
        return static_cast<bool>(in.read(static_cast<char*>(out), static_cast<std::streamsize>(size)));
    }

private:
    static constexpr std::size_t kMost = 32;
    struct Open {
        std::size_t file;
        std::ifstream in;
    };
    std::vector<std::filesystem::path> paths_; // complete before the first read
    std::mutex mutex_;
    std::list<Open> open_; // the last one read first
};

// What to put in a file: another one, or changes to the files inside it.
struct Change {
    std::filesystem::path file;
    std::map<std::uint32_t, Change> inside;
};

struct Work {
    std::vector<std::string>& problems;
    std::shared_ptr<PlayerFiles> files = std::make_shared<PlayerFiles>();
    std::size_t replaced = 0;
};

std::optional<Layout> open_file(const std::string& name, const std::filesystem::path& path, Work& work) {
    std::error_code error;
    const std::uint64_t size = std::filesystem::file_size(path, error);
    if (error) {
        work.problems.push_back(name + ": the mod's file cannot be read");
        return std::nullopt;
    }
    ++work.replaced;
    return Layout(std::make_shared<const Layout::Reader>([files = work.files, file = work.files->add(path)](std::uint64_t offset, void* out, std::size_t n) {
                      return files->read(file, offset, out, n);
                  }),
                  0, size);
}

std::optional<Layout> changed(const std::string& name, const Layout& unmodded, const Change& change, Work& work) {
    std::optional<Layout> whole; // another archive, which others change files of
    if (!change.file.empty()) {
        whole = open_file(name, change.file, work);
        if (!whole || change.inside.empty()) return whole;
    }
    const Layout& original = whole ? *whole : unmodded;

    // An AFS archive: "AFS\0", how many files, and where each is and its size.
    std::array<std::uint8_t, 8> head{};
    if (original.size() < head.size() || !original.read(0, head.data(), head.size()) || std::memcmp(head.data(), "AFS\0", 4) != 0) {
        work.problems.push_back(name + ": not an archive, it has no files inside");
        return whole;
    }
    const std::uint32_t count = le32(head.data() + 4);
    std::vector<std::uint8_t> table(std::size_t{count} * 8);
    if (count > kMostFiles || 8 + table.size() > original.size() || !original.read(8, table.data(), table.size())) {
        work.problems.push_back(name + ": the archive cannot be read");
        return whole;
    }

    // The game keeps only the sizes of an archive's files and works out where each one starts by adding up those before it,
    // so a file of another size moves all that follow.
    struct File {
        std::uint32_t number;
        std::uint64_t start, size, space; // `space`: up to where the next one starts, or the archive ends
    };
    std::vector<File> order;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t start = le32(&table[i * 8]);
        if (start != 0) order.push_back({i, start, le32(&table[i * 8 + 4]), 0});
    }
    std::ranges::stable_sort(order, {}, &File::start);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::uint64_t next = i + 1 < order.size() ? order[i + 1].start : original.size();
        order[i].space = next > order[i].start ? next - order[i].start : 0;
    }
    if (order.empty() || order.front().start < 8 + table.size() || order.back().start > original.size()) {
        work.problems.push_back(name + ": the archive cannot be read");
        return whole;
    }

    std::map<std::uint32_t, Layout> now;
    for (const auto& [number, inner] : change.inside) {
        const std::string inner_name = name + "/" + std::to_string(number);
        const auto file = std::ranges::find(order, number, &File::number);
        if (file == order.end()) {
            work.problems.push_back(inner_name + ": the archive has no file with that number");
        } else if (file->size > file->space) {
            work.problems.push_back(inner_name + ": it shares its place with another file");
        } else if (auto with = changed(inner_name, original.part(file->start, file->size), inner, work)) {
            now.emplace(number, std::move(*with));
        }
    }
    if (now.empty()) return whole;

    Layout out = original.part(0, order.front().start);
    for (const File& file : order) {
        std::uint8_t* const row = &table[std::size_t{file.number} * 8];
        if (out.size() > 0xffffffffu) {
            work.problems.push_back(name + ": too large with the mods' files in it");
            return whole;
        }
        put_le32(row, static_cast<std::uint32_t>(out.size()));
        const auto with = now.find(file.number);
        if (with == now.end()) {
            out.append(original.part(file.start, file.space));
            continue;
        }
        put_le32(row + 4, static_cast<std::uint32_t>(with->second.size()));
        out.append(with->second);
        out.grow(round_up(out.size()));
        const std::uint64_t used = std::min(round_up(file.size), file.space); // then what lies between it and the next one
        out.append(original.part(file.start + used, file.space - used));
    }

    // The list of the files' names, when there is one, comes after the last file. Its row is after the others, or right
    // before the first file.
    const std::uint64_t last = order.back().start + order.back().size;
    for (const std::uint64_t at : {8 + std::uint64_t{table.size()}, order.front().start - 8}) {
        std::array<std::uint8_t, 8> row{};
        if (at < 8 + table.size() || at + 8 > order.front().start || !original.read(at, row.data(), row.size())) continue;
        const std::uint64_t start = le32(row.data()), size = le32(row.data() + 4);
        if (size == 0 || start < last || start + size > original.size()) continue;
        put_le32(row.data(), static_cast<std::uint32_t>(start + out.size() - original.size()));
        out.put(at, Layout::bytes({row.begin(), row.end()}));
    }
    out.put(8, Layout::bytes(std::move(table)));
    return out;
}

} // namespace

// ---------------------------------------------------------------- Layout

Layout::Layout(Source source, std::uint64_t offset, std::uint64_t size) : size_(size) {
    if (size != 0) pieces_.push_back({0, size, std::move(source), offset});
}

Layout Layout::bytes(std::vector<std::uint8_t> data) {
    const std::uint64_t size = data.size();
    const auto held = std::make_shared<const std::vector<std::uint8_t>>(std::move(data));
    return {std::make_shared<const Reader>([held](std::uint64_t offset, void* out, std::size_t n) {
                std::memcpy(out, held->data() + offset, n);
                return true;
            }),
            0, size};
}

bool Layout::read(std::uint64_t offset, void* out, std::size_t size) const {
    if (offset > size_ || size > size_ - offset) return false;
    auto* to = static_cast<std::uint8_t*>(out);
    auto piece = std::ranges::upper_bound(pieces_, offset, {}, &Piece::at);
    while (size != 0) {
        const Piece& p = *std::prev(piece);
        const std::uint64_t skip = offset - p.at;
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(size, p.size - skip));
        if (p.source == nullptr) std::memset(to, 0, n);
        else if (!(*p.source)(p.offset + skip, to, n)) return false;
        to += n;
        offset += n;
        size -= n;
        ++piece;
    }
    return true;
}

Layout Layout::part(std::uint64_t offset, std::uint64_t size) const {
    Layout out;
    for (const Piece& p : pieces_) {
        const std::uint64_t from = std::max(p.at, offset), to = std::min(p.at + p.size, offset + size);
        if (from >= to) continue;
        out.pieces_.push_back({from - offset, to - from, p.source, p.offset + (from - p.at)});
    }
    out.size_ = size;
    return out;
}

void Layout::put(std::uint64_t offset, const Layout& with) {
    if (with.size() == 0) return;
    Layout out = part(0, offset);
    out.append(with);
    const std::uint64_t end = offset + with.size();
    out.append(part(end, size_ - end));
    *this = std::move(out);
}

void Layout::grow(std::uint64_t size) {
    if (size <= size_) return;
    pieces_.push_back({size_, size - size_, nullptr, 0});
    size_ = size;
}

void Layout::append(const Layout& more) {
    for (Piece p : more.pieces_) {
        p.at += size_;
        pieces_.push_back(std::move(p));
    }
    size_ += more.size_;
}

// ---------------------------------------------------------------- ModdedDisc

std::string disc_file_name(std::string_view text) {
    std::string out;
    bool numbers = false; // inside an archive
    while (!text.empty()) {
        const std::size_t slash = text.find_first_of("/\\");
        const std::string_view part = text.substr(0, slash);
        text = slash == std::string_view::npos ? std::string_view{} : text.substr(slash + 1);
        if (part.empty()) continue;
        if (part == "." || part == "..") return {};
        if (!out.empty()) out += '/';
        std::uint32_t number = 0;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), number);
        numbers = !out.empty() && error == std::errc{} && end == part.data() + part.size();
        if (numbers) {
            out += std::to_string(number);
        } else {
            for (const char c : part) out += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    return out;
}

bool disc_has(const Layout::Reader& disc, const ModdedDisc::Find& find, const std::string& path) {
    std::size_t end = path.size();
    std::optional<ModdedDisc::Entry> entry;
    while (end != std::string::npos && end != 0 && !(entry = find(path.substr(0, end)))) end = path.rfind('/', end - 1);
    if (!entry) return false;
    std::uint64_t start = entry->sector * kSector, size = entry->size;
    for (std::string_view rest = std::string_view(path).substr(end); !rest.empty();) {
        rest.remove_prefix(1);
        const std::string_view part = rest.substr(0, rest.find('/'));
        rest.remove_prefix(part.size());
        std::uint32_t number = 0;
        const auto [stop, error] = std::from_chars(part.data(), part.data() + part.size(), number);
        std::array<std::uint8_t, 8> head{}, row{};
        if (error != std::errc{} || stop != part.data() + part.size() || size < 8 || !disc(start, head.data(), 8) || std::memcmp(head.data(), "AFS\0", 4) != 0 ||
            number >= le32(head.data() + 4) || !disc(start + 8 + std::uint64_t{number} * 8, row.data(), 8)) {
            return false;
        }
        if (le32(row.data()) == 0) return false; // a number with no file
        start += le32(row.data());
        size = le32(row.data() + 4);
    }
    return true;
}

std::map<std::string, std::filesystem::path> files_for_disc(const std::filesystem::path& folder) {
    std::map<std::string, std::filesystem::path> out;
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        std::string name;
        bool archive = false;
        for (const auto& part : it->path().lexically_relative(folder)) {
            const std::u8string text = (archive ? part.stem() : part).generic_u8string();
            name += (name.empty() ? "" : "/") + std::string(text.begin(), text.end());
            const std::string lower = disc_file_name(name);
            archive = archive || lower.ends_with(".bin") || lower.ends_with(".afs");
        }
        if (name = disc_file_name(name); !name.empty()) out[name] = it->path();
    }
    return out;
}

std::optional<ModdedDisc> ModdedDisc::open(Layout::Reader disc, std::uint64_t size, const Find& find,
                                           const std::map<std::string, std::filesystem::path>& files, std::vector<std::string>& problems) {
    ModdedDisc out;
    const Layout original(std::make_shared<const Layout::Reader>(std::move(disc)), 0, size);
    out.disc_ = original;
    Work work{problems, std::make_shared<PlayerFiles>()};

    // The file of the disc is the longest start of the path that it has; the numbers after it go into archives.
    std::map<std::string, Change> changes;
    for (const auto& [path, file] : files) {
        const std::string name = disc_file_name(path);
        std::size_t end = name.size();
        while (end != std::string::npos && end != 0 && !find(name.substr(0, end))) end = name.rfind('/', end - 1);
        if (end == std::string::npos || end == 0) {
            problems.push_back(path + ": not on the disc");
            continue;
        }
        Change* at = &changes[name.substr(0, end)];
        bool good = true;
        for (std::string_view rest = std::string_view(name).substr(end); !rest.empty();) {
            rest.remove_prefix(1);
            const std::string_view part = rest.substr(0, rest.find('/'));
            rest.remove_prefix(part.size());
            std::uint32_t number = 0;
            const auto [stop, error] = std::from_chars(part.data(), part.data() + part.size(), number);
            good = good && error == std::errc{} && stop == part.data() + part.size();
            if (!good) break;
            at = &at->inside[number];
        }
        if (good) at->file = file;
        else problems.push_back(path + ": files inside an archive go by their number");
    }

    for (const auto& [name, change] : changes) {
        const std::optional<Entry> entry = find(name);
        if (!entry || entry->sector * kSector > size || entry->size > size - entry->sector * kSector) {
            problems.push_back(name + ": the disc image is damaged there");
            continue;
        }
        const std::uint64_t start = entry->sector * kSector;
        const std::optional<Layout> now = changed(name, original.part(start, entry->size), change, work);
        if (!now) continue;
        Entry placed{entry->sector, now->size()};
        if (now->size() > round_up(entry->size)) {
            out.disc_.grow(round_up(out.disc_.size()));
            placed.sector = out.disc_.size() / kSector;
            out.disc_.append(*now);
            out.disc_.grow(round_up(out.disc_.size()));
        } else {
            out.disc_.put(start, *now);
        }
        out.entries_[name] = placed;
    }
    out.replaced_ = work.replaced;
    if (out.entries_.empty()) return std::nullopt;
    return out;
}

} // namespace mhf::ps2
