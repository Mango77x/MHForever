#include "install/program_check.hpp"

#include "data_bin.hpp"
#include "hash.hpp"
#include "install/installer.hpp"
#include "iso9660.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::launcher::install {

namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t kMaxExecutable = 64ull << 20;
constexpr std::uint32_t kMaxOverlay = 16u << 20;

bool tracing() {
#if defined(_WIN32)
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, "MHF_TRACE_COPY") == 0 && n > 0;
#else
    return std::getenv("MHF_TRACE_COPY") != nullptr;
#endif
}

std::uint32_t read_u32(const Bytes &b, std::size_t at) {
    return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8 | std::uint32_t(b[at + 2]) << 16 | std::uint32_t(b[at + 3]) << 24;
}

// The first `size` bytes of the file `id` of DATA.BIN, fewer when it is shorter, none when there is no such file.
using ReadFile = std::function<Bytes(std::uint32_t id, std::uint32_t size)>;

// SHA-1 of the code of every overlay in the files of `ranges` ("63-76 5542-5808"), in that order: each one's header and
// its text, without the data after it, which the game reads from memory like any other. Files that are not overlays are
// skipped. Empty when `ranges` is malformed.
std::string overlays_sha1(std::string_view ranges, const ReadFile &read, bool header_in_text) {
    Sha1 sha;
    std::istringstream list{std::string(ranges)};
    for (std::string range; list >> range;) {
        unsigned first = 0, last = 0;
#if defined(_MSC_VER)
        const int fields = sscanf_s(range.c_str(), "%u-%u", &first, &last);
#else
        const int fields = std::sscanf(range.c_str(), "%u-%u", &first, &last);
#endif
        if (fields < 1) return {};
        if (fields == 1) last = first;
        for (std::uint32_t id = first; id <= last; ++id) {
            const auto header = mhfu::parse_overlay_header(read(id, mhfu::OverlayHeader::kSize));
            if (!header || header->text_size > kMaxOverlay) continue;
            const auto size = header->text_size + (header_in_text ? 0u : static_cast<std::uint32_t>(mhfu::OverlayHeader::kSize));
            const Bytes code = read(id, size);
            sha.update(code.data(), code.size());
        }
    }
    const auto digest = sha.finish();
    return to_hex(digest.data(), digest.size());
}

// DATA.BIN of a PSP game: scrambled with a table that is inside the game's own (plain) executable.
std::string psp_overlays_sha1(psp::IsoImage &image, const psp::IsoImage::Entry &data, const Bytes &executable, const char *files) {
    const auto bin = mhfu::DataBin::open([&](std::uint64_t offset, std::size_t size) { return image.read_file(data, offset, size); },
                                         data.size, mhfu::find_substitution_table_candidates(executable));
    if (!bin) return {};
    return overlays_sha1(files, [&](std::uint32_t id, std::uint32_t size) { return id < bin->files().size() ? bin->read(id, size) : Bytes{}; }, false);
}

// DATA.BIN of Dos: an AFS archive (its magic, the number of files, and the offset and size of each) of two more, the
// second of which holds the overlays, numbered from 1.
std::string ps2_overlays_sha1(psp::IsoImage &image, const psp::IsoImage::Entry &data, const char *files) {
    const auto archive = [&](std::uint64_t at) {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> out;
        const Bytes head = image.read_file(data, at, 8);
        if (std::memcmp(head.data(), "AFS", 4) != 0 || read_u32(head, 4) > 1024) return out;
        const Bytes table = image.read_file(data, at + 8, std::size_t{read_u32(head, 4)} * 8);
        for (std::size_t i = 0; i < table.size(); i += 8) out.emplace_back(at + read_u32(table, i), read_u32(table, i + 4));
        return out;
    };
    const auto outer = archive(0);
    if (outer.size() < 2) return {};
    const auto modules = archive(outer[1].first);
    return overlays_sha1(files, [&](std::uint32_t id, std::uint32_t size) {
        if (id == 0 || id > modules.size()) return Bytes{};
        const auto &[offset, length] = modules[id - 1];
        return image.read_file(data, offset, std::min(size, length));
    }, true); // its text's size counts the header
}

