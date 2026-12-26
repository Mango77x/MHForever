// The savedata HLE end to end on a Runtime without a program: a save goes out the way a PSP writes it (the data file
// encrypted with the game's key, the hashes in PARAM.SFO) and loads back; saves made earlier in plain form still load;
// a save whose hash does not match is loaded as PPSSPP loads it, with a copy kept aside. The "game" here is synthetic
// (its key is made up).

#include "hle.hpp"
#include "savedata_write.hpp"

#include "save_crypto/save_crypto.hpp"

#include "check.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;
using mhf::psp::Runtime;
using mhf::psp::RuntimeOptions;
namespace sc = pokke::save_crypto;

constexpr std::uint32_t kParams = 0x08A00000u, kBuffer = 0x08B00000u, kIcon = 0x08C00000u;
// SceUtilitySavedataParam offsets (the same ones the HLE uses).
constexpr std::uint32_t kMode = 0x30, kGameName = 0x3C, kSaveName = 0x4C, kFileName = 0x64, kDataBuf = 0x74, kDataBufSize = 0x78,
                        kDataSize = 0x7C, kSfoTitle = 0x80, kSfoSavedataTitle = 0x100, kResult = 0x1C, kKey = 0x5DC;
constexpr std::uint32_t kIcon0 = 0x584, kSaveAccess = 0x80110385u, kMcAccess = 0x80110325u;
enum : std::uint32_t { kAutoLoad = 0, kAutoSave = 1, kWriteData = 18 };

// Inject each failure independently, including a write that only fails on flush or close.
enum class Failure { none, write, flush, close };
struct TestStream {
    Failure fail_at;
    bool failed = false;
    bool flushed = false;
    bool closed = false;

    void write(const char *, std::streamsize) { failed |= fail_at == Failure::write; }
    void flush() {
        flushed = true;
        failed |= fail_at == Failure::flush;
    }
    void close() {
        closed = true;
        failed |= fail_at == Failure::close;
    }
    explicit operator bool() const { return !failed; }
};

bool has_staging_files(const fs::path &directory) {
    return std::ranges::any_of(fs::directory_iterator(directory), [](const auto &entry) {
        return entry.path().filename().string().starts_with(".mhf-write-");
    });
}

std::vector<std::uint8_t> read_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void write_file(const fs::path &path, const std::vector<std::uint8_t> &bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void put_text(Runtime &rt, std::uint32_t address, const std::string &text) {
    for (std::size_t i = 0; i <= text.size(); ++i) rt.memory().store8(address + static_cast<std::uint32_t>(i), i < text.size() ? static_cast<std::uint8_t>(text[i]) : 0);
}

// A request like the game's: whole data file in one call, with or without a key.
void prepare(Runtime &rt, std::uint32_t mode, const std::vector<std::uint8_t> &data, const sc::Block *key) {
    auto &m = rt.memory();
    for (std::uint32_t i = 0; i < 0x600; i += 4) m.store32(kParams + i, 0);
    m.store32(kParams, 0x600); // size of the structure
    m.store32(kParams + kMode, mode);
    put_text(rt, kParams + kGameName, "ULES01213");
    put_text(rt, kParams + kSaveName, "<>");
    put_text(rt, kParams + kFileName, "MHP2NDG.BIN");
    put_text(rt, kParams + kSfoTitle, "Test Game");
    put_text(rt, kParams + kSfoSavedataTitle, "Game Data");
    m.store32(kParams + kDataBuf, kBuffer);
    m.store32(kParams + kDataBufSize, 0x20000);
    m.store32(kParams + kDataSize, static_cast<std::uint32_t>(data.size()));
    if (mode == kAutoSave || mode == kWriteData) m.copy_in(kBuffer, data);
    if (key != nullptr) {
        for (std::uint32_t i = 0; i < 16; ++i) m.store8(kParams + kKey + i, (*key)[i]);
    }
}

std::vector<std::uint8_t> loaded(Runtime &rt) {
    const std::uint32_t size = rt.memory().load32(kParams + kDataSize);
    std::vector<std::uint8_t> out(size);
    if (size != 0) rt.memory().copy_out(kBuffer, out);
    return out;
}

} // namespace

