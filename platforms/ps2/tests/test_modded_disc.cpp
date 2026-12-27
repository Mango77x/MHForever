// A disc with mods' files in it (tools/modded_disc.*): every read must give what a disc made again would.

#include "modded_disc.hpp"

#include "check.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace mhf::ps2;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

std::mt19937 rng(7);

Bytes noise(std::size_t size) {
    Bytes out(size);
    for (auto& b : out) b = static_cast<std::uint8_t>(rng());
    return out;
}

void put32(Bytes& b, std::size_t at, std::size_t v) {
    for (std::size_t i = 0; i < 4; ++i) b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
}

std::uint32_t get32(const Bytes& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

std::size_t round_up(std::size_t size) { return (size + 2047) / 2048 * 2048; }

// The files' names come after them, with their row right before the first file.
Bytes names(std::size_t files) { return Bytes(files * 48, static_cast<std::uint8_t>(0xA0 + files % 16)); }

Bytes archive(const std::vector<Bytes>& files) {
    Bytes out(round_up(8 + files.size() * 8 + 8));
    const std::size_t row = out.size() - 8;
    std::memcpy(out.data(), "AFS\0", 4);
    put32(out, 4, files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        put32(out, 8 + i * 8, out.size());
        put32(out, 12 + i * 8, files[i].size());
        out.insert(out.end(), files[i].begin(), files[i].end());
        out.resize(round_up(out.size()));
    }
    const Bytes list = names(files.size());
    put32(out, row, out.size());
    put32(out, row + 4, list.size());
    out.insert(out.end(), list.begin(), list.end());
    return out;
}

// File `n` of an archive, as the game finds it: by adding up the sizes of the ones before it.
Bytes inside(const Bytes& a, std::size_t n) {
    MHF_CHECK(a.size() > 8 && std::memcmp(a.data(), "AFS\0", 4) == 0 && n < get32(a, 4));
    const std::size_t at = get32(a, 8 + n * 8), size = get32(a, 12 + n * 8);
    std::size_t added = get32(a, 8);
    for (std::size_t i = 0; i < n; ++i) added += round_up(get32(a, 12 + i * 8));
    MHF_CHECK(at == added);
    const std::size_t list = get32(a, get32(a, 8) - 8), length = get32(a, get32(a, 8) - 4);
    MHF_CHECK(list + length <= a.size() && Bytes(a.begin() + static_cast<std::ptrdiff_t>(list), a.begin() + static_cast<std::ptrdiff_t>(list + length)) == names(get32(a, 4)));
    MHF_CHECK(at + size <= a.size());
    return {a.begin() + static_cast<std::ptrdiff_t>(at), a.begin() + static_cast<std::ptrdiff_t>(at + size)};
}

struct Fixture {
    fs::path folder = fs::temp_directory_path() / ("mhf_modded_disc" + std::to_string(std::random_device{}()));
    std::vector<Bytes> small{noise(500), noise(2048), noise(5000)}, files{noise(3000), {}, noise(10), noise(4096)};
    Bytes readme = noise(100), data, disc;

    Fixture() {
        fs::remove_all(folder);
        fs::create_directories(folder);
        files[1] = archive(small);
        data = archive({archive(files), noise(700)});
        disc = noise(2048 * 4);
        std::copy(readme.begin(), readme.end(), disc.begin() + 2048);
        disc.insert(disc.end(), data.begin(), data.end());
        disc.resize((disc.size() + 2047) / 2048 * 2048);
    }
    ~Fixture() { fs::remove_all(folder); }

    fs::path file(const std::string& name, const Bytes& bytes) const {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return folder / name;
    }

    [[nodiscard]] std::optional<ModdedDisc::Entry> find(const std::string& path) const {
        if (path == "readme.txt") return ModdedDisc::Entry{1, readme.size()};
        if (path == "data.bin") return ModdedDisc::Entry{4, data.size()};
        return std::nullopt;
    }

    std::optional<ModdedDisc> open(const std::map<std::string, fs::path>& changes, std::vector<std::string>& problems) const {
        return ModdedDisc::open(
            [this](std::uint64_t offset, void* out, std::size_t size) {
                if (offset + size > disc.size()) return false;
                std::memcpy(out, disc.data() + offset, size);
                return true;
            },
            disc.size(), [this](const std::string& path) { return find(path); }, changes, problems);
    }

    // A whole file of the modded disc, read in pieces of any size.
    [[nodiscard]] Bytes whole(const ModdedDisc& modded, const std::string& path) const {
        const auto it = modded.entries().find(path);
        const ModdedDisc::Entry entry = it != modded.entries().end() ? it->second : *find(path);
        Bytes out(entry.size);
        for (std::size_t at = 0; at < out.size();) {
            const std::size_t n = std::min<std::size_t>(out.size() - at, 1 + rng() % 6000);
            MHF_CHECK(modded.read(entry.sector * 2048 + at, out.data() + at, n));
            at += n;
        }
        return out;
    }
};

void check_all(const Fixture& f, const ModdedDisc& modded, const std::vector<Bytes>& files, const std::vector<Bytes>& small) {
    const Bytes data = f.whole(modded, "data.bin");
    const Bytes first = inside(data, 0);
    MHF_CHECK(inside(data, 1) == inside(f.data, 1));
    for (const std::size_t i : {0u, 2u, 3u}) MHF_CHECK(inside(first, i) == files[i]);
    const Bytes nested = inside(first, 1);
    for (std::size_t i = 0; i < small.size(); ++i) MHF_CHECK(inside(nested, i) == small[i]);
}

} // namespace

