// Tests a DATA.BIN with the player's files in it, over made-up containers and tables (no game data).

#include "modded_archive.hpp"

#include "check.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <random>

using namespace mhf::mhfu;
namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kBlock = DataBin::kBlockSize;
using Bytes = std::vector<std::uint8_t>;

void put_le32(Bytes& v, std::size_t offset, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) v[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

SubstitutionTable make_table(unsigned seed) {
    SubstitutionTable table{};
    std::iota(table.begin(), table.end(), std::uint8_t{0});
    std::mt19937 rng{seed};
    std::shuffle(table.begin(), table.end(), rng);
    return table;
}

Bytes text(std::size_t size, char first) {
    Bytes out(size);
    for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint8_t>(first + static_cast<char>(i % 7));
    return out;
}

// The files one after another; the ones in `plain` are stored as they are in a scrambled container, as movies are.
Bytes build(const std::vector<Bytes>& files, const std::optional<SubstitutionTable>& table, std::uint32_t plain) {
    Bytes header(kBlock, 0), out(kBlock, 0);
    std::uint32_t block = 1;
    std::size_t pair = (files.size() + 1) * 4;
    for (std::uint32_t id = 0; id < files.size(); ++id) {
        put_le32(header, id * 4, block);
        Bytes file = files[id];
        if (file.size() % kBlock != 0) {
            put_le32(header, pair, id);
            put_le32(header, pair + 4, static_cast<std::uint32_t>(file.size()));
            pair += 8;
            file.resize((file.size() / kBlock + 1) * kBlock, 0);
        }
        const auto blocks = static_cast<std::uint32_t>(file.size() / kBlock);
        if (table && id != plain) scramble(file, *table, block);
        out.insert(out.end(), file.begin(), file.end());
        block += blocks;
    }
    put_le32(header, files.size() * 4, block);
    if (table) scramble(header, *table, 0);
    std::copy(header.begin(), header.end(), out.begin());
    return out;
}

DataBin::Reader reader_of(const Bytes& bytes) {
    return [&bytes](std::uint64_t offset, std::size_t size) {
        if (offset + size > bytes.size()) throw std::out_of_range("read past the archive");
        return Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                     bytes.begin() + static_cast<std::ptrdiff_t>(offset + size));
    };
}

fs::path write(const fs::path& folder, const char* name, const Bytes& bytes) {
    const fs::path path = folder / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                                static_cast<std::streamsize>(bytes.size()));
    return path;
}

// Finds and reads a file as the games do: its exact size from the pairs, or up to where the next file starts.
Bytes as_the_game(ModdedArchive& archive, const std::optional<SubstitutionTable>& table, std::uint32_t id,
                  std::uint32_t count, bool plain) {
    Bytes header = archive.read(0, kBlock);
    if (table) unscramble(header, *table, 0);
    const auto word = [&](std::size_t i) {
        std::uint32_t w = 0;
        std::memcpy(&w, header.data() + i * 4, 4);
        return w;
    };
    const std::uint32_t first = word(id);
    std::uint32_t size = (word(id + 1) - first) * kBlock;
    for (std::size_t i = count + 1; i + 1 < kBlock / 4 && word(i + 1) != 0; i += 2) {
        if (word(i) == id) size = word(i + 1);
    }
    Bytes out;
    // In odd pieces, so that reads start inside words and cross files' ends.
    for (std::uint32_t done = 0; done < size;) {
        const std::uint32_t part = std::min<std::uint32_t>(size - done, 1021);
        const Bytes piece = archive.read(static_cast<std::uint64_t>(first) * kBlock + done, part);
        out.insert(out.end(), piece.begin(), piece.end());
        done += part;
    }
    if (table && !plain) {
        out.resize((out.size() + 3) & ~std::size_t{3}, 0);
        const Bytes whole = archive.read(static_cast<std::uint64_t>(first) * kBlock, out.size());
        out = whole;
        unscramble(out, *table, first);
        out.resize(size);
    }
    return out;
}

} // namespace