int main() {
    const std::uint8_t sample[] = {1, 2, 3};
    for (const auto failure : {Failure::none, Failure::write, Failure::flush, Failure::close}) {
        TestStream stream{failure};
        MHF_CHECK(mhf::psp::hle::savedata::write_and_close(stream, sample) == (failure == Failure::none));
        MHF_CHECK(stream.flushed && stream.closed);
    }

    const fs::path stick = fs::temp_directory_path() / "mhf_test_hle_savedata";
    fs::remove_all(stick);
    RuntimeOptions options;
    options.memstick_root = stick;
    Runtime rt(options);

    std::vector<std::uint8_t> payload(100000);
    for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<std::uint8_t>(i * 13 + 5);
    const sc::Block key = {0x4a, 0x1f, 0xf3, 0x59, 0xae, 0xb6, 0xef, 0xf8, 0x1c, 0xa8, 0xcb, 0x23, 0xbc, 0xa5, 0x7b, 0xb3};
    const fs::path folder = stick / "PSP" / "SAVEDATA" / "ULES01213";

    // A save with the game's key is written encrypted, signed, and loads back.
    prepare(rt, kAutoSave, payload, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
    const auto file = read_file(folder / "MHP2NDG.BIN");
    const auto sfo = read_file(folder / "PARAM.SFO");
    MHF_CHECK(file.size() == payload.size() + 16);
    MHF_CHECK(!std::equal(payload.begin(), payload.end(), file.begin() + 16)); // not stored as it is
    MHF_CHECK(sc::params_flags(sfo) == 0x41);                                   // mode 5, as PPSSPP writes it
    MHF_CHECK(sc::stored_file_hash(sfo, "MHP2NDG.BIN") == sc::file_hash(file, key, 5));
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
    MHF_CHECK(loaded(rt) == payload);

    // Saving again keeps the earlier generation aside (outside the folders a game lists).
    auto second = payload;
    second[0] ^= 0xFF;
    prepare(rt, kAutoSave, second, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
    MHF_CHECK(fs::is_regular_file(stick / "PSP" / "SAVEDATA" / ".previous" / "ULES01213" / "MHP2NDG.BIN"));
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == second);

    // A save editor writes the data file again (with the game's key) and leaves the PARAM.SFO's old hash: it loads, as
    // in PPSSPP, and the folder as it was is kept aside once.
    const fs::path unverified = stick / "PSP" / "SAVEDATA" / ".previous" / "ULES01213.unverified";
    {
        const auto signed_sfo = read_file(folder / "PARAM.SFO");
        auto edited = second;
        edited[1] ^= 0x55;
        const sc::Block seed{};
        write_file(folder / "MHP2NDG.BIN", sc::encrypt(edited, key, 5, seed).bytes);
        MHF_CHECK(read_file(folder / "PARAM.SFO") == signed_sfo);
        prepare(rt, kAutoLoad, {}, &key);
        MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == edited);
        MHF_CHECK(read_file(unverified / "MHP2NDG.BIN") == read_file(folder / "MHP2NDG.BIN"));
        MHF_CHECK(read_file(unverified / "PARAM.SFO") == signed_sfo);
        // The copy is made once: a second load does not replace it with a later file.
        auto later = read_file(folder / "MHP2NDG.BIN");
        later[200] ^= 1;
        write_file(folder / "MHP2NDG.BIN", later);
        prepare(rt, kAutoLoad, {}, &key);
        MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
        MHF_CHECK(read_file(unverified / "MHP2NDG.BIN") != later);
    }
    // Another key (another game's or region's save) also loads, as in PPSSPP; what it holds is the game's to judge.
    sc::Block other = key;
    other[0] ^= 1;
    prepare(rt, kAutoLoad, {}, &other);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) != second);
    // A file too short to hold an encrypted file's header is still refused.
    write_file(folder / "MHP2NDG.BIN", std::vector<std::uint8_t>(8, 0));
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0x80110306u);

    // Without a key the save is plain (nothing to encrypt with), and a plain file replacing an encrypted one clears the
    // PARAM.SFO's encryption fields so the pair stays consistent; both read back.
    prepare(rt, kAutoSave, payload, nullptr);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
    MHF_CHECK(read_file(folder / "MHP2NDG.BIN") == payload);
    MHF_CHECK(!sc::params_flags(read_file(folder / "PARAM.SFO")).value_or(0));
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == payload);

    // And an encrypted save over a plain one works the same way round.
    prepare(rt, kAutoSave, second, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
    MHF_CHECK(sc::params_flags(read_file(folder / "PARAM.SFO")) == 0x41);
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == second);

    const fs::path data_path = folder / "MHP2NDG.BIN", sfo_path = folder / "PARAM.SFO";
    const auto existing_data = read_file(data_path), existing_sfo = read_file(sfo_path);

    // A blocked SFO must leave the existing encrypted data untouched. The write-data path also reports its own error.
    const auto held_sfo = folder / "held-sfo";
    fs::rename(sfo_path, held_sfo);
    fs::create_directory(sfo_path);
    prepare(rt, kAutoSave, payload, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == kSaveAccess);
    MHF_CHECK(rt.memory().load32(kParams + kResult) == kSaveAccess);
    prepare(rt, kWriteData, payload, nullptr);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == kMcAccess);
    MHF_CHECK(rt.memory().load32(kParams + kResult) == kMcAccess);
    MHF_CHECK(read_file(data_path) == existing_data && fs::is_directory(sfo_path));
    MHF_CHECK(!has_staging_files(folder));
    fs::remove(sfo_path);
    fs::rename(held_sfo, sfo_path);