int main() {
    MHF_CHECK(disc_file_name("DATA.BIN\\0/00123") == "data.bin/0/123");
    MHF_CHECK(disc_file_name("/IOP/Sound.IRX") == "iop/sound.irx");
    MHF_CHECK(disc_file_name("a/../b").empty());

    Fixture f;
    std::vector<std::string> problems;

    { // the same size, smaller, larger within its room
        auto files = f.files;
        files[0] = noise(3000);
        files[2] = noise(2048);
        files[3] = noise(1);
        const auto modded = f.open({{"DATA.BIN/0/0", f.file("a", files[0])}, {"data.bin/0/2", f.file("b", files[2])}, {"DATA.BIN/0/003", f.file("c", files[3])}}, problems);
        MHF_CHECK(modded && problems.empty() && modded->replaced() == 3 && modded->size() == f.disc.size());
        check_all(f, *modded, files, f.small);
        Bytes untouched(f.disc.size());
        MHF_CHECK(modded->read(0, untouched.data(), 2048 * 4) && std::equal(f.disc.begin(), f.disc.begin() + 2048 * 4, untouched.begin()));
        MHF_CHECK(!modded->read(f.disc.size() - 1, untouched.data(), 2));
    }
    { // larger than its room, at every depth, and next to ones that fit
        auto files = f.files;
        auto small = f.small;
        files[2] = noise(9000);
        files[3] = noise(100);
        small[0] = noise(30000);
        small[2] = noise(4000);
        const auto modded = f.open({{"DATA.BIN/0/2", f.file("a", files[2])}, {"DATA.BIN/0/3", f.file("b", files[3])}, {"DATA.BIN/0/1/0", f.file("c", small[0])}, {"DATA.BIN/0/1/2", f.file("d", small[2])}}, problems);
        MHF_CHECK(modded && problems.empty() && modded->replaced() == 4 && modded->size() > f.disc.size());
        check_all(f, *modded, files, small);
    }
    { // a file of the disc itself, and an empty one
        const Bytes text = noise(5000);
        const auto modded = f.open({{"README.TXT", f.file("a", text)}, {"DATA.BIN/0/0", f.file("b", {})}}, problems);
        MHF_CHECK(modded && problems.empty() && f.whole(*modded, "readme.txt") == text);
        auto files = f.files;
        files[0].clear();
        check_all(f, *modded, files, f.small);
    }
    { // an archive replaced whole, and one of the files in the new one by another mod
        auto files = f.files;
        std::vector<Bytes> small{noise(10), noise(20), noise(9000)};
        const auto whole_one = f.file("a", archive(small));
        small[1] = noise(7000);
        const auto modded = f.open({{"DATA.BIN/0/1", whole_one}, {"DATA.BIN/0/1/1", f.file("b", small[1])}}, problems);
        MHF_CHECK(modded && problems.empty());
        check_all(f, *modded, files, small);
    }
    { // more files than a system lets a program open
        std::vector<Bytes> many(3000);
        for (auto& m : many) m = noise(1 + rng() % 50);
        Fixture big;
        big.data = archive({archive(many), noise(5)});
        big.disc.resize(2048 * 4);
        big.disc.insert(big.disc.end(), big.data.begin(), big.data.end());
        big.disc.resize((big.disc.size() + 2047) / 2048 * 2048);
        std::map<std::string, fs::path> changes;
        for (std::size_t i = 0; i < many.size(); ++i) {
            many[i] = noise(1 + rng() % 5000);
            changes["DATA.BIN/0/" + std::to_string(i)] = big.file("m" + std::to_string(i), many[i]);
        }
        const auto modded = big.open(changes, problems);
        MHF_CHECK(modded && problems.empty() && modded->replaced() == many.size());
        const Bytes first = inside(big.whole(*modded, "data.bin"), 0);
        for (std::size_t i = 0; i < many.size(); ++i) MHF_CHECK(inside(first, i) == many[i]);
    }
    { // what the disc has, and a mod's folder laid out as the disc
        const Layout::Reader disc = [&f](std::uint64_t offset, void* out, std::size_t size) {
            if (offset + size > f.disc.size()) return false;
            std::memcpy(out, f.disc.data() + offset, size);
            return true;
        };
        const auto has = [&](const char* path) { return disc_has(disc, [&f](const std::string& p) { return f.find(p); }, path); };
        MHF_CHECK(has("readme.txt") && has("data.bin") && has("data.bin/0/3") && has("data.bin/0/1/2"));
        MHF_CHECK(!has("data.bin/0/4") && !has("data.bin/0/0/0") && !has("data.bin/x") && !has("other.txt") && !has("readme.txt/0"));
        fs::create_directories(f.folder / "disc/DATA.BIN/0/1");
        f.file("disc/README.TXT", {1});
        f.file("disc/DATA.BIN/0/0012.tm2", {1});
        f.file("disc/DATA.BIN/0/1/2", {1});
        const auto found = files_for_disc(f.folder / "disc");
        MHF_CHECK(found.size() == 3 && found.contains("readme.txt") && found.contains("data.bin/0/12") && found.contains("data.bin/0/1/2"));
    }
    { // what cannot be done is said, and the rest works
        auto files = f.files;
        files[2] = noise(20);
        const auto modded = f.open({{"DATA.BIN/0/99", f.file("a", {1})}, {"DATA.BIN/0/0/1", f.file("b", {1})}, {"NOT.BIN/1", f.file("c", {1})}, {"DATA.BIN/0/x", f.file("d", {1})},
                                    {"DATA.BIN/0/3", f.folder / "missing"}, {"DATA.BIN/0/2", f.file("e", files[2])}}, problems);
        MHF_CHECK(modded && problems.size() == 5 && modded->replaced() == 1);
        check_all(f, *modded, files, f.small);
        problems.clear();
        MHF_CHECK(!f.open({{"NOT.BIN", f.folder / "e"}}, problems) && problems.size() == 1);
    }
    return 0;
}