// Whether the image ends before a file the game reads does. What nothing reads may be missing: a UMD's firmware update
// and a PS2 disc's network guide are often taken out of an image.
bool is_cut_short(const psp::IsoImage &image, std::uint64_t size) {
    return std::any_of(image.entries().begin(), image.entries().end(), [&](const psp::IsoImage::Entry &e) {
        if (e.is_directory || e.path.starts_with("/PSP_GAME/SYSDIR/UPDATE/") || e.path.starts_with("/NTGUIDVD/")) return false;
        return e.size != 0 && std::uint64_t{e.lba} * psp::IsoImage::kSectorSize + e.size > size;
    });
}

} // namespace

std::string ps2_boot_file(psp::IsoImage &image) {
    const auto config = image.find("/SYSTEM.CNF");
    if (!config || config->size > 4096) return {};
    const auto bytes = image.read_file(*config, 0, config->size);
    std::istringstream lines(std::string(bytes.begin(), bytes.end()));
    for (std::string line; std::getline(lines, line);) {
        if (line.rfind("BOOT2", 0) != 0) continue;
        const auto device = line.find(':');
        if (device == std::string::npos) return {};
        const std::string name = line.substr(device + 1, line.find(';', device) - device - 1);
        const auto start = name.find_first_not_of("\\/");
        const auto end = name.find_last_not_of(" \r");
        return start == std::string::npos ? std::string() : name.substr(start, end - start + 1);
    }
    return {};
}

std::string check_disc(const fs::path &path, const CatalogEntry &entry, const Decryptor &decrypt) {
    std::error_code ec;
    const std::uint64_t size = fs::file_size(path, ec);
    if (ec || !std::ifstream(path, std::ios::binary)) return kCopyUnchecked;
    try {
        psp::IsoImage image(path);
        if (is_cut_short(image, size)) return kCopyIncomplete;
        const bool ps2 = std::string_view(entry.platform) == "ps2";
        const auto program = image.find(ps2 ? "/" + ps2_boot_file(image) : "/PSP_GAME/SYSDIR/EBOOT.BIN");
        const auto data = image.find(ps2 ? "/DATA.BIN" : "/PSP_GAME/USRDIR/DATA.BIN");
        if (!program || program->size > kMaxExecutable) return kCopyDifferent;
        Bytes executable = image.read_file(*program, 0, program->size);
        const std::string on_disc = sha1_hex(executable);
        if (tracing()) std::fprintf(stderr, "[copy] %s: %zu bytes, sha1 %s\n", program->path.c_str(), executable.size(), on_disc.c_str());
        if (ps2) {
            if (executable.size() != entry.dev_executable_size || on_disc != entry.dev_executable_sha1) return kCopyDifferent;
        } else {
            auto prepared = prepare_executable(executable, executable_identity(entry), decrypt);
            if (prepared.status != PrepareStatus::Ok) return kCopyDifferent;
            executable = std::move(prepared.executable);
        }
        if (*entry.overlay_files == '\0') return kCopyVerified;
        if (!data) return kCopyDifferent;
        const std::string overlays = ps2 ? ps2_overlays_sha1(image, *data, entry.overlay_files)
                                         : psp_overlays_sha1(image, *data, executable, entry.overlay_files);
        if (tracing()) std::fprintf(stderr, "[copy] overlays %s: sha1 %s\n", entry.overlay_files, overlays.c_str());
        return overlays == entry.overlays_sha1 ? kCopyVerified : kCopyDifferent;
    } catch (const std::exception &) {
        // A file or a table that cannot be read where the disc says it is, unless the drive went away meanwhile.
        return fs::file_size(path, ec) == size && !ec ? kCopyIncomplete : kCopyUnchecked;
    }
}

} // namespace mhf::launcher::install
