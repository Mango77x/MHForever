// Installer tests on a synthetic disc image and a fake decryptor: no game data, safe for CI.

#include "install/data_dir.hpp"
#include "install/executable_preparation.hpp"
#include "install/installer.hpp"
#include "install/program_check.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace mhf::launcher;
using namespace mhf::launcher::install;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);                                     \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

namespace {

constexpr std::uint32_t kSector = 2048;

void put_both32(std::uint8_t *p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<std::uint8_t>(v >> (8 * i));
        p[7 - i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

std::size_t put_record(std::uint8_t *p, std::uint32_t lba, std::uint32_t size, bool dir, const std::string &name) {
    const std::size_t length = (33 + name.size() + 1) & ~std::size_t{1};
    p[0] = static_cast<std::uint8_t>(length);
    put_both32(p + 2, lba);
    put_both32(p + 10, size);
    p[25] = dir ? 0x02 : 0x00;
    p[32] = static_cast<std::uint8_t>(name.size());
    std::memcpy(p + 33, name.data(), name.size());
    return length;
}

// A tiny image holding only /PSP_GAME/SYSDIR/EBOOT.BIN with the given content.
Bytes build_image(const Bytes &eboot) {
    const std::uint32_t sectors = static_cast<std::uint32_t>((eboot.size() + kSector - 1) / kSector);
    Bytes image((24 + sectors) * kSector, 0);
    std::uint8_t *pvd = &image[16 * kSector];
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    put_record(pvd + 156, 20, kSector, true, std::string(1, '\0'));
    auto dir = [&](std::uint32_t lba, std::uint32_t parent, const std::string &child, std::uint32_t child_lba,
                   std::uint32_t child_size, bool child_dir) {
        std::uint8_t *p = &image[lba * kSector];
        p += put_record(p, lba, kSector, true, std::string(1, '\0'));
        p += put_record(p, parent, kSector, true, std::string(1, '\1'));
        put_record(p, child_lba, child_size, child_dir, child);
    };
    dir(20, 20, "PSP_GAME", 21, kSector, true);
    dir(21, 20, "SYSDIR", 22, kSector, true);
    dir(22, 21, "EBOOT.BIN;1", 23, static_cast<std::uint32_t>(eboot.size()), false);
    std::memcpy(&image[23 * kSector], eboot.data(), eboot.size());
    return image;
}

void write(const fs::path &path, const Bytes &data) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}

Bytes read(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// An image with these files ("/PSP_GAME/SYSDIR/EBOOT.BIN", ...), in that order, each folder in a sector of its own.
Bytes build_disc(const std::vector<std::pair<std::string, Bytes>> &files) {
    std::map<std::string, std::uint32_t> folders{{"", 20}};
    std::uint32_t next = 21;
    for (const auto &[path, content] : files) {
        for (std::size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1)) {
            if (folders.try_emplace(path.substr(0, at), next).second) ++next;
        }
    }
    Bytes image(next * kSector, 0);
    std::map<std::string, std::size_t> used;
    const auto add = [&](const std::string &path, std::uint32_t lba, std::uint32_t size, bool folder) {
        const std::size_t slash = path.rfind('/');
        const std::string parent = path.substr(0, slash);
        used[parent] += put_record(&image[folders[parent] * kSector + used[parent]], lba, size, folder, path.substr(slash + 1));
    };
    for (const auto &[path, lba] : folders) {
        if (!path.empty()) add(path, lba, kSector, true);
    }
    for (const auto &[path, content] : files) {
        add(path, static_cast<std::uint32_t>(image.size() / kSector), static_cast<std::uint32_t>(content.size()), false);
        image.insert(image.end(), content.begin(), content.end());
        image.resize((image.size() + kSector - 1) / kSector * kSector, 0);
    }
    image[16 * kSector] = 1;
    std::memcpy(&image[16 * kSector + 1], "CD001", 5);
    put_record(&image[16 * kSector + 156], 20, kSector, true, std::string(1, '\0'));
    return image;
}

void put32(Bytes &b, std::size_t at, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
}

// A code overlay: its header, `text` bytes of code and `data` bytes after it. On the PS2 the text's size counts the header.
Bytes overlay(std::uint32_t id, std::uint32_t text, std::uint32_t data, bool ps2) {
    Bytes out(64 + text + data, static_cast<std::uint8_t>(id));
    std::memcpy(out.data(), "MWo3", 4);
    put32(out, 4, id);
    put32(out, 12, ps2 ? text + 64 : text);
    put32(out, 16, data);
    return out;
}

// What check_disc() hashes: the overlays' headers and text.
std::string code_sha1(const std::vector<Bytes> &overlays, std::size_t data) {
    Bytes all;
    for (const auto &o : overlays) all.insert(all.end(), o.begin(), o.end() - static_cast<std::ptrdiff_t>(data));
    return sha1_hex(all);
}

// A PSP game's DATA.BIN, unscrambled as patches store it: a table of blocks, then the files.
Bytes data_bin(const std::vector<Bytes> &files) {
    Bytes out(kSector, 0);
    std::size_t word = 0;
    for (const auto &f : files) {
        put32(out, 4 * word++, static_cast<std::uint32_t>(out.size() / kSector));
        out.insert(out.end(), f.begin(), f.end());
        out.resize((out.size() + kSector - 1) / kSector * kSector, 0);
    }
    put32(out, 4 * word, static_cast<std::uint32_t>(out.size() / kSector));
    return out;
}

// An AFS archive, as Dos keeps its files in.
Bytes afs(const std::vector<Bytes> &files) {
    Bytes out(8 + files.size() * 8, 0);
    std::memcpy(out.data(), "AFS", 4);
    put32(out, 4, static_cast<std::uint32_t>(files.size()));
    for (std::size_t i = 0; i < files.size(); ++i) {
        put32(out, 8 + i * 8, static_cast<std::uint32_t>(out.size()));
        put32(out, 12 + i * 8, static_cast<std::uint32_t>(files[i].size()));
        out.insert(out.end(), files[i].begin(), files[i].end());
    }
    return out;
}

Bytes pattern(std::size_t size, std::uint8_t seed) {
    Bytes b(size);
    for (std::size_t i = 0; i < size; ++i) b[i] = static_cast<std::uint8_t>(seed + i * 7);
    return b;
}

std::size_t count_files(const fs::path &dir) {
    std::size_t n = 0;
    std::error_code ec;
    if (!fs::exists(dir, ec)) return 0;
    for (const auto &e : fs::recursive_directory_iterator(dir, ec)) n += e.is_regular_file() ? 1 : 0;
    return n;
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mhf_install_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);

    // Per-user data directory: the override wins, and the paths are per game.
#if defined(_WIN32)
    _putenv_s("MHF_DATA_DIR", (root / "override").string().c_str());
#else
    setenv("MHF_DATA_DIR", (root / "override").c_str(), 1);
#endif
    CHECK(user_data_dir() == root / "override");
    CHECK(executable_path(root, "ABCD01234") == root / "games" / "ABCD01234" / "executable.elf");
    CHECK(image_path(root, "ABCD01234") == root / "games" / "ABCD01234" / "image.iso");

    // The fake "release": an encrypted executable, the plain one it prepares to, and their identities.
    const Bytes encrypted = pattern(5000, 3);
    const Bytes plain = pattern(3000, 90);
    const std::string encrypted_sha1 = sha1_hex(encrypted);
    const std::string plain_sha1 = sha1_hex(plain);
    const Decryptor good = [&](const Bytes &in) -> std::optional<Bytes> { return in == encrypted ? std::optional<Bytes>(plain) : std::nullopt; };

    // prepare_executable: every gate.
    const ExecutableIdentity identity{encrypted.size(), encrypted_sha1, plain.size(), plain_sha1};
    CHECK(prepare_executable(encrypted, identity, good).status == PrepareStatus::Ok);
    CHECK(prepare_executable(encrypted, identity, good).executable == plain);
    CHECK(prepare_executable(encrypted, ExecutableIdentity{}, good).status == PrepareStatus::UnknownRelease);
    Bytes altered = encrypted;
    altered[100] ^= 1;
    CHECK(prepare_executable(altered, identity, good).status == PrepareStatus::EncryptedMismatch);
    CHECK(prepare_executable(encrypted, identity, Decryptor{}).status == PrepareStatus::DecryptorUnavailable);
    CHECK(prepare_executable(encrypted, identity, [](const Bytes &) { return std::optional<Bytes>(); }).status == PrepareStatus::DecryptFailed);
    Bytes wrong = plain;
    wrong[0] ^= 1;
    CHECK(prepare_executable(encrypted, identity, [&](const Bytes &) { return std::optional<Bytes>(wrong); }).status == PrepareStatus::ResultMismatch);
    // A patched edition (FUComplete) ships its executable plain: the disc's one is the prepared one, no decryptor needed.
    const ExecutableIdentity plain_on_disc{plain.size(), plain_sha1, plain.size(), plain_sha1};
    CHECK(prepare_executable(plain, plain_on_disc, Decryptor{}).status == PrepareStatus::Ok);
    CHECK(prepare_executable(plain, plain_on_disc, Decryptor{}).executable == plain);
    CHECK(prepare_executable(wrong, plain_on_disc, Decryptor{}).status == PrepareStatus::EncryptedMismatch);
    // The same program signed differently, or already decrypted: the ELF is compared, not the file.
    {
        Bytes elf = pattern(2800, 90);
        std::memcpy(elf.data(), "\x7F" "ELF", 4);
        Bytes signed_elf = elf;
        signed_elf.resize(3000, 7);
        const std::string signed_sha1 = sha1_hex(signed_elf), elf_sha1 = sha1_hex(elf);
        const ExecutableIdentity known{encrypted.size(), encrypted_sha1, signed_elf.size(), signed_sha1, elf.size(), elf_sha1,
                                       {{altered.size(), sha1_hex(altered)}}};
        const auto opens = [&](const Bytes &program) {
            return Decryptor{[program](const Bytes &) { return std::optional<Bytes>(program); }};
        };
        Bytes other_signature = signed_elf;
        other_signature[2900] ^= 1;
        const auto resigned = prepare_executable(altered, known, opens(other_signature));
        CHECK(resigned.status == PrepareStatus::Ok && resigned.executable.size() == signed_elf.size());
        CHECK(std::equal(elf.begin(), elf.end(), resigned.executable.begin()));
        const auto decrypted = prepare_executable(elf, known, Decryptor{});
        CHECK(decrypted.status == PrepareStatus::Ok && decrypted.executable == resigned.executable);
        // One byte of the program is enough to refuse it, however it comes.
        Bytes other_program = signed_elf;
        other_program[1000] ^= 1;
        CHECK(prepare_executable(altered, known, opens(other_program)).status == PrepareStatus::EncryptedMismatch);
        CHECK(prepare_executable(other_program, known, Decryptor{}).status == PrepareStatus::EncryptedMismatch);
        CHECK(prepare_executable(Bytes(elf.begin(), elf.end() - 1), known, Decryptor{}).status == PrepareStatus::EncryptedMismatch);
        // The recorded file still has to give the recorded executable, whole.
        CHECK(prepare_executable(encrypted, known, opens(other_signature)).status == PrepareStatus::ResultMismatch);
        // A file that is not recorded never reaches the decryptor, whatever it holds.
        Bytes unlisted = altered;
        unlisted[101] ^= 1;
        bool opened = false;
        const Decryptor watched = [&](const Bytes &) {
            opened = true;
            return std::optional<Bytes>(signed_elf);
        };
        CHECK(prepare_executable(unlisted, known, watched).status == PrepareStatus::EncryptedMismatch && !opened);
    }
    // The built-in decryptor refuses anything that is not a genuine ~PSP executable.
    CHECK(builtin_decryptor());
    CHECK(!builtin_decryptor()(Bytes(4096, 0x41)));
    CHECK(!builtin_decryptor()(encrypted));

    // install_from_image on synthetic images.
    CatalogEntry entry{"test", "Test", "TEST00001", "1.0", "EU", "in-development", plain.size(), plain_sha1.c_str(),
                       encrypted.size(), encrypted_sha1.c_str()};
    const fs::path iso = root / "game.iso";
    write(iso, build_image(encrypted));
    const Progress quiet{};

    {   // in place: executable prepared, image used where it is
        const fs::path data = root / "data_in_place";
        auto r = install_from_image(iso, entry, data, InstallOptions{true, false}, good, quiet);
        CHECK(r.error == InstallError::None);
        CHECK(r.image == iso);
        CHECK(read(executable_path(data, "TEST00001")) == plain);
        CHECK(!fs::exists(image_path(data, "TEST00001")));
        CHECK(count_files(data) == 1); // no leftover temporary files
    }
    {   // copy: image kept in the data directory, byte for byte, with progress
        const fs::path data = root / "data_copy";
        double last = -1;
        std::string phases;
        Progress progress{[&](const char *phase, double fraction) {
            if (phases.find(phase) == std::string::npos) phases += std::string(phase) + ",";
            last = fraction;
        }};
        auto r = install_from_image(iso, entry, data, InstallOptions{true, true}, good, progress);
        CHECK(r.error == InstallError::None);
        CHECK(r.image == image_path(data, "TEST00001"));
        CHECK(read(r.image) == read(iso));
        CHECK(read(executable_path(data, "TEST00001")) == plain);
        CHECK(phases == "preparing,copying,");
        CHECK(last == 1.0);
        CHECK(count_files(data) == 2);
        // Installing again from the copy itself is a no-op for the image.
        auto again = install_from_image(r.image, entry, data, InstallOptions{true, true}, good, quiet);
        CHECK(again.error == InstallError::None && again.image == r.image);
    }
    {   // a picked copy (Android): moved into place instead of copied
        const fs::path data = root / "data_move";
        const fs::path picked = data / "incoming" / "1" / "picked.iso";
        fs::create_directories(picked.parent_path());
        fs::copy_file(iso, picked);
        InstallOptions options{true, true};
        options.move_image = true;
        auto r = install_from_image(picked, entry, data, options, good, quiet);
        CHECK(r.error == InstallError::None);
        CHECK(r.image == image_path(data, "TEST00001"));
        CHECK(read(r.image) == read(iso));
        CHECK(!fs::exists(picked));
    }
    {   // another revision (different executable): refused, nothing written
        Bytes other = encrypted;
        other[2000] ^= 0xFF;
        const fs::path other_iso = root / "other.iso";
        write(other_iso, build_image(other));
        const fs::path data = root / "data_other";
        auto r = install_from_image(other_iso, entry, data, InstallOptions{true, true}, good, quiet);
        CHECK(r.error == InstallError::WrongRelease);
        CHECK(!r.message.empty());
        CHECK(!fs::exists(data));
    }
    {   // wrong size: refused
        const fs::path short_iso = root / "short.iso";
        write(short_iso, build_image(pattern(1234, 5)));
        auto r = install_from_image(short_iso, entry, root / "data_short", InstallOptions{true, false}, good, quiet);
        CHECK(r.error == InstallError::WrongRelease);
    }
    {   // no decryptor in this build: clear error, nothing written
        const fs::path data = root / "data_nodecrypt";
        auto r = install_from_image(iso, entry, data, InstallOptions{true, true}, Decryptor{}, quiet);
        CHECK(r.error == InstallError::PreparationUnavailable);
        CHECK(!fs::exists(data));
    }
    {   // a decryptor that produces the wrong file: refused
        const fs::path data = root / "data_wrong";
        auto r = install_from_image(iso, entry, data, InstallOptions{true, false}, [&](const Bytes &) { return std::optional<Bytes>(wrong); }, quiet);
        CHECK(r.error == InstallError::PreparationFailed);
        CHECK(!fs::exists(data));
    }
    {   // compressed image and not-an-image
        const fs::path ciso = root / "game.cso";
        Bytes c(4096, 0);
        std::memcpy(c.data(), "CISO", 4);
        write(ciso, c);
        CHECK(install_from_image(ciso, entry, root / "d1", InstallOptions{true, false}, good, quiet).error == InstallError::CompressedImage);
        const fs::path text = root / "notes.txt";
        write(text, Bytes(100000, 'x'));
        CHECK(install_from_image(text, entry, root / "d2", InstallOptions{true, false}, good, quiet).error == InstallError::NotAnImage);
        CHECK(install_from_image(root / "missing.iso", entry, root / "d3", InstallOptions{true, false}, good, quiet).error == InstallError::NotAnImage);
    }
    {   // an unidentified release cannot be prepared, but its image can still be kept (developer builds)
        CatalogEntry bare{"test", "Test", "TEST00002", "1.0", "EU", "planned", 0, "", 0, ""};
        CHECK(install_from_image(iso, bare, root / "d4", InstallOptions{true, false}, good, quiet).error == InstallError::UnknownRelease);
        auto kept = install_from_image(iso, bare, root / "d5", InstallOptions{false, true}, Decryptor{}, quiet);
        CHECK(kept.error == InstallError::None && read(kept.image) == read(iso));
    }

    // check_disc: the program and the overlays' code decide, not the rest of the image.
    {
        const std::vector<Bytes> overlays{overlay(1, 3000, 100, false), overlay(2, 500, 100, false)};
        const std::string overlays_sha1 = code_sha1(overlays, 100);
        CatalogEntry copy = entry;
        copy.overlay_files = "1-2";
        copy.overlays_sha1 = overlays_sha1.c_str();
        const auto check = [&](const Bytes &eboot, const std::vector<Bytes> &files, std::size_t extra, std::size_t cut) {
            Bytes image = build_disc({{"/PSP_GAME/SYSDIR/EBOOT.BIN", eboot}, {"/PSP_GAME/USRDIR/DATA.BIN", data_bin(files)},
                                      {"/PSP_GAME/SYSDIR/UPDATE/DATA.BIN", Bytes(kSector, 1)}});
            image.resize(image.size() + extra - cut);
            write(root / "copy.iso", image);
            return check_disc(root / "copy.iso", copy, good);
        };
        const std::vector<Bytes> files{Bytes(100, 1), overlays[0], Bytes(5000, 2), Bytes(10, 3), overlays[1], Bytes(100, 4)};
        CHECK(check(encrypted, files, 0, 0) == kCopyDifferent); // one of its overlays is somewhere else
        copy.overlay_files = "1-4";
        CHECK(check(encrypted, files, 0, 0) == kCopyVerified);
        CHECK(check(encrypted, files, 100 * kSector, 0) == kCopyVerified); // padding
        CHECK(check(encrypted, files, 0, kSector) == kCopyVerified);       // without its firmware update
        CHECK(check(encrypted, files, 0, 3 * kSector) == kCopyIncomplete);
        auto changed = files;
        changed[2][50] ^= 1; // a text or a picture
        changed[1][64 + 3000 + 10] ^= 1; // an overlay's data
        CHECK(check(encrypted, changed, 0, 0) == kCopyVerified);
        changed[1][64 + 1500] ^= 1; // its code
        CHECK(check(encrypted, changed, 0, 0) == kCopyDifferent);
        CHECK(check(altered, files, 0, 0) == kCopyDifferent);
        copy.overlay_files = ""; // not measured: the executable alone
        CHECK(check(encrypted, changed, 0, 0) == kCopyVerified);
        CHECK(check_disc(root / "missing.iso", copy, good) == kCopyUnchecked);
        write(root / "text.iso", Bytes(100000, 'x'));
        CHECK(check_disc(root / "text.iso", copy, good) == kCopyIncomplete);
    }
    {   // a PS2 disc: its program as it is, and the overlays in the second archive of DATA.BIN
        const std::vector<Bytes> modules{overlay(1, 2000, 60, true), overlay(2, 100, 60, true)};
        const std::string modules_sha1 = code_sha1(modules, 60);
        CatalogEntry copy{"test", "Test", "SLXX-00001", "1.0", "JP", "in-development", plain.size(), plain_sha1.c_str(), 0, ""};
        copy.platform = "ps2";
        copy.overlay_files = "1-2";
        copy.overlays_sha1 = modules_sha1.c_str();
        const std::string config = "BOOT2 = cdrom0:\\SLXX_000.01;1\r\nVER = 1.00\r\n";
        const auto check = [&](const Bytes &program, const std::vector<Bytes> &code) {
            write(root / "ps2.iso", build_disc({{"/SYSTEM.CNF", Bytes(config.begin(), config.end())}, {"/SLXX_000.01", program},
                                                {"/DATA.BIN", afs({Bytes(700, 9), afs(code)})}}));
            return check_disc(root / "ps2.iso", copy, Decryptor{});
        };
        CHECK(check(plain, modules) == kCopyVerified);
        CHECK(check(wrong, modules) == kCopyDifferent);
        auto changed = modules;
        changed[1][64 + 100 + 5] ^= 1; // translated text in an overlay's data
        CHECK(check(plain, changed) == kCopyVerified);
        changed[1][64 + 5] ^= 1;
        CHECK(check(plain, changed) == kCopyDifferent);
        CHECK(check(plain, {modules[0]}) == kCopyDifferent);
    }

    fs::remove_all(root, ec);
    if (failures == 0) std::puts("install tests passed");
    return failures == 0 ? 0 : 1;
}