#ifdef _WIN32
    // Keep an existing file open for reading without delete sharing to force a real replacement failure.
    for (const auto &locked_path : {sfo_path, data_path}) {
        const HANDLE held = CreateFileW(locked_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        MHF_CHECK(held != INVALID_HANDLE_VALUE);
        if (held == INVALID_HANDLE_VALUE) continue;
        prepare(rt, kAutoSave, payload, nullptr);
        const auto result = mhf::psp::hle::execute_savedata(rt, kParams);
        MHF_CHECK(CloseHandle(held) != 0);
        MHF_CHECK(result == kSaveAccess);
        MHF_CHECK(read_file(sfo_path) == existing_sfo && read_file(data_path) == existing_data);
        MHF_CHECK(!has_staging_files(folder));
    }
#endif

    // A failed data rename restores the old SFO, even if the request would have turned off encryption.
    const auto blocked_data = folder / "BLOCKED.BIN";
    fs::create_directory(blocked_data);
    for (const auto mode : {kAutoSave, kWriteData}) {
        prepare(rt, mode, payload, nullptr);
        put_text(rt, kParams + kFileName, "BLOCKED.BIN");
        MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == (mode == kAutoSave ? kSaveAccess : kMcAccess));
        MHF_CHECK(fs::is_directory(blocked_data));
        MHF_CHECK(read_file(sfo_path) == existing_sfo && read_file(data_path) == existing_data);
        MHF_CHECK(!has_staging_files(folder));
    }
    fs::remove(blocked_data);
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == second);

    // A requested icon is saved on success. A blocked icon does not invalidate the data/SFO pair.
    const auto icon_path = folder / "ICON0.PNG";
    const std::vector<std::uint8_t> icon(std::begin(sample), std::end(sample));
    for (const bool blocked : {false, true}) {
        if (blocked) {
            fs::remove(icon_path);
            fs::create_directory(icon_path);
        }
        prepare(rt, kAutoSave, second, &key);
        auto &m = rt.memory();
        m.copy_in(kIcon, icon);
        m.store32(kParams + kIcon0, kIcon);
        m.store32(kParams + kIcon0 + 4, static_cast<std::uint32_t>(icon.size()));
        m.store32(kParams + kIcon0 + 8, static_cast<std::uint32_t>(icon.size()));
        MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
        MHF_CHECK(blocked ? fs::is_directory(icon_path) : read_file(icon_path) == icon);
        MHF_CHECK(!has_staging_files(folder));
    }
    fs::remove(icon_path);
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == second);

    // Write-data still strips stale encryption metadata and keeps the remaining SFO fields.
    prepare(rt, kWriteData, payload, nullptr);
    put_text(rt, kParams + kSfoTitle, "Unchanged title");
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
    MHF_CHECK(read_file(data_path) == payload);
    MHF_CHECK(!sc::params_flags(read_file(sfo_path)).value_or(0));
    prepare(rt, kAutoLoad, {}, &key);
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == payload);
    MHF_CHECK(rt.memory().load8(kParams + kSfoTitle) == 'T'); // "Test Game" from the last full save.

    // If the slot had no SFO to restore, remove the new one when the data cannot be published.
    const auto fresh = folder.parent_path() / "ULES01213FRESH";
    fs::create_directories(fresh / "MHP2NDG.BIN");
    prepare(rt, kAutoSave, payload, &key);
    put_text(rt, kParams + kSaveName, "FRESH");
    MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == kSaveAccess);
    MHF_CHECK(!fs::exists(fresh / "PARAM.SFO") && !has_staging_files(fresh));

    // GETSIZE (mode 22) answers how much space is still missing beyond the free space: nothing for files that fit, the
    // difference for files that do not. Freedom Unite's data install (183 files, about 580 MB) stops at "not enough free
    // space" on anything but 0.
    {
        constexpr std::uint32_t kSizeInfo = 0x5FC, kInfo = 0x08A01000u, kEntries = 0x08A02000u;
        const auto get_size = [&](std::uint64_t file_bytes, std::uint32_t files) {
            prepare(rt, 22, {}, nullptr);
            put_text(rt, kParams + kGameName, "ULES01213DAT");
            put_text(rt, kParams + kSaveName, "");
            auto &m = rt.memory();
            for (std::uint32_t i = 0; i < 64; i += 4) m.store32(kInfo + i, 0);
            m.store32(kInfo + 4, files); // normal entries
            m.store32(kInfo + 12, kEntries);
            for (std::uint32_t i = 0; i < files; ++i) {
                m.store32(kEntries + i * 24, static_cast<std::uint32_t>(file_bytes));
                m.store32(kEntries + i * 24 + 4, static_cast<std::uint32_t>(file_bytes >> 32));
            }
            m.store32(kParams + kSizeInfo, kInfo);
            return mhf::psp::hle::execute_savedata(rt, kParams);
        };
        MHF_CHECK(get_size(3u << 20, 183) == 0);
        const std::uint32_t free_kb = rt.memory().load32(kInfo + 24);
        MHF_CHECK(free_kb >= 600u * 1024u);
        MHF_CHECK(rt.memory().load32(kInfo + 36) == 0 && rt.memory().load32(kInfo + 48) == 0); // fits: nothing missing
        MHF_CHECK(get_size(std::uint64_t{free_kb} * 1024u + (64u << 20), 1) == 0);
        const std::uint32_t missing = rt.memory().load32(kInfo + 36);
        MHF_CHECK(missing >= 64u * 1024u && missing < 65u * 1024u); // the 64 MB that do not fit, and the folder's few KB
        MHF_CHECK(rt.memory().load32(kInfo + 48) == missing);      // nothing there to overwrite
    }

    // Damaged files (a full or failing disk, a broken transfer): a load or a write over them ends with a result, whatever they
    // hold. Read past their end, the sanitizer build stops here.
    {
        const std::vector<std::uint8_t> small(300, 7);
        prepare(rt, kAutoSave, small, &key);
        MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0);
        const auto whole_sfo = read_file(sfo_path), whole_data = read_file(data_path);
        const auto try_both = [&](const std::vector<std::uint8_t> &sfo, const std::vector<std::uint8_t> &data) {
            write_file(sfo_path, sfo);
            write_file(data_path, data);
            prepare(rt, kAutoLoad, {}, &key);
            (void)mhf::psp::hle::execute_savedata(rt, kParams);
            prepare(rt, kWriteData, small, &key); // takes over the old PARAM.SFO's fields
            (void)mhf::psp::hle::execute_savedata(rt, kParams);
        };
        // A number whose length says 0, at the very end of the file.
        auto number = whole_sfo;
        const std::uint32_t count = number[16], values = number[12] | (number[13] << 8);
        bool any = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::size_t h = 20u + 16u * i;
            if (number[h + 2] != 0x04 || number[h + 3] != 0x04) continue;
            const std::uint32_t at = static_cast<std::uint32_t>(number.size()) - values;
            for (int b = 0; b < 4; ++b) number[h + 4 + b] = 0, number[h + 12 + b] = static_cast<std::uint8_t>(at >> (8 * b));
            any = true;
        }
        MHF_CHECK(any);
        try_both(number, whole_data);
        for (std::size_t n = 0; n < 400; n += 7) { // cut short
            try_both({whole_sfo.begin(), whole_sfo.begin() + static_cast<std::ptrdiff_t>(std::min(n, whole_sfo.size()))},
                     {whole_data.begin(), whole_data.begin() + static_cast<std::ptrdiff_t>(std::min(n, whole_data.size()))});
        }
        std::uint32_t random = 1;
        const auto next = [&random](std::uint32_t below) { return (random = random * 1664525u + 1013904223u) / 65536u % below; };
        for (int round = 0; round < 300; ++round) { // bytes of its tables changed
            auto sfo = whole_sfo;
            for (std::uint32_t k = next(4) + 1; k > 0; --k) {
                static constexpr std::uint8_t kValues[] = {0, 1, 4, 0x7F, 0x80, 0xFF};
                sfo[4 + next(20u + 16u * count - 4u)] = kValues[next(6)];
            }
            try_both(sfo, whole_data);
        }
        write_file(sfo_path, whole_sfo);
        write_file(data_path, whole_data);
        prepare(rt, kAutoLoad, {}, &key);
        MHF_CHECK(mhf::psp::hle::execute_savedata(rt, kParams) == 0 && loaded(rt) == small);
    }

    fs::remove_all(stick);
    return mhf::test::finish("test_hle_savedata");
}