int main() {
    const fs::path folder = fs::temp_directory_path() / "mhf_test_modded_archive";
    fs::remove_all(folder);
    fs::create_directories(folder);

    { // Starting inside a file gives the same bytes as going through it from the start.
        const auto table = make_table(5);
        for (const std::uint32_t seed : {0u, 7u, 0x10000u, 0x9FFFFu}) {
            Bytes whole = text(300000, 'a');
            const Bytes original = whole;
            scramble(whole, table, seed);
            Bytes tail(whole.begin() + 270000, whole.end());
            unscramble(tail, table, seed, 270000 / 4);
            MHF_CHECK(std::equal(tail.begin(), tail.end(), original.begin() + 270000));
        }
    }

    Bytes overlay = text(kBlock, 'o');
    std::memcpy(overlay.data(), "MWo3", 4);
    // 0 exact, 1-2-3 whole blocks, 4 exact, 5 stored plain, 6 code, 7 whole blocks (the last one).
    const std::vector<Bytes> files{text(100, 'a'),          text(kBlock, 'b'),      text(2 * kBlock, 'c'),
                                   text(kBlock, 'd'),       text(kBlock + 9, 'e'),  text(9 * kBlock + 5, 'f'),
                                   overlay,                 text(kBlock, 'h')};
    constexpr std::uint32_t kPlain = 5;
    const auto count = static_cast<std::uint32_t>(files.size());

    for (const bool scrambled : {true, false}) {
        const std::optional<SubstitutionTable> table =
            scrambled ? std::optional<SubstitutionTable>(make_table(9)) : std::nullopt;
        const std::vector<SubstitutionTable> candidates{make_table(1), make_table(9)};
        const Bytes container = build(files, table, kPlain);
        const std::uint64_t end = container.size() + 5 * kBlock; // another file of the disc follows the archive
        const auto check = [&](const std::map<std::uint32_t, Bytes>& changes, bool grows) {
            std::map<std::uint32_t, fs::path> paths;
            for (const auto& [id, bytes] : changes) paths[id] = write(folder, std::to_string(id).c_str(), bytes);
            std::vector<std::string> problems;
            auto archive = ModdedArchive::open(reader_of(container), container.size(), end, candidates, paths, problems);
            MHF_CHECK(archive.has_value());
            MHF_CHECK(problems.empty());
            if (!archive) return;
            MHF_CHECK(archive->replaced() == changes.size());
            MHF_CHECK(grows ? archive->size() > end : archive->size() == container.size());
            for (std::uint32_t id = 0; id < count; ++id) {
                const auto it = changes.find(id);
                Bytes expected = it != changes.end() ? it->second : files[id];
                const Bytes got = as_the_game(*archive, table, id, count, id == kPlain);
                // A file without an exact size reads up to the end of its blocks, with zeros after it.
                if (files[id].size() % kBlock == 0) {
                    MHF_CHECK(got.size() >= expected.size() && got.size() % kBlock == 0);
                    expected.resize(got.size(), 0);
                }
                MHF_CHECK(got == expected);
            }
        };
        check({{0, text(2000, 'A')}}, false);                             // fits where it was
        check({{2, text(50, 'A')}}, false);                               // shorter, without an exact size
        check({{0, text(3 * kBlock + 1, 'A')}}, true);                    // grows alone
        check({{2, text(4 * kBlock + 1, 'A')}}, true);                    // grows with its neighbours
        check({{4, text(9000, 'A')}, {5, text(30 * kBlock, 'B')}}, true); // one of them stored plain
        check({{7, text(5 * kBlock + 3, 'A')}}, true);                    // the last file
        check({{1, text(9 * kBlock, 'A')}, {3, text(10, 'B')}, {7, text(3 * kBlock, 'C')}}, true);

        // What cannot be replaced is left alone, and said.
        std::vector<std::string> problems;
        const std::map<std::uint32_t, fs::path> bad{{6, write(folder, "6", text(100, 'x'))},
                                                    {99, folder / "6"},
                                                    {1, folder / "missing"}};
        MHF_CHECK(!ModdedArchive::open(reader_of(container), container.size(), end, candidates, bad, problems));
        MHF_CHECK(problems.size() == 3);
    }
    fs::remove_all(folder);
    return mhf::test::finish("test_modded_archive");
}
