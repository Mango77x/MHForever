#include "launcher.hpp"
#include "action_settings.hpp"

#include "code_patch.hpp"
#include "ctr_image.hpp"
#include "fdx_config.hpp"
#include "fuc_config.hpp"
#include "graphics_cards.hpp"
#include "hash.hpp"
#include "host/actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "host/wishlist.hpp"
#include "install/data_dir.hpp"
#include "install/installer.hpp"
#include "install/program_check.hpp"
#include "overlay/song_panel.hpp"
#include "achievements/account.hpp"
#include "data_bin.hpp"
#include "iso9660.hpp"
#include "modded_disc.hpp"
#include "pnach.hpp"
#include "param_sfo.hpp"
#include "platform.hpp"
#include "profile.hpp"
#include "texture_names.hpp"
#include "texture_pack.hpp"
#include "wua_archive.hpp"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

namespace mhf::launcher {

namespace fs = std::filesystem;

const std::vector<CatalogEntry> &catalog() {
    static const std::vector<CatalogEntry> entries = {
#include "catalog.inc"
    };
    return entries;
}

std::string saves_id(const std::string &disc_id) {
    for (const auto &e : catalog()) {
        if (disc_id == e.disc_id && *e.saves_disc_id != '\0') return e.saves_disc_id;
    }
    return disc_id;
}

namespace {

// Where the copy comes from, as the Library shows it; a patched edition shows its own name instead (FUComplete).
const char *region_name(const CatalogEntry &e) {
    if (*e.edition_name != '\0') return e.edition_name;
    const std::string market = e.market;
    if (market == "EU") return "Europe";
    if (market == "US") return "North America";
    if (market == "JP") return "Japan";
    return "Unknown region";
}

// What the player is told about a copy whose check found something; empty when there is nothing to say.
std::string copy_notice(const CatalogEntry &e, const std::string &verification) {
    const bool cartridge = std::string_view(e.platform) == "3ds";
    if (verification == install::kCopyDifferent) {
        if (std::string_view(e.disc_id) == "SLPM-66280-EN") {
            // An older version of the translation has other code in the overlays: the game stays on a black screen.
            return "This copy was not made with version 1.03 of the English patch, the one MHForever supports, and it may not "
                   "start. Apply version 1.03 to your own Japanese disc image.";
        }
        return "The game program in this copy is not the one MHForever was made for: it is another version, or a modified one. "
               "Parts of the game may not work.";
    }
    if (verification == install::kCopyIncomplete) {
        return std::string("This image is incomplete or damaged: files the game needs cannot be read. Make a new one from your own ") +
               (cartridge ? "cartridge." : "disc.");
    }
    return {};
}

std::string base64_encode(const std::vector<std::uint8_t> &bytes) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(4 * ((bytes.size() + 2) / 3));
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const bool has_second = i + 1 < bytes.size();
        const bool has_third = i + 2 < bytes.size();
        const auto first = std::uint32_t(bytes[i]);
        const auto second = has_second ? std::uint32_t(bytes[i + 1]) : 0;
        const auto third = has_third ? std::uint32_t(bytes[i + 2]) : 0;
        out += alphabet[first >> 2];
        out += alphabet[((first & 3) << 4) | (second >> 4)];
        out += has_second ? alphabet[((second & 15) << 2) | (third >> 6)] : '=';
        out += has_third ? alphabet[third & 63] : '=';
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view text) {
    const auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=') break;
        const int v = value(c);
        if (v < 0) return std::nullopt;
        buffer = (buffer << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

// A small PNG from the player's own disc, as a bounded data URL for the web UI. Nothing is downloaded or shipped.
std::string png_data_url(const std::vector<std::uint8_t> &bytes, std::uint32_t max_side) {
    constexpr std::uint8_t png_header[] = {
        0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
    };
    if (bytes.size() < 33 || !std::equal(std::begin(png_header), std::end(png_header), bytes.begin())) return {};
    const auto dimension = [&](std::size_t offset) {
        return (std::uint32_t(bytes[offset]) << 24) | (std::uint32_t(bytes[offset + 1]) << 16) |
               (std::uint32_t(bytes[offset + 2]) << 8) | std::uint32_t(bytes[offset + 3]);
    };
    const auto width = dimension(16), height = dimension(20);
    if (width == 0 || height == 0 || width > max_side || height > max_side) return {};
    return "data:image/png;base64," + base64_encode(bytes);
}

std::string disc_png(psp::IsoImage &image, std::string_view path, std::size_t max_bytes,
                     std::uint32_t max_side) {
    const auto entry = image.find(path);
    if (!entry || entry->size < 33 || entry->size > max_bytes) return {};
    return png_data_url(image.read_file(*entry, 0, entry->size), max_side);
}

// A square picture as the launcher's page takes it.
std::string rgb_png_url(const std::vector<std::uint8_t> &rgb, int side) {
    std::vector<std::uint8_t> png;
    const auto write_cb = [](void *ctx, void *data, int size) {
        if (size <= 0) return;
        auto *out = static_cast<std::vector<std::uint8_t> *>(ctx);
        const auto *bytes = static_cast<const std::uint8_t *>(data);
        out->insert(out->end(), bytes, bytes + size);
    };
    if (!stbi_write_png_to_func(write_cb, &png, side, side, 3, rgb.data(), side * 3)) {
        return {};
    }
    return png_data_url(png, 512);
}

// Decode a 3DS title's 48x48 SMDH large icon (ExeFS "icon", PICA200 8x8 Morton-tiled RGB565) into a PNG data URL.
std::string ctr_icon_png(ctr::CtrImage &image) {
    constexpr std::size_t kIconOffset = 0x24C0; // SMDH 48x48 large icon
    constexpr std::uint32_t kSide = 48;
    constexpr std::size_t kIconBytes = std::size_t(kSide) * kSide * 2;
    constexpr std::size_t kSmdhMinSize = kIconOffset + kIconBytes;
    const auto entry = image.find_exefs("icon");
    if (!entry || entry->size < kSmdhMinSize || entry->size > 64 * 1024) return {};
    const auto magic = image.read_bytes(entry->offset, 4);
    if (std::memcmp(magic.data(), "SMDH", 4) != 0) return {};
    const auto tiled = image.read_bytes(entry->offset + kIconOffset, kIconBytes);

    static constexpr std::uint32_t kMortonX[8] = {0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15};
    static constexpr std::uint32_t kMortonY[8] = {0x00, 0x02, 0x08, 0x0A, 0x20, 0x22, 0x28, 0x2A};
    std::vector<std::uint8_t> rgb(std::size_t(kSide) * kSide * 3);
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const std::uint32_t tile = (y / 8) * (kSide / 8) + (x / 8);
            const std::size_t src = (std::size_t(tile) * 64 + kMortonX[x & 7] + kMortonY[y & 7]) * 2;
            const std::uint16_t px = static_cast<std::uint16_t>(tiled[src] | (std::uint16_t(tiled[src + 1]) << 8));
            const std::uint32_t r5 = (px >> 11) & 0x1Fu;
            const std::uint32_t g6 = (px >> 5) & 0x3Fu;
            const std::uint32_t b5 = px & 0x1Fu;
            const std::size_t dst = (std::size_t(y) * kSide + x) * 3;
            rgb[dst + 0] = static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2));
            rgb[dst + 1] = static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4));
            rgb[dst + 2] = static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2));
        }
    }

    return rgb_png_url(rgb, kSide);
}

struct DiscArt {
    std::string icon; // small Library-card icon (PSP ICON0.PNG or 3DS ExeFS SMDH icon)
};

// Read the small icon in one pass over the image. A missing or broken icon must never stop a copy from working.
DiscArt disc_art(const fs::path &iso) {
    DiscArt art;
    if (iso.empty()) return art;
    try {
        psp::IsoImage image(iso);
        art.icon = disc_png(image, "/PSP_GAME/ICON0.PNG", 256 * 1024, 512);
        if (!art.icon.empty()) return art;
    } catch (const std::exception &) {
    }
    try {
        ctr::CtrImage image(iso, false);
        art.icon = ctr_icon_png(image);
    } catch (const std::exception &) {
    }
    return art;
}

std::optional<std::string> image_extension(const std::string &url) {
    if (url.rfind("data:image/png;base64,", 0) == 0) return ".png";
    if (url.rfind("data:image/jpeg;base64,", 0) == 0) return ".jpg";
    return std::nullopt;
}

// A picture the player uploaded and cropped in the launcher: a bounded data URL, never downloaded or shipped.
bool valid_image_data_url(const std::string &url, std::size_t max_bytes) {
    if (url.size() > max_bytes || !image_extension(url)) return false;
    const auto comma = url.find(',');
    if (comma == std::string::npos) return false;
    return std::all_of(url.begin() + static_cast<std::ptrdiff_t>(comma + 1), url.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalnum(u) || c == '+' || c == '/' || c == '=';
    });
}

fs::path art_file(const fs::path &data_dir, const std::string &disc_id, const std::string &kind,
                  const std::string &extension) {
    return data_dir / "art" / (disc_id + "-" + kind + extension);
}

bool has_art_file(const fs::path &data_dir, const std::string &disc_id, const std::string &kind) {
    std::error_code ec;
    return fs::is_regular_file(art_file(data_dir, disc_id, kind, ".jpg"), ec) ||
           fs::is_regular_file(art_file(data_dir, disc_id, kind, ".png"), ec);
}

// Writes raw validated PNG/JPEG bytes next to launcher.json atomically and removes any old opposite-extension file.
bool write_art_bytes(const fs::path &data_dir, const std::string &disc_id, const std::string &kind,
                     const std::vector<std::uint8_t> &bytes, bool is_png) {
    if (bytes.empty() || bytes.size() > steamgriddb::kMaxArtBytes) return false;
    std::error_code ec;
    fs::create_directories(data_dir / "art", ec);
    if (ec) return false;
    const std::string extension = is_png ? ".png" : ".jpg";
    const fs::path path = art_file(data_dir, disc_id, kind, extension);
    const fs::path tmp = path.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    std::error_code copy_ec;
    fs::copy_file(tmp, path, fs::copy_options::overwrite_existing, copy_ec);
    std::error_code remove_ec;
    fs::remove(tmp, remove_ec);
    if (copy_ec) return false;
    fs::remove(art_file(data_dir, disc_id, kind, is_png ? ".jpg" : ".png"), remove_ec);
    return true;
}

// Writes the player's picture next to launcher.json, so the settings and the UI state stay small.
bool write_art_file(const fs::path &data_dir, const std::string &disc_id, const std::string &kind,
                    const std::string &data_url) {
    const auto extension = image_extension(data_url);
    if (!extension) return false;
    const auto comma = data_url.find(',');
    if (comma == std::string::npos) return false;
    const auto bytes = base64_decode(std::string_view(data_url).substr(comma + 1));
    if (!bytes || bytes->empty()) return false;
    return write_art_bytes(data_dir, disc_id, kind, *bytes, *extension == ".png");
}

void remove_art_files(const fs::path &data_dir, const std::string &disc_id, const std::string &kind) {
    std::error_code ec;
    fs::remove(art_file(data_dir, disc_id, kind, ".jpg"), ec);
    fs::remove(art_file(data_dir, disc_id, kind, ".png"), ec);
}

#if defined(_WIN32)
constexpr const char *kProgramSuffix = ".exe";
#else
constexpr const char *kProgramSuffix = "";
#endif

#if defined(__ANDROID__)
// Android gives the launcher a file the player picked only while it holds it open (/proc/self/fd/N), so the image is
// always copied into the data folder.
constexpr bool kAlwaysCopyImage = true;
#else
constexpr bool kAlwaysCopyImage = false;
#endif

#if defined(_WIN32)
constexpr const char *kLibrarySuffix = ".dll";
#elif defined(__APPLE__)
constexpr const char *kLibrarySuffix = ".dylib";
#else
constexpr const char *kLibrarySuffix = ".so";
#endif

bool is_3ds(const CatalogEntry &e) { return std::string_view(e.platform) == "3ds"; }
bool is_ps2(const CatalogEntry &e) { return std::string_view(e.platform) == "ps2"; }
bool is_wiiu(const CatalogEntry &e) { return std::string_view(e.platform) == "wiiu"; }
bool is_3ultimate(const CatalogEntry &e) { return std::string_view(e.game) == "mh3u" || std::string_view(e.game) == "mh3u_wiiu"; } // the 3DS's and the Wii U's
// Whether the game's recompiled code is a library that its console's runtime loads (code_library_name).
bool has_code_library(const CatalogEntry &e) { return is_3ds(e) || is_wiiu(e); }

#if defined(__APPLE__)
bool in_app_bundle(const fs::path &programs) {
    const fs::path contents = programs.parent_path();
    return programs.filename() == "MacOS" && contents.filename() == "Contents" &&
           contents.parent_path().extension() == ".app";
}
#endif

// The file name of a 3DS or Wii U title's recompiled code: its title id, as the code generator names it (0004000000126100.dll).
// The game with its update is other code, named by the update's title id.
std::string code_library_name(const CatalogEntry &e, bool updated) {
    return std::string(updated ? e.update_title_id : e.program_id) + kLibrarySuffix;
}

// Where the launcher keeps the update of a 3DS copy (Launcher::set_game_update).
fs::path update_file(const fs::path &data_dir, const std::string &disc_id) { return install::game_dir(data_dir, disc_id) / "update.cia"; }

// Android's file picker hands a file over as a copy in the data folder's incoming/ (the app cannot read it where it is).
bool is_incoming(const fs::path &file, const fs::path &data_dir) {
    const fs::path relative = file.lexically_normal().lexically_relative((data_dir / "incoming").lexically_normal());
    return !relative.empty() && *relative.begin() != "..";
}

// Such a copy goes once what it was for is done, unless it was moved on from there.
struct DropIncoming {
    fs::path file;
    bool on;
    DropIncoming(const fs::path &picked, const fs::path &data_dir) : file(picked), on(is_incoming(picked, data_dir)) {}
    DropIncoming(const DropIncoming &) = delete;
    DropIncoming &operator=(const DropIncoming &) = delete;
    ~DropIncoming() {
        std::error_code ignored;
        if (!on) return;
        fs::remove(file, ignored);
        fs::remove(file.parent_path(), ignored); // the pick's own folder, once empty
    }
};

// Android: the app carries the recompiled code of the 3DS games compressed, a game's being hundreds of megabytes. It is taken
// out when the game needs it, into the app's own files: the system loads no library from the data folder, and a new version
// of the app starts them again (MainActivity.AppFiles).
#if defined(__ANDROID__)
std::string code_asset(const fs::path &file) {
#if defined(__aarch64__)
    return "code/arm64-v8a/" + file.filename().string();
#else
    return "code/x86_64/" + file.filename().string();
#endif
}
bool carried(const fs::path &file) { return platform::android_hooks().asset_size(code_asset(file)).has_value(); }
std::string take_out(const fs::path &file, const Progress &progress) {
    std::error_code ec;
    if (fs::is_regular_file(file, ec)) return {};
    const auto size = platform::android_hooks().asset_size(code_asset(file));
    if (!size) return {}; // whoever needs it says so
    fs::create_directories(file.parent_path(), ec);
    const auto space = fs::space(file.parent_path(), ec);
    if (!ec && space.available < *size + (std::uint64_t{64} << 20)) {
        return "Not enough free space for the game's code: about " + std::to_string((*size >> 20) + 64) + " MB are needed.";
    }
    fs::path part = file;
    part += ".part";
    const std::string error = platform::android_hooks().copy_asset(code_asset(file), part, [&](double done) {
        if (progress.report) progress.report("preparing", done);
    });
    if (error.empty()) {
        fs::permissions(part, fs::perms::owner_read, ec); // code that is loaded is not to be written to
        fs::rename(part, file, ec);
        if (!ec) return {};
    }
    std::error_code ignored;
    fs::remove(part, ignored);
    return "The game's code could not be prepared: " + (error.empty() ? ec.message() : error) + ".";
}
#else
bool carried(const fs::path &) { return false; }
#endif

// The folder with the code prepared for a game with its update.
fs::path updated_code_dir([[maybe_unused]] const fs::path &programs, [[maybe_unused]] const fs::path &data_dir, const std::string &disc_id) {
#if defined(__ANDROID__)
    return programs / "updated-code" / disc_id;
#else
    return install::game_dir(data_dir, disc_id) / "code";
#endif
}

// The code of a game with its update, as a release brings it: the patch that makes it from the game's own code, both in
// the release's code/ folder, and where the launcher puts it. Nothing when the release has no such patch.
struct UpdateCode {
    fs::path patch, base, library;
    std::uint64_t size = 0;
    [[nodiscard]] bool ready() const {
        std::error_code ec;
        return fs::is_regular_file(library, ec) && fs::file_size(library, ec) == size;
    }
};

std::optional<UpdateCode> update_code(const CatalogEntry &e, const fs::path &programs, const fs::path &data_dir) {
    if (*e.update_title_id == '\0') return std::nullopt;
    UpdateCode c;
    c.patch = programs / "code" / (std::string(e.update_title_id) + ".patch");
    c.base = programs / "code" / code_library_name(e, false);
#if defined(__APPLE__)
    if (in_app_bundle(programs)) { // what is not a program has its own places in an application
        c.patch = programs.parent_path() / "Resources" / "code" / c.patch.filename();
        c.base = programs.parent_path() / "Frameworks" / c.base.filename();
    }
#endif
    std::error_code ec;
    ctr::code_patch::Info info;
    if ((!fs::is_regular_file(c.base, ec) && !carried(c.base)) || !ctr::code_patch::read_info(c.patch, info)) return std::nullopt;
    c.library = updated_code_dir(programs, data_dir, e.disc_id) / (info.id + kLibrarySuffix);
    c.size = info.size;
    return c;
}

// Whether a release brings what the game with its update needs, prepared or not.
bool has_update_code(const CatalogEntry &e, const fs::path &programs, const fs::path &data_dir) {
    return update_code(e, programs, data_dir).has_value() ||
           (*e.update_title_id != '\0' && carried(std::string(e.update_title_id) + ".patch") && carried(code_library_name(e, false)));
}

// A 3DS copy's update, in its library record ("update"): "added" by the player (update_file), "included" in the copy
// itself, or "" for the game without it.
std::string update_state(const Json &game) { return game["update"].as_string(); }

// Now, for the name of a backup's folder.
std::string backup_stamp() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &tm);
    return text;
}

// One program per region: the recompiled code is the game's own, so it differs between releases. The European one keeps
// the plain name (mhfu), the others add the market (mhfu-us) or their edition (mhfu-fuc). The 3DS games share one
// program, the 3DS runtime, which loads each title's code as a library; the Wii U ones share the Wii U runtime.
std::string game_program_name(const CatalogEntry &e) {
    std::string name = e.game;
    if (is_3ds(e)) {
        name = "mhf_3ds_play";
    } else if (is_wiiu(e)) {
        name = "mhf_wiiu_play";
    } else if (*e.program_id != '\0') {
        name = e.program_id;
    } else if (*e.edition != '\0') {
        name += '-';
        name += e.edition;
    } else if (std::string(e.market) != "EU") {
        name += '-';
        for (const char c : std::string(e.market)) name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
#if defined(__ANDROID__)
    return "lib" + name + ".so"; // a library of the app (mhfu_add_game_program), which the app starts
#else
    return name + kProgramSuffix;
#endif
}

bool has_damage_numbers(const CatalogEntry &entry) {
    const std::string_view game = entry.game;
    return game == "mhfu" || game == "mhp3";
}

constexpr const char *kAnyGame = ""; // chosen_copy: whichever game the chosen copy is of

// The copy of `game_id` the player chose (launcher.json "selectedDisc"), else the first supported one. An empty
// `game_id`: the chosen copy of any game (the one Home, Settings and Play work on).
const Json *chosen_copy(const Json &data, const std::string &game_id, const CatalogEntry **entry_out) {
    const Json *first = nullptr;
    const CatalogEntry *first_entry = nullptr;
    for (const auto &g : data["games"].as_array()) {
        const CatalogEntry *e = nullptr;
        for (const auto &c : catalog()) {
            if (g["discId"].as_string() == c.disc_id) e = &c;
        }
        if (e == nullptr || (!game_id.empty() && game_id != e->game) || std::string(e->status) == "planned") continue;
        if (g["discId"].as_string() == data["selectedDisc"].as_string()) {
            *entry_out = e;
            return &g;
        }
        if (first == nullptr) {
            first = &g;
            first_entry = e;
        }
    }
    *entry_out = first_entry;
    return first;
}

Json no_stats() {
    Json stats;
    stats["secondsPlayed"] = 0;
    stats["sessions"] = 0;
    stats["lastPlayed"] = nullptr;
    return stats;
}

// The launcher's own settings: everything else is kept per copy of a game.
bool is_launcher_setting(const std::string &key) {
    return key == "copyImage" || key == "useCustomArt" || key == "showGameIcon" ||
           key == "steamGridDbApiKey" || key == "autoFetchArtwork" || key == "adhocServer" ||
           key == "adhocRoom" || key == "shareFriendLocation" || key == "checkUpdates" || key == "discordPresence" ||
           key == "friendRelays" || key == "graphicsCard" || key == "vpnHost" || key == "vpnCertificate";
}

// What a copy's settings start as: what the launcher.json "settings" hold. A PlayStation 2 game starts with its wide
// view and at 60 fps: its own 30 are plain to see when the village's camera slides past everything. 3 Ultimate starts at
// 60 too, every other picture made between two of the game's.
Json starting_settings(const Json &data, const std::string &disc_id) {
    Json s = data["settings"];
    for (const auto &entry : catalog()) {
#if defined(__ANDROID__)
        // Matching the display would draw twenty-five times the console's pixels on a phone, for a screen of six inches.
        if (is_3ds(entry) && entry.disc_id == disc_id && s["renderScale"].as_number() == 0) s["renderScale"] = 3;
#endif
        if (entry.disc_id != disc_id) continue;
        if ((is_ps2(entry) || is_3ultimate(entry)) && s["fps"].as_number() < 60) s["fps"] = 60;
        if (!is_ps2(entry)) continue;
        s["widescreen"] = true;
#if defined(__ANDROID__)
        s["pspControls"] = true; // a drag on the screen turns the camera, as in the other games, instead of attacking
        s["scale"] = std::min(static_cast<int>(s["scale"].as_number()), 3); // already more rows than a phone's screen
#endif
    }
    return s;
}

// What a copy of a game uses: its own settings, over what it started from (a launcher.json from before the per-copy
// settings has only that).
Json settings_for(const Json &data, const std::string &disc_id) {
    Json s = starting_settings(data, disc_id);
    const Json &own = data["gameSettings"][disc_id];
    if (own.is_object()) {
        for (const auto &[k, v] : own.as_object()) s[k] = v;
    }
    // Older copies stored this switch. Leave their files intact, but the game now decides per monster.
    s.object().erase("damageCalculated");
    return s;
}

std::optional<std::string> sha1_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    Sha1 sha;
    std::vector<char> buf(4u << 20);
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        if (n == 0) break;
        sha.update(buf.data(), n);
    }
    const auto digest = sha.finish();
    return to_hex(digest.data(), digest.size());
}

Json default_settings() {
    Json s;
    s["scale"] = 4;
    s["fullscreen"] = false;
    s["textureFilter"] = "auto"; // auto (the game's own), linear (bilinear 3D), or nearest (pixelated 3D/2D)
    s["smoothTextures"] = false; // legacy mirror of textureFilter == "linear"
    s["smaa"] = false; // SMAA 1x anti-aliasing on 3D scenes (the in-game menu changes it too)
    s["packMipmaps"] = false; // texture packs: mip levels made for images that ship none (softer far away, no shimmer)
    s["anisotropy"] = 16;     // texture packs: anisotropic filtering, 1 (off), 2, 4, 8 or 16
    s["projectedShadows"] = false; // projected shadows from the game's light (the in-game menu changes them too)
    s["wholeMapShadows"] = true;   // the scenery casts as well as the hunter and monsters
    s["shadowQuality"] = 0;        // 0 low, 1 medium, 2 high: the size of the shadow map
    s["shadowDarkness"] = 50;      // 0..100: 50 is each zone as tuned
    s["fpsCounter"] = false; // Freedom Unite: frames shown per second, in the top right corner
    s["fps"] = 30; // output rate: the game's own 30, or a multiple of it up to 180 (in-between pictures)
    s["frameCap"] = 60; // 4 Ultimate: pictures a second at most, 30 or 60 (it has no in-between pictures, as "fps" has)
    s["nativeFrameRate"] = false; // 3 Ultimate: the game makes its own 60 pictures a second, and not 30 with others between
    s["removeMh3uDefenseBonus"] = false; // opt in per copy to remove 3 Ultimate's innate defense bonus
    s["hudSize"] = 100; // the quest HUD's size in percent, 50..100 in steps of 10
    s["screenLayout"] = "top-corner"; // 3DS: where the two screens go (platforms/3ds/runtime/screen_layout.hpp)
    s["cornerSize"] = 100; // 3DS: the small screen and the quest HUD's panels, in percent, 50..150 in steps of 10
    s["renderScale"] = 0;         // 3DS: what is drawn, times the console's size: 1..8, or 0 as large as the display needs
    s["integerScale"] = false;    // 3DS: the screens at whole multiples of the console's size
    s["screenFilter"] = "smooth"; // 3DS: the screens fitted to the window smoothed, or "sharp" (the nearest pixel)
    s["controlsHintSeen"] = false; // 4U: the kick and target camera notice was shown once; the game's Controls list them
    s["widescreen"] = false; // the 3D fills a window wider than the PSP's screen (the in-game menu changes it too)
    s["trueWeaponValues"] = false; // menus show attack and element without the game's display multipliers
    s["fastTransitions"] = false; // the black and loading screens outside quests run without waiting
    s["hideHelmet"] = false; // Freedom Unite: the hunter is shown without the helmet they wear
    s["sendAllToBox"] = false; // Freedom Unite: SELECT on the results screen sends everything to the Item Box
    s["questReturn"] = false; // "Return from Quest" in the Start menu once a solo quest is done
    s["keyQuests"] = false; // a label on the key quests at the quest counters
    s["hallChat"] = false; // the players of an online hall write to each other (T key)
    s["loadouts"] = false; // item sets and equipment set pages from an item box's menu (SELECT)
    s["weaponTree"] = 0; // the smithy's weapon tree: 0 off, 1 the weapons the hunter has discovered, 2 every weapon
    s["fastSupplyBox"] = false; // the supply box takes the next button soon after a take-out
    s["hallSmithy"] = false; // the hall's Felyne opens the smithy
    s["hallFelyneMeal"] = false; // Triangle at a hall table orders a Felyne Kitchen meal
    s["hallChangeEquipment"] = false; // the hall's Small Item Box offers Change Equipment
    s["damageNumbers"] = false; // opt in per supported copy
    s["damageOnlyMine"] = false;
    s["damageStyle"] = 1; // Classic (1) is first in the menu. Modern keeps its saved value (0).
    s["damageSize"] = 100;
    s["damageDuration"] = 900;
    s["damageSpread"] = 80;
    s["sharpnessGauge"] = false; // how much of the sharpness colour is left, shown on the blade
    s["smithyBrowse"] = false; // the smithy's lists scroll with the R (materials) or Info panel open
    s["smithyLayout"] = false; // and with Info open, Info on the left, the list and its materials on the right
#if defined(__ANDROID__)
    s["widescreen"] = true; // a phone's screen is wider than the PSP's
    s["analogCamera"] = true; // and a drag on it turns the camera
    s["mouseCamera"] = true;
#else
    s["analogCamera"] = false; // the right stick moves the camera and the aim by how far it is pushed
    s["mouseCamera"] = false;     // the mouse moves them too, with or without the analog camera
#endif
    s["analogCameraTurnSpeed"] = 100; // and how fast, in percent of a full push: 50..200 in steps of 10
    s["analogCameraTiltSpeed"] = 100;
    s["analogAimSpeed"] = 100; // and how fast it moves the aim: 20..200 in steps of 10
    s["mouseCameraSpeed"] = 100;  // its sensitivity in percent: 25..300 in steps of 25
    s["gatheringAssistance"] = false; // nearby indicators and automatic pickaxe/bug-net selection
    s["holdToGather"] = false; // holding Circle keeps gathering until the spot is used up
    s["skipIntro"] = false; // start at the title screen, without the start-up logos and the opening movie
    s["hornSongs"] = false; // the hunting horn's songs over the quest HUD
    s["hornSongsPlace"] = "next-to-sheet"; // and where: a place's name, or "custom:X,Y" (overlay/song_panel.hpp)
    s["copyImage"] = false; // keep a copy of the disc image in the data directory
    s["useCustomArt"] = true; // show the cover and banner the player uploaded for each game; off keeps the drawn scenery
    s["showGameIcon"] = true; // show the small ICON0 badge on Library cards; off hides it for a cleaner picture
    s["steamGridDbApiKey"] = ""; // optional personal SteamGridDB API key, stored locally only
    s["autoFetchArtwork"] = true; // download missing covers/banners from SteamGridDB when a copy is added (if key is set)
    s["shareFriendLocation"] = true; // existing players share their server and room through friend presence
    s["checkUpdates"] = true; // ask GitHub for a newer release when the launcher starts
    s["discordPresence"] = true; // the game being played shows on the player's Discord profile (discord_presence.hpp)
    s["graphicsCard"] = "auto"; // on a PC with more than one, which the games get: auto, high or low (graphics_cards.hpp)
    s["musicVolume"] = 100;
    s["sfxVolume"] = 100;
    s["pspControls"] = false; // Dos: attacks on Triangle and Circle, the camera on the right stick
    s["volume"] = 100; // 3DS and PS2: the whole sound, music and effects together (their runtimes mix them as the console does)
    // The language the game speaks and reads: empty keeps the game's own language screen at every start, and one of
    // the languages of the disc makes the game start in it (the game's screen is answered, see `--language` in
    // docs/06-mhfu-module.md). The regional releases offer their own set, so anything else is ignored.
    s["language"] = "";
    // FUComplete's own options, for FUComplete copies only (fuc_config.hpp). Its true raw display follows
    // "trueWeaponValues", and its minimap size is never offered: the HUD size above does that for the whole HUD.
    s["fucSaveRegion"] = fuc::kSaveRegions[1]; // which release's saves it loads (FUComplete's own default)
    s["fucDosAudio"] = false;
    s["fucFov"] = fuc::kFieldsOfView[0];
    s["fucCamera"] = 4; // starting vertical camera position in quests, 1 (lowest) to 5 (highest)
    s["fucHornTweak"] = false;
    s["fucLaoEarlyKill"] = false;
    s["fucFullChest"] = false;
    s["fucDrinkBuff"] = false;
    // Freedom DX's own options, for Freedom DX copies only (fdx_config.hpp); its minimap scale is never offered either.
    for (const char *key : {"fdxHoldToGather", "fdxTrueRaw", "fdxLaoEarlyKill", "fdxSnsDebuff", "fdxFileReplacer", "fdxFelyneSkills",
                            "fdxDrinkBuff", "fdxInstantSupply", "fdxOfflineTreasure"})
        s[key] = false;
    s["fdxDosBonus"] = 0; // 0 off, 1 with the blue Poogie outfit, 2 the pink one
    s["fdxFov"] = 95;     // the game's field of view
    s["fdxCamera"] = 4;   // starting vertical camera position in quests, 1 (lowest) to 5 (highest)
    // Keyboard bindings (docs/07-launcher-ux.md section 5). Values are UI Events codes, so they name the key's
    // position rather than the character printed on it, and they are the same on every keyboard layout.
    const host::KeyBindings defaults;
    Json keys;
    for (const std::string_view action : host::kKeyActions) {
        if (const std::string *key = host::key_binding(defaults, action)) keys[std::string(action)] = *key;
    }
    s["keys"] = keys;
    // Controller bindings: SDL gamepad names (docs/07-launcher-ux.md section 5), joined with '+' when several press the button.
    const host::PadBindings pad_defaults;
    Json pad;
    for (const std::string_view action : host::kPadActions) {
        if (const std::string *source = host::pad_binding(pad_defaults, action)) pad[std::string(action)] = *source;
    }
    s["pad"] = pad;
    s["actions"] = Json(Json::Object{}); // the advanced controls: bindings by action (action_settings.hpp)
    s["adhocServer"] = ""; // PSP ad hoc server for online play ("host" or "host:port"); empty: offline
    s["vpnHost"] = "";        // the server "vpn" (docs/34-vpn-server.md): its address on the VPN
    s["vpnCertificate"] = ""; // the name of the .ovpn file the player chose; the copy is vpn_file()
    s["adhocRoom"] = "";   // private room code (docs/14-rooms-and-friends.md section 3); empty: the public halls
    // The public Nostr relays friends meet through (docs/14 section 4.3): each forwards the ephemeral events the friends
    // list uses (checked 2026-10-30) and says in its NIP-11 document that it takes public notes.
    Json relays(Json::Array{});
    for (const char *url : {"wss://nos.lol", "wss://relay.primal.net", "wss://nostr.mom", "wss://offchain.pub", "wss://relay.nostr.net"}) {
        relays.array().push_back(url);
    }
    s["friendRelays"] = relays;
    return s;
}

// The bindings a launcher.json holds; actions it does not mention keep their default.
host::KeyBindings key_bindings_from(const Json &keys) {
    host::KeyBindings bindings;
    for (const std::string_view action : host::kKeyActions) {
        const Json &value = keys[action];
        if (!value.is_string()) continue;
        if (std::string *slot = host::key_binding(bindings, action)) *slot = value.as_string();
    }
    return bindings;
}

// The controller bindings a launcher.json holds; actions it does not mention keep their default.
host::PadBindings pad_bindings_from(const Json &pad) {
    host::PadBindings bindings;
    for (const std::string_view action : host::kPadActions) {
        const Json &value = pad[action];
        if (!value.is_string()) continue;
        if (std::string *slot = host::pad_binding(bindings, action)) *slot = value.as_string();
    }
    return bindings;
}

// "host" or "host:port": letters, digits, dots, dashes and underscores, and a control port from 1 to 65534 (the relay uses the next port). Empty is "offline".
bool valid_server(const std::string &text) {
    if (text.empty()) return true;
    if (text.size() > 253) return false;
    const std::size_t colon = text.find(':');
    const std::string host = text.substr(0, colon);
    if (host.empty()) return false;
    if (!std::all_of(host.begin(), host.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' || c == '-' || c == '_'; })) {
        return false;
    }
    if (colon == std::string::npos) return true;
    const std::string port = text.substr(colon + 1);
    if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    const int value = std::stoi(port);
    return value >= 1 && value <= 65534;
}

// An empty string is a pad button the player left without a source; otherwise every part must be a known one. The stick
// is "left", "right" or empty.
bool valid_pad_value(std::string_view action, const std::string &value) {
    if (value.empty()) return true;
    if (action == "stick") return value == "left" || value == "right";
    std::size_t start = 0;
    int parts = 0;
    while (start <= value.size()) {
        const std::size_t plus = value.find('+', start);
        const std::string_view part = std::string_view(value).substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        if (++parts > 4 || std::find(host::kPadSources.begin(), host::kPadSources.end(), part) == host::kPadSources.end()) return false;
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return true;
}

// An empty string is a button the player left without a key; anything else must look like a UI Events code.
bool valid_key_code(const std::string &code) {
    if (code.size() > 24) return false;
    return std::all_of(code.begin(), code.end(),
                       [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
}

} // namespace

Launcher::Launcher(fs::path base_dir)
    : Launcher(std::move(base_dir), install::user_data_dir(), install::user_saves_dir()) {}

Launcher::Launcher(fs::path base_dir, fs::path data_dir) : Launcher(std::move(base_dir), data_dir, data_dir / "saves") {}

Launcher::Launcher(fs::path base_dir, fs::path data_dir, fs::path saves_dir)
    : base_(std::move(base_dir)), file_(data_dir / "launcher.json"), data_dir_(std::move(data_dir)),
      default_saves_dir_(saves_dir), saves_dir_(std::move(saves_dir)), decryptor_(install::builtin_decryptor()) {
    load();
    if (const std::string custom = data_["savesFolder"].as_string(); !custom.empty()) saves_dir_ = platform::from_utf8(custom);
    import_game_controls();
}

Launcher::SavesFolderChange Launcher::set_saves_folder(const fs::path &folder) {
    std::lock_guard lock(mutex_);
    SavesFolderChange result;
    const fs::path target = folder.empty() ? default_saves_dir_ : folder;
    std::error_code ec;
    const bool same = fs::exists(target, ec) && fs::exists(saves_dir_, ec) && fs::equivalent(target, saves_dir_, ec);
    if (!same) {
        // Players often keep their saves in folders other programs use too (PPSSPP's or RetroArch's, a synced one), so
        // nothing here may copy what is not the launcher's (issue #151): one folder must not hold the other (a folder
        // inside the current one would be copied into itself, and a folder around it mixes the two), and only the games'
        // own folders, named by their disc id, are copied.
        const fs::path from = fs::weakly_canonical(saves_dir_, ec), to = fs::weakly_canonical(target, ec);
        const auto holds = [](const fs::path &outer, const fs::path &inner) {
            return std::mismatch(outer.begin(), outer.end(), inner.begin(), inner.end()).first == outer.end();
        };
        if (holds(from, to)) {
            result.error = "That folder is inside the current saves folder. Choose one outside it.";
            return result;
        }
        if (holds(to, from)) {
            result.error = "That folder holds the current saves folder. Choose one that is not around it.";
            return result;
        }
        // A PSP/SAVEDATA folder (PPSSPP's, RetroArch's) holds saves directly, while the launcher's holds one folder per
        // game with its own PSP/SAVEDATA inside: the two cannot be the same folder.
        const auto named = [](const fs::path &p, std::string_view name) {
            const std::string s = platform::to_utf8(p.filename());
            return std::equal(s.begin(), s.end(), name.begin(), name.end(),
                              [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; });
        };
        if (named(to, "SAVEDATA") && named(to.parent_path(), "PSP")) {
            result.error = "That is a PSP/SAVEDATA folder, like PPSSPP's. Choose another folder; to bring saves from there, use "
                           "Game settings > Saves.";
            return result;
        }
        fs::create_directories(target, ec);
        if (ec || !fs::is_directory(target, ec)) {
            result.error = "Cannot use that folder: " + (ec ? ec.message() : std::string("it is not a folder"));
            return result;
        }
        if (fs::is_directory(saves_dir_, ec)) {
            for (const auto &game : fs::directory_iterator(saves_dir_, ec)) {
                std::error_code item;
                if (!game.is_directory(item)) continue;
                if (entry_for(platform::to_utf8(game.path().filename())) == nullptr) continue; // not a game's folder: not ours
                const fs::path destination = target / game.path().filename();
                if (fs::exists(destination, item)) continue; // that game already has saves there: they stay as they are
                fs::copy(game.path(), destination, fs::copy_options::recursive, item);
                if (item) {
                    result.error = "Could not copy the saves of " + platform::to_utf8(game.path().filename()) + ": " + item.message() +
                                   ". Your saves are still in the old folder.";
                    return result;
                }
                ++result.copied;
            }
        }
    }
    if (folder.empty()) data_.object().erase("savesFolder");
    else data_["savesFolder"] = platform::to_utf8(target);
    saves_dir_ = target;
    save();
    result.changed = true;
    return result;
}

namespace {

// The settings a copy keeps for itself (launcher.json "gameSettings"), started from the launcher's "settings" as
// apply_settings() starts them.
Json &own_settings(Json &data, const std::string &disc_id) {
    Json &all = data["gameSettings"];
    if (!all[disc_id].is_object()) {
        Json seed = starting_settings(data, disc_id);
        if (seed.is_object()) {
            for (const auto &[k, v] : data["settings"].as_object()) {
                if (is_launcher_setting(k)) seed.object().erase(k);
            }
        } else {
            seed = Json(Json::Object{});
        }
        all[disc_id] = seed;
    }
    return all[disc_id];
}

} // namespace

bool Launcher::is_ps2_disc(const std::string &disc_id) const {
    const CatalogEntry *entry = entry_for(disc_id);
    return entry != nullptr && is_ps2(*entry);
}
fs::path Launcher::installed_texture_pack(const std::string &disc_id) const { return data_dir_ / "textures" / disc_id; }

Json Launcher::review_texture_pack(const std::string &disc_id, const fs::path &chosen) const {
    Json out;
    const bool ps2 = is_ps2_disc(disc_id); // PCSX2's format: images only, no ini
    const mhf::ps2::TextureFiles ps2_files = ps2 ? mhf::ps2::find_textures(chosen) : mhf::ps2::TextureFiles{};
    const fs::path folder = ps2 ? (ps2_files.images.empty() ? fs::path() : chosen) : mhf::psp::textures::Pack::locate(chosen, disc_id);
    out["chosen"] = platform::to_utf8(chosen);
    out["folder"] = platform::to_utf8(folder);
    out["game"] = disc_id;
    const CatalogEntry *entry = entry_for(disc_id);
    out["label"] = std::string(entry != nullptr ? region_name(*entry) : "this release");
    out["ok"] = false;
    out["error"] = std::string();
    out["ini"] = std::string();
    out["keys"] = 0;
    out["images"] = 0;
    out["missing"] = 0;
    out["bytes"] = 0;
    out["installed"] = false;
    Json warnings(Json::Array{});
    if (folder.empty()) {
        std::error_code ec;
        const bool zip = fs::is_regular_file(chosen, ec) || chosen.extension() == ".zip";
        out["error"] = std::string(zip ? "Unzip the pack first, then choose its folder."
                                   : ps2 ? "No texture pack here: choose the folder that holds the pack's images."
                                       : "No texture pack here: choose the folder that holds textures.ini (or the pack's main folder).");
        out["warnings"] = warnings;
        return out;
    }
    if (ps2) {
        out["ok"] = true;
        out["keys"] = static_cast<double>(ps2_files.images.size());
        out["images"] = out["keys"];
        out["bytes"] = static_cast<double>(ps2_files.bytes);
        out["installed"] = folder == installed_texture_pack(disc_id);
        out["warnings"] = warnings;
        return out;
    }
    mhf::psp::textures::Review review;
    std::string error;
    if (!mhf::psp::textures::Pack::review(folder, disc_id, review, error)) {
        out["error"] = error;
        out["warnings"] = warnings;
        return out;
    }
    for (const std::string &w : review.warnings) warnings.array().push_back(Json(w));
    out["ok"] = true;
    out["ini"] = platform::to_utf8(review.ini.filename());
    out["keys"] = static_cast<double>(review.keys);
    out["images"] = static_cast<double>(review.images);
    out["missing"] = static_cast<double>(review.missing);
    out["bytes"] = static_cast<double>(review.bytes);
    out["installed"] = folder == installed_texture_pack(disc_id);
    out["warnings"] = warnings;
    return out;
}

bool Launcher::set_texture_pack(const std::string &disc_id, const fs::path &folder) {
    if (disc_id.empty()) return false;
    // Reviewed first: it looks at every file of the pack, which takes a while on a phone.
    const Json review = folder.empty() ? Json() : review_texture_pack(disc_id, folder);
    if (!folder.empty() && !review["ok"].as_bool()) return false;
    std::lock_guard lock(mutex_);
    std::error_code ec;
    Json &own = own_settings(data_, disc_id);
    if (folder.empty()) {
        // The copy in the data folder goes with it; a pack used where it is stays where it is.
        const std::string current = own["texturePack"].is_string() ? own["texturePack"].as_string() : std::string();
        if (!current.empty() && platform::from_utf8(current) == installed_texture_pack(disc_id)) fs::remove_all(installed_texture_pack(disc_id), ec);
        own.object().erase("texturePack");
        own.object().erase("texturePackSummary");
        own["texturePackEnabled"] = false;
        save();
        return true;
    }
    own["texturePack"] = review["folder"].as_string();
    own["texturePackSummary"] = std::to_string(static_cast<long long>(review["keys"].as_number())) + " textures" + (review["ini"].as_string().empty() ? "" : " (" + review["ini"].as_string() + ")");
    own["texturePackEnabled"] = true;
    save();
    return true;
}

// ---------------------------------------------------------------- mods (docs/23-mods.md)

fs::path Launcher::mods_folder(const std::string &disc_id) const { return data_dir_ / "mods" / disc_id; }

namespace {
// False when file `id` holds code of the game's and `with` is not another version of it (modded_archive.hpp).
bool same_code(const mhf::mhfu::DataBin &archive, std::uint32_t id, const fs::path &with) {
    if (archive.files()[id].size == 0) return true;
    const auto original = mhf::mhfu::parse_overlay_header(archive.read(id, 64));
    if (!original) return true;
    std::vector<std::uint8_t> start(64, 0);
    std::ifstream(with, std::ios::binary).read(reinterpret_cast<char *>(start.data()), 64);
    const auto other = mhf::mhfu::parse_overlay_header(start);
    return other && other->overlay_id == original->overlay_id && other->load_address == original->load_address;
}
} // namespace

namespace {
mods::Numbering numbering_of(const CatalogEntry &entry) {
    return is_3ds(entry) ? mods::Numbering::title : is_ps2(entry) ? mods::Numbering::disc : mods::numbering_of(entry.game, entry.disc_id);
}

// What patches tell the program of a PS2 disc by (pnach.hpp). 0: it cannot be read.
std::uint32_t program_crc(const fs::path &image) {
    try {
        mhf::psp::IsoImage disc(image);
        const auto config = disc.find("/SYSTEM.CNF");
        if (!config) return 0;
        const auto text = disc.read_file(*config, 0, config->size);
        const std::string boot(text.begin(), text.end()); // BOOT2 = cdrom0:\\SLPM_662.80;1
        const std::size_t start = boot.find("cdrom0:\\"), end = boot.find(';', start);
        if (start == std::string::npos || end == std::string::npos) return 0;
        std::string path = boot.substr(start + 8, end - start - 8);
        std::replace(path.begin(), path.end(), '\\', '/');
        const auto program = disc.find("/" + path);
        if (!program || program->is_directory) return 0;
        return ps2::pnach_crc(disc.read_file(*program, 0, program->size));
    } catch (const std::exception &) {
        return 0;
    }
}

// Whether a PS2 copy's disc has a file (platforms/ps2/tools/modded_disc.hpp). Nothing is there when it cannot be read.
std::function<bool(const std::string &)> files_on_disc(const fs::path &image) {
    std::shared_ptr<mhf::psp::IsoImage> disc;
    try {
        disc = std::make_shared<mhf::psp::IsoImage>(image);
    } catch (const std::exception &) {
        return {};
    }
    return [disc](const std::string &path) {
        const auto find = [&](const std::string &name) -> std::optional<ps2::ModdedDisc::Entry> {
            const auto entry = disc->find("/" + name);
            if (!entry || entry->is_directory) return std::nullopt;
            return ps2::ModdedDisc::Entry{entry->lba, entry->size};
        };
        // Archives are read through the whole image, whose sectors the entries give.
        const auto read = [&](std::uint64_t offset, void *out, std::size_t size) {
            try {
                const std::uint64_t sector = offset / mhf::psp::IsoImage::kSectorSize, skip = offset % mhf::psp::IsoImage::kSectorSize;
                const auto bytes = disc->read_file({"", static_cast<std::uint32_t>(sector), static_cast<std::uint32_t>(skip + size), false}, skip, size);
                std::copy(bytes.begin(), bytes.end(), static_cast<std::uint8_t *>(out));
                return bytes.size() == size;
            } catch (const std::exception &) {
                return false;
            }
        };
        return ps2::disc_has(read, find, path);
    };
}
} // namespace

const Launcher::ModShelf &Launcher::mod_shelf(const CatalogEntry &entry) {
    if (const auto it = mod_shelves_.find(entry.disc_id); it != mod_shelves_.end()) return it->second;
    ModShelf shelf;
    shelf.numbering = numbering_of(entry);
    std::error_code ec;
    if (shelf.numbering != mods::Numbering::none) {
        for (const auto &e : fs::directory_iterator(mods_folder(entry.disc_id), ec)) {
            if (e.is_directory(ec) && !platform::to_utf8(e.path().filename()).starts_with('.')) shelf.mods.push_back(mods::read_mod(e.path(), shelf.numbering, entry.disc_id));
        }
        std::sort(shelf.mods.begin(), shelf.mods.end(), [](const mods::Mod &a, const mods::Mod &b) { return a.name < b.name; });
    }
    shelf.warnings.resize(shelf.mods.size());
    if (shelf.numbering == mods::Numbering::title) {
        check_title_mods(entry, shelf);
    } else if (shelf.numbering == mods::Numbering::disc) {
        const auto on_disc = shelf.mods.empty() ? nullptr : files_on_disc(copy_image(entry.disc_id));
        for (mods::Mod &mod : shelf.mods) {
            if (on_disc && !std::all_of(mod.disc_files.begin(), mod.disc_files.end(), [&](const auto &f) { return on_disc(f.first); })) {
                mod.problem = "It changes files this copy of the game does not have.";
            }
        }
    } else if (!shelf.mods.empty()) {
        // What the game keeps in those files: its code cannot be replaced, and equipment larger than any of its kind
        // does not fit in the memory the game sets aside for it.
        try {
            mhf::psp::IsoImage disc(copy_image(entry.disc_id));
            const auto data = disc.find("/PSP_GAME/USRDIR/DATA.BIN");
            std::ifstream in(find_executable(entry), std::ios::binary);
            const std::vector<std::uint8_t> executable((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const auto archive = data ? mhf::mhfu::DataBin::open([&](std::uint64_t offset, std::size_t size) { return disc.read_file(*data, offset, size); },
                                                                 data->size, mhf::mhfu::find_substitution_table_candidates(executable))
                                      : std::nullopt;
            for (std::size_t i = 0; archive && i < shelf.mods.size(); ++i) {
                mods::Mod &mod = shelf.mods[i];
                const auto &files = archive->files();
                for (const auto &[id, file] : mod.files) {
                    if (id >= files.size()) mod.problem = "It changes files this release of the game does not have.";
                    else if (!same_code(*archive, id, file)) mod.problem = "Its code is for another release of the game.";
                }
                for (const auto &[id, file] : mod.code_of_file) {
                    if (id >= files.size() || files[id].size == 0 || !mhf::mhfu::parse_overlay_header(archive->read(id, 64))) {
                        mod.problem = "Its code is for another release of the game.";
                    }
                }
                std::vector<std::uint64_t> largest(mod.pieces.size(), 0);
                if (!mod.equipment.empty() && mod.problem.empty()) {
                    for (const mods::Choice &c : mods::choices(shelf.numbering, mod.equipment)) {
                        for (std::size_t p = 0; p < std::min(largest.size(), c.files.size()); ++p) {
                            if (c.files[p] != 0 && c.files[p] < files.size()) largest[p] = std::max<std::uint64_t>(largest[p], files[c.files[p]].size);
                        }
                    }
                }
                for (std::size_t p = 0; p < mod.pieces.size(); ++p) {
                    if (largest[p] != 0 && !mod.pieces[p].empty() && fs::file_size(mod.pieces[p], ec) > largest[p]) {
                        shelf.warnings[i] = "Larger than the game's own. If the game closes when it appears, turn it off.";
                    }
                }
            }
        } catch (const std::exception &) {
            // The copy cannot be read now: Play says it.
        }
    }
    return mod_shelves_[entry.disc_id] = std::move(shelf);
}

fs::path Launcher::copy_image(std::string_view disc_id) const {
    for (const Json &g : data_["games"].as_array()) {
        if (g["discId"].as_string() == disc_id) return platform::from_utf8(g["isoPath"].as_string());
    }
    return {};
}

// Code is written for one version of a game: the one this copy runs, with its update when it has it.
void Launcher::check_title_mods(const CatalogEntry &entry, ModShelf &shelf) {
    const auto has_code = [](const mods::Mod &m) { return !m.title.code.empty() || !m.title.patch.empty(); };
    if (std::none_of(shelf.mods.begin(), shelf.mods.end(), has_code)) return;
    try {
        fs::path image;
        for (const Json &g : std::as_const(data_)["games"].as_array()) {
            if (g["discId"].as_string() != entry.disc_id) continue;
            image = update_state(g) == "added" ? update_file(data_dir_, entry.disc_id) : platform::from_utf8(g["isoPath"].as_string());
        }
        ctr::CtrImage program(image);
        for (mods::Mod &mod : shelf.mods) {
            if (has_code(mod) && mod.problem.empty()) mod.problem = ctr::title_mod_problem(program, mod.title);
        }
    } catch (const std::exception &) {
        // The copy cannot be read now: Play says it.
    }
}

std::vector<Launcher::ModUse> Launcher::mods_in_order(const CatalogEntry &entry) {
    const ModShelf &shelf = mod_shelf(entry);
    std::vector<ModUse> out;
    std::vector<bool> listed(shelf.mods.size(), false);
    const auto add = [&](std::size_t i, const Json &saved) {
        listed[i] = true;
        ModUse use;
        use.mod = &shelf.mods[i];
        use.warning = &shelf.warnings[i];
        use.choice = saved["choice"].as_string();
        use.options = use.mod->options;
        for (mhfu::ModOption &o : use.options) {
            if (const auto value = mhfu::read_value(o, saved["options"][o.name].as_string())) o.value = *value;
        }
        use.on = saved["on"].as_bool() && use.mod->problem.empty();
        if (use.on) use.files = mods::replaced_files(*use.mod, shelf.numbering, use.choice);
        use.on = use.on && (!use.files.empty() || !use.mod->code.empty() || !use.mod->code_of_file.empty() || !use.mod->title.empty() || !use.mod->disc_files.empty() || !use.mod->patches.empty());
        out.push_back(std::move(use));
    };
    for (const Json &saved : std::as_const(data_)["gameSettings"][entry.disc_id]["mods"].as_array()) {
        for (std::size_t i = 0; i < shelf.mods.size(); ++i) {
            if (!listed[i] && shelf.mods[i].id == saved["id"].as_string()) add(i, saved);
        }
    }
    const Json none(Json::Object{});
    for (std::size_t i = 0; i < shelf.mods.size(); ++i) { // put there by hand
        if (!listed[i]) add(i, none);
    }
    return out;
}

Json Launcher::mods_state(const CatalogEntry &entry) {
    const mods::Numbering numbering = numbering_of(entry);
    Json out(Json::Object{});
    out["supported"] = numbering != mods::Numbering::none;
    Json items(Json::Array{});
    std::map<std::uint32_t, std::string> taken; // by the mods above
    std::map<std::string, std::string> taken_parts; // the same, for a 3DS game
    int on = 0;
    if (numbering != mods::Numbering::none) {
        for (const ModUse &use : mods_in_order(entry)) {
            const mods::Mod &mod = *use.mod;
            Json item;
            item["id"] = mod.id;
            item["name"] = mod.name;
            item["author"] = mod.author;
            item["description"] = mod.description;
            item["kind"] = mod.kind;
            item["problem"] = mod.problem;
            item["note"] = !use.warning->empty() ? *use.warning : mod.note;
            item["on"] = use.on;
            item["picture"] = !mod.preview.empty();
            item["chooses"] = !mod.equipment.empty() && mod.problem.empty();
            item["choice"] = use.choice;
            item["replaces"] = std::string();
            if (item["chooses"].as_bool() && !use.choice.empty()) {
                for (const mods::Choice &c : mods::choices(numbering, mod.equipment)) {
                    if (c.key == use.choice) item["replaces"] = c.name;
                }
            }
            std::set<std::string> under; // the mods whose files are used instead of its own
            for (const auto &[id, file] : use.files) {
                const auto [it, first] = taken.emplace(id, mod.name);
                if (!first) under.insert(it->second);
            }
            for (const std::string &part : use.on ? mod.replaced : std::vector<std::string>()) {
                const auto [it, first] = taken_parts.emplace(part, mod.name);
                if (!first) under.insert(it->second);
            }
            Json conflicts(Json::Array{});
            for (const std::string &name : under) conflicts.array().push_back(Json(name));
            item["conflicts"] = conflicts;
            Json options(Json::Array{});
            for (std::size_t i = 0; i < use.options.size(); ++i) {
                const mhfu::ModOption &o = use.options[i];
                Json option;
                option["name"] = o.name;
                option["label"] = o.label;
                option["detail"] = o.detail;
                option["type"] = o.type == mhfu::ModOption::Type::Switch ? "switch" : o.type == mhfu::ModOption::Type::Number ? "number" : "choice";
                option["value"] = mhfu::value_text(o, o.value);
                option["changed"] = o.value != mod.options[i].value;
                option["shownWith"] = o.shown_with;
                if (o.type == mhfu::ModOption::Type::Number) {
                    option["min"] = mhfu::value_text(o, o.min);
                    option["max"] = mhfu::value_text(o, o.max);
                    option["step"] = mhfu::value_text(o, o.step);
                    option["decimals"] = o.decimals;
                    option["unit"] = o.unit;
                }
                Json choices(Json::Array{});
                for (const std::string &c : o.choices) choices.array().push_back(Json(c));
                option["choices"] = choices;
                options.array().push_back(option);
            }
            item["options"] = options;
            if (use.on) ++on;
            items.array().push_back(item);
        }
    }
    out["items"] = items;
    out["on"] = on;
    return out;
}

fs::path Launcher::write_mod_list(const CatalogEntry &entry) {
    const mods::Numbering numbering = numbering_of(entry);
    if (numbering == mods::Numbering::none) return {};
    const fs::path list = mods_folder(entry.disc_id) / ".active.txt";
    if (numbering == mods::Numbering::title) {
        // title_mods.hpp: a later line goes over the earlier ones, so the one on top is written last.
        std::string lines, executable;
        const auto line = [](const char *part, const fs::path &file) { return file.empty() ? std::string() : part + platform::to_utf8(file) + '\n'; };
        for (const ModUse &use : mods_in_order(entry)) {
            if (!use.on) continue;
            const ctr::TitleMod &title = use.mod->title;
            const auto &replaced = use.mod->replaced;
            const bool whole = std::find(replaced.begin(), replaced.end(), "*code") != replaced.end(); // one of these at most
            std::string own = line("romfs=", title.romfs);
            if (whole && executable.empty()) {
                executable = line("code=", title.code) + (title.code.empty() ? std::string() : line("exheader=", title.exheader)) + line("patch=", title.patch);
            } else if (!whole) {
                own += line("patch=", title.patch);
            }
            lines = own + lines;
        }
        if (lines.empty() && executable.empty()) return {};
        std::ofstream(list, std::ios::binary | std::ios::trunc) << executable << lines;
        return list;
    }
    if (numbering == mods::Numbering::disc) {
        std::map<std::string, fs::path> files;
        std::string patches; // the last one has the last word, so the mod on top goes there
        for (const ModUse &use : mods_in_order(entry)) {
            if (!use.on) continue;
            files.insert(use.mod->disc_files.begin(), use.mod->disc_files.end()); // the first one stays
            std::string own;
            for (const fs::path &file : use.mod->patches) own += "patch=" + platform::to_utf8(file) + '\n';
            patches = own + patches;
        }
        if (files.empty() && patches.empty()) return {};
        std::ofstream out(list, std::ios::binary | std::ios::trunc);
        for (const auto &[name, file] : files) out << "file " << name << '=' << platform::to_utf8(file) << '\n';
        out << patches;
        return list;
    }
    std::map<std::uint32_t, fs::path> files;
    std::vector<ModUse> code;
    for (ModUse &use : mods_in_order(entry)) {
        files.insert(use.files.begin(), use.files.end()); // the first one stays
        if (use.on && (!use.mod->code.empty() || !use.mod->code_of_file.empty())) code.push_back(std::move(use));
    }
    if (files.empty() && code.empty()) return {};
    // Changes to the same place of the code: the last one stays.
    std::reverse(code.begin(), code.end());
    std::stable_sort(code.begin(), code.end(), [](const ModUse &a, const ModUse &b) { return a.mod->priority < b.mod->priority; });
    std::ofstream out(list, std::ios::binary | std::ios::trunc);
    for (const auto &[id, file] : files) out << id << '=' << platform::to_utf8(file) << '\n';
    for (const ModUse &use : code) {
        if (!use.options.empty()) out << "options=" << use.mod->id << '\t' << use.mod->name << '\n';
        for (const mhfu::ModOption &o : use.options) out << "option=" << mhfu::option_line(o) << '\n';
        for (const fs::path &file : use.mod->code) out << "code=" << platform::to_utf8(file) << '\n';
        for (const auto &[id, file] : use.mod->code_of_file) out << "patch " << id << '=' << platform::to_utf8(file) << '\n';
        if (!use.options.empty()) out << "options=\n";
    }
    return list;
}

std::vector<std::string> Launcher::mod_file_types(const std::string &disc_id) const {
    std::vector<std::string> types{"*.zip", "*.rar", "*.7z"};
    if (const CatalogEntry *entry = entry_for(disc_id); entry != nullptr && is_ps2(*entry)) types.push_back("*.pnach");
    return types;
}

Launcher::ModImport Launcher::import_mods(const std::string &disc_id, const fs::path &from) {
    ModImport result;
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr) {
        result.error = "Add your copy of the game first.";
        return result;
    }
    mods::Import imported;
    if (is_3ds(*entry)) {
        imported = mods::import_title_mods(from, mods_folder(disc_id), std::strtoull(entry->program_id, nullptr, 16));
    } else if (is_ps2(*entry)) {
        fs::path image;
        {
            std::lock_guard lock(mutex_);
            image = copy_image(disc_id);
        }
        if (const auto on_disc = files_on_disc(image)) imported = mods::import_disc_mods(from, mods_folder(disc_id), entry->game, on_disc, program_crc(image));
        else imported.error = "Your copy of the game cannot be read now.";
    } else {
        imported = mods::import_mods(from, mods_folder(disc_id), numbering_of(*entry), disc_id);
    }
    result.added = std::move(imported.added);
    result.error = std::move(imported.error);
    std::lock_guard lock(mutex_);
    mod_shelves_.erase(disc_id);
    if (result.added.empty()) return result;
    // The new ones go on top, and on when there is nothing to choose; one that was there keeps its place and its choice.
    std::vector<Json> fresh;
    const ModShelf &shelf = mod_shelf(*entry);
    Json &own = own_settings(data_, disc_id);
    Json::Array &saved = own["mods"].array();
    for (const std::string &id : result.added) {
        if (std::any_of(saved.begin(), saved.end(), [&](const Json &m) { return m["id"].as_string() == id; })) continue;
        const auto mod = std::find_if(shelf.mods.begin(), shelf.mods.end(), [&](const mods::Mod &m) { return m.id == id; });
        Json item;
        item["id"] = id;
        item["on"] = mod != shelf.mods.end() && mod->problem.empty() && mod->equipment.empty();
        fresh.push_back(item);
    }
    saved.insert(saved.begin(), fresh.begin(), fresh.end());
    save();
    return result;
}

namespace {

// The settings of every mod in the order on screen, so that the ones put there by hand can be moved and turned on too.
Json::Array saved_mods(const Json &shown) {
    Json::Array out;
    for (const Json &item : shown["items"].as_array()) {
        Json saved;
        saved["id"] = item["id"];
        saved["on"] = item["on"];
        saved["choice"] = item["choice"];
        for (const Json &option : item["options"].as_array()) { // only the player's own: the author's may change with the mod
            if (option["changed"].as_bool()) saved["options"][option["name"].as_string()] = option["value"];
        }
        out.push_back(saved);
    }
    return out;
}

} // namespace

void Launcher::set_mod(const std::string &disc_id, const std::string &mod, bool on, const std::optional<std::string> &choice) {
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr) return;
    std::lock_guard lock(mutex_);
    Json::Array items = saved_mods(mods_state(*entry));
    for (Json &item : items) {
        if (std::as_const(item)["id"].as_string() != mod) continue;
        item["on"] = on;
        if (choice) item["choice"] = *choice;
    }
    own_settings(data_, disc_id)["mods"] = Json(std::move(items));
    save();
}

bool Launcher::set_mod_option(const std::string &disc_id, const std::string &mod, const std::string &option, const std::string &value) {
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr) return false;
    std::lock_guard lock(mutex_);
    const auto &shelf = mod_shelf(*entry).mods;
    const auto of = std::find_if(shelf.begin(), shelf.end(), [&](const mods::Mod &m) { return m.id == mod; });
    if (of == shelf.end()) return false;
    std::string text;
    if (!option.empty()) {
        const auto o = std::find_if(of->options.begin(), of->options.end(), [&](const mhfu::ModOption &x) { return x.name == option; });
        const auto number = o == of->options.end() ? std::nullopt : mhfu::read_value(*o, value);
        if (!number) return false;
        text = mhfu::value_text(*o, *number);
    }
    Json::Array items = saved_mods(mods_state(*entry));
    for (Json &item : items) {
        if (std::as_const(item)["id"].as_string() != mod) continue;
        if (option.empty()) item["options"] = Json(Json::Object{});
        else item["options"][option] = text;
    }
    own_settings(data_, disc_id)["mods"] = Json(std::move(items));
    save();
    return true;
}

void Launcher::move_mod(const std::string &disc_id, const std::string &mod, int by) {
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr) return;
    std::lock_guard lock(mutex_);
    Json::Array items = saved_mods(mods_state(*entry));
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (std::as_const(items[i])["id"].as_string() != mod) continue;
        const auto to = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(i) + by, 0, static_cast<std::ptrdiff_t>(items.size()) - 1);
        const Json moved = items[i];
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
        items.insert(items.begin() + to, moved);
        break;
    }
    own_settings(data_, disc_id)["mods"] = Json(std::move(items));
    save();
}

void Launcher::remove_mod(const std::string &disc_id, const std::string &mod) {
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr) return;
    std::lock_guard lock(mutex_);
    const ModShelf &shelf = mod_shelf(*entry);
    // Only a folder the library lists: the name comes from the page.
    const auto found = std::find_if(shelf.mods.begin(), shelf.mods.end(), [&](const mods::Mod &m) { return m.id == mod; });
    if (found == shelf.mods.end()) return;
    std::error_code ec;
    fs::remove_all(found->folder, ec);
    mod_shelves_.erase(disc_id);
    own_settings(data_, disc_id)["mods"] = Json(saved_mods(mods_state(*entry)));
    save();
}

Json Launcher::mod_details(const std::string &disc_id, const std::string &mod) {
    Json out(Json::Object{});
    out["picture"] = std::string();
    out["choices"] = Json(Json::Array{});
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr) return out;
    std::lock_guard lock(mutex_);
    const ModShelf &shelf = mod_shelf(*entry);
    for (const mods::Mod &m : shelf.mods) {
        if (m.id != mod) continue;
        std::error_code ec;
        if (!m.preview.empty() && fs::file_size(m.preview, ec) < 4u * 1024u * 1024u && !ec) {
            std::ifstream in(m.preview, std::ios::binary);
            const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            out["picture"] = "data:image/png;base64," + base64_encode(bytes);
        }
        if (m.equipment.empty() || !m.problem.empty()) continue;
        for (const mods::Choice &c : mods::choices(shelf.numbering, m.equipment)) {
            Json choice;
            choice["name"] = c.name;
            choice["key"] = c.key;
            out["choices"].array().push_back(choice);
        }
    }
    return out;
}

namespace {

// A TrueType, OpenType or TrueType collection file, by its first four bytes.
bool looks_like_font(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    char tag[4] = {};
    if (!in.read(tag, 4)) return false;
    const std::string_view t(tag, 4);
    return t == std::string_view("\0\1\0\0", 4) || t == "true" || t == "OTTO" || t == "ttcf";
}

} // namespace

bool Launcher::has_fdx_data(const std::string &disc_id) const {
    std::error_code ec;
    const fs::path folder = install::game_saves_dir(saves_dir_, saves_id(disc_id)) / "PSP" / "SAVEDATA" / "FDXDAT";
    return fs::is_regular_file(folder / "EVENT.BIN", ec); // the launcher makes CONFIG.BIN itself; the event quests are the player's
}

std::string Launcher::set_fdx_data(const std::string &disc_id, const fs::path &folder) {
    if (disc_id.empty()) return "Add your copy of the game first.";
    std::error_code ec;
    // The folder chosen, or an FDXDAT inside it (the unzipped download).
    fs::path source;
    for (const fs::path &candidate : {folder, folder / "FDXDAT"}) {
        if (fs::is_regular_file(candidate / "EVENT.BIN", ec) || fs::is_regular_file(candidate / "CONFIG.BIN", ec)) {
            source = candidate;
            break;
        }
    }
    if (source.empty()) return "No FDXDAT folder there. Choose the FDXDAT folder from your Freedom DX download.";
    const fs::path savedata = install::game_saves_dir(saves_dir_, saves_id(disc_id)) / "PSP" / "SAVEDATA";
    const fs::path target = savedata / "FDXDAT";
    const fs::path staged = savedata / ".FDXDAT-incoming";
    fs::remove_all(staged, ec);
    fs::create_directories(staged, ec);
    fs::copy(source, staged, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        fs::remove_all(staged, ec);
        return "Could not copy the FDXDAT folder: " + ec.message();
    }
    fs::remove_all(target, ec);
    fs::rename(staged, target, ec);
    if (ec) {
        fs::remove_all(staged, ec);
        return "Could not put the FDXDAT folder in place: " + ec.message();
    }
    return {};
}

std::string Launcher::set_text_font(const std::string &disc_id, const fs::path &file) {
    if (disc_id.empty()) return "Add your copy of the game first.";
    std::error_code ec;
    const fs::path folder = data_dir_ / "fonts" / disc_id;
    if (file.empty()) {
        std::lock_guard lock(mutex_);
        Json &own = own_settings(data_, disc_id);
        own.object().erase("textFont");
        own.object().erase("textFontName");
        fs::remove_all(folder, ec);
        save();
        return {};
    }
    const auto size = fs::file_size(file, ec);
    if (ec || size == 0 || size > 64ull * 1024 * 1024 || !looks_like_font(file)) {
        return "That file is not a font. Choose a .ttf or .otf file.";
    }
    // Copied, so the game still finds it if the original moves; the copy before goes once the new one is in place.
    const fs::path staged = data_dir_ / "fonts" / (".incoming-" + disc_id);
    fs::remove_all(staged, ec);
    fs::create_directories(staged, ec);
    const fs::path target_name = file.filename();
    fs::copy_file(file, staged / target_name, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        fs::remove_all(staged, ec);
        return "Could not copy the font: " + ec.message();
    }
    fs::remove_all(folder, ec);
    fs::rename(staged, folder, ec);
    if (ec) {
        fs::remove_all(staged, ec);
        return "Could not keep the font: " + ec.message();
    }
    std::lock_guard lock(mutex_);
    Json &own = own_settings(data_, disc_id);
    own["textFont"] = platform::to_utf8(folder / target_name);
    own["textFontName"] = platform::to_utf8(target_name);
    save();
    return {};
}

void Launcher::set_texture_pack_enabled(const std::string &disc_id, bool enabled) {
    if (disc_id.empty()) return;
    std::lock_guard lock(mutex_);
    own_settings(data_, disc_id)["texturePackEnabled"] = enabled;
    save();
}

bool Launcher::install_texture_pack(const std::string &disc_id, const fs::path &folder,
                                    const std::function<bool(double, const std::string &)> &progress, std::string &error) {
    std::error_code ec;
    const fs::path pack = is_ps2_disc(disc_id) ? folder : mhf::psp::textures::Pack::locate(folder, disc_id);
    if (pack.empty() || disc_id.empty()) {
        error = "No texture pack in that folder.";
        return false;
    }
    std::vector<PackFile> files;
    std::vector<fs::path> from;
    for (auto it = fs::recursive_directory_iterator(pack, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        files.push_back({platform::to_utf8(fs::path(it->path().lexically_relative(pack).generic_u8string())), it->file_size(ec)});
        from.push_back(it->path());
    }
    if (ec) {
        error = "Cannot read the pack's folder: " + ec.message();
        return false;
    }
    return install_texture_pack(disc_id, files, [&from](std::size_t file, const fs::path &to, std::string &why) {
        std::error_code copy_ec;
        if (fs::copy_file(from[file], to, fs::copy_options::overwrite_existing, copy_ec)) return true;
        why = copy_ec.message();
        return false;
    }, 1, progress, error);
}

bool Launcher::install_texture_pack(const std::string &disc_id, const std::vector<PackFile> &files, const PackCopy &copy, unsigned threads,
                                    const std::function<bool(double, const std::string &)> &progress, std::string &error) {
    std::error_code ec;
    const bool ps2 = is_ps2_disc(disc_id); // no ini: the images' names say it all, and nothing else is copied
    // What to copy, the ini files first, and whether it fits (with 64 MB to spare).
    std::vector<std::size_t> inis, images;
    std::uintmax_t total = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string &path = files[i].path;
        const std::size_t slash = path.rfind('/');
        if (path.empty() || path.substr(slash == std::string::npos ? 0 : slash + 1).starts_with('.')) continue; // .DS_Store and the like
        const fs::path parts = platform::from_utf8(path);
        if (parts.is_absolute() || std::find(parts.begin(), parts.end(), fs::path("..")) != parts.end()) continue; // stays in the pack
        if (ps2 && !mhf::ps2::is_texture_file(path)) continue;
        (slash == std::string::npos && (path.ends_with(".ini") || path.ends_with(".INI")) ? inis : images).push_back(i);
        total += files[i].size;
    }
    if (disc_id.empty() || (ps2 ? images : inis).empty()) {
        error = "No texture pack in that folder.";
        return false;
    }
    const fs::path textures = data_dir_ / "textures";
    fs::create_directories(textures, ec);
    for (const auto &e : fs::directory_iterator(textures, ec)) { // copies that were cut short
        if (platform::to_utf8(e.path().filename()).starts_with(".incomplete-")) fs::remove_all(e.path(), ec);
    }
    const fs::space_info space = fs::space(textures, ec);
    if (!ec && space.available < total + (std::uintmax_t(64) << 20)) {
        error = "Not enough free space: the pack needs " + std::to_string(total >> 20) + " MB.";
        return false;
    }
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", std::localtime(&now));
    const fs::path incomplete = textures / (std::string(".incomplete-") + disc_id + "-" + stamp);
    std::uintmax_t done = 0;
    const auto copy_files = [&](const std::vector<std::size_t> &list, unsigned workers) {
        std::mutex mutex;
        std::size_t next = 0;
        bool ok = true;
        const auto work = [&] {
            std::unique_lock lock(mutex);
            while (ok && next < list.size()) {
                const PackFile &file = files[list[next]];
                const std::size_t index = list[next++];
                lock.unlock();
                const fs::path to = incomplete / platform::from_utf8(file.path);
                std::error_code to_ec;
                std::string why;
                fs::create_directories(to.parent_path(), to_ec);
                const bool copied = !to_ec && copy(index, to, why);
                lock.lock();
                if (!ok) return;
                const std::string name = platform::to_utf8(to.filename());
                if (!copied) {
                    error = "Copying " + name + " failed" + (to_ec ? ": " + to_ec.message() : why.empty() ? "." : ": " + why);
                    ok = false;
                    return;
                }
                done += file.size;
                if (!progress(total != 0 ? static_cast<double>(done) / static_cast<double>(total) : 1.0, name)) {
                    error = "Cancelled";
                    ok = false;
                }
            }
        };
        std::vector<std::thread> pool;
        for (unsigned i = 1; i < workers; ++i) pool.emplace_back(work);
        work();
        for (std::thread &t : pool) t.join();
        return ok;
    };
    const auto give_up = [&] {
        fs::remove_all(incomplete, ec);
        return false;
    };
    // The ini files say whether the pack is for this release: known before the images, which take minutes.
    if (!copy_files(inis, 1)) return give_up();
    if (!ps2 && mhf::psp::textures::Pack::open(incomplete, disc_id, error) == nullptr) return give_up();
    if (!copy_files(images, std::max(1u, threads))) return give_up();
    // Complete: this copy's pack there before is kept as a backup, and the new one takes its place.
    const fs::path installed = installed_texture_pack(disc_id);
    fs::path backup = textures / ".backup" / stamp;
    for (int n = 2; fs::exists(backup / disc_id, ec); ++n) { // two copies in the same second
        backup = textures / ".backup" / (std::string(stamp) + "-" + std::to_string(n));
    }
    if (fs::exists(installed, ec)) {
        fs::create_directories(backup, ec);
        fs::rename(installed, backup / disc_id, ec);
        if (ec) {
            error = "Cannot move the previous pack aside: " + ec.message();
            return give_up();
        }
    }
    fs::rename(incomplete, installed, ec);
    if (ec) {
        error = "Cannot put the pack in place: " + ec.message();
        return false;
    }
#if defined(__ANDROID__)
    fs::remove_all(textures / ".backup", ec); // gigabytes of a phone's storage
#endif
    if (set_texture_pack(disc_id, installed)) return true;
    error = "The pack could not be used.";
    return false;
}

void Launcher::import_legacy_saves(const std::string &disc_id) {
    std::error_code ec;
    const fs::path old = base_ / "memstick";
    if (!fs::is_directory(old / "PSP" / "SAVEDATA", ec)) return;
    const fs::path stick = install::game_saves_dir(saves_dir_, saves_id(disc_id));
    if (fs::exists(stick, ec) && fs::equivalent(old, stick, ec)) return;
    const std::string source = platform::to_utf8(fs::weakly_canonical(old, ec));
    const fs::path marker = stick / ".imported";
    {
        std::ifstream in(marker);
        for (std::string line; std::getline(in, line);) {
            if (line == source) return; // already imported from that folder
        }
    }
    fs::create_directories(stick, ec);
    if (ec) return;
    fs::copy(old, stick, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
    if (ec) return; // try again next time; nothing was overwritten
    std::ofstream(marker, std::ios::app) << source << '\n';
}

namespace {

std::string upper_ascii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// A PSP game id: four letters and five digits (ULES01213).
bool looks_like_game_id(const std::string &name) {
    if (name.size() < 9) return false;
    for (int i = 0; i < 4; ++i) {
        if (!std::isalpha(static_cast<unsigned char>(name[static_cast<std::size_t>(i)]))) return false;
    }
    for (int i = 4; i < 9; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(name[static_cast<std::size_t>(i)]))) return false;
    }
    return true;
}

std::optional<psp::ParamSfo> read_save_sfo(const fs::path &dir) {
    std::ifstream in(dir / "PARAM.SFO", std::ios::binary);
    if (!in) return std::nullopt;
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return psp::ParamSfo::parse(bytes);
}

} // namespace

Launcher::SaveScan Launcher::scan_saves(const std::string &disc_id, const fs::path &source) {
    SaveScan scan;
    std::error_code ec;
    const fs::path mine = install::game_saves_dir(saves_dir_, saves_id(disc_id)) / "PSP" / "SAVEDATA";
    // The saves a copy reads are named after its game id; FUComplete reads the saves of the release its Saves setting
    // picks (its folders carry that release's id), and decrypts them with that release's key.
    std::string wanted = upper_ascii(disc_id);
    const CatalogEntry *entry = entry_for(disc_id);
    // A patched edition reads the saves of the disc it was made from (Freedom DX: the European release's).
    if (entry != nullptr && *entry->sfo_disc_id != '\0') wanted = upper_ascii(entry->sfo_disc_id);
    if (entry != nullptr && *entry->savedata_id != '\0') wanted = upper_ascii(entry->savedata_id);
    const bool fucomplete = entry != nullptr && std::string_view(entry->edition) == "fuc";
    if (fucomplete) {
        std::lock_guard lock(mutex_);
        const Json s = settings_for(data_, disc_id);
        const std::string region = s["fucSaveRegion"].is_string() ? s["fucSaveRegion"].as_string() : "";
        const bool known = std::find(fuc::kSaveRegions.begin(), fuc::kSaveRegions.end(), region) != fuc::kSaveRegions.end();
        wanted = known ? region : fuc::kSaveRegions[1];
    }
    std::set<std::string> seen, other_versions;
    const auto consider = [&](const fs::path &dir) {
        const auto sfo = read_save_sfo(dir);
        if (!sfo) return;
        const std::string name = platform::to_utf8(dir.filename());
        const std::string upper = upper_ascii(name);
        if (upper.compare(0, wanted.size(), wanted) == 0) {
            if (!seen.insert(upper).second) return;
            SaveCandidate c;
            c.folder = name;
            c.path = dir;
            c.title = sfo->string("SAVEDATA_TITLE");
            c.exists = fs::is_directory(mine / name, ec);
            scan.found.push_back(std::move(c));
        } else if (looks_like_game_id(upper) && upper_ascii(sfo->string("TITLE")).find("MONSTER HUNTER") != std::string::npos) {
            other_versions.insert(upper.substr(0, 9));
        }
    };
    consider(source);
    const fs::path roots[] = {source, source / "PSP" / "SAVEDATA", source / "SAVEDATA", source / "memstick" / "PSP" / "SAVEDATA"};
    for (const fs::path &root : roots) {
        if (!fs::is_directory(root, ec)) continue;
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_directory(ec)) consider(it->path());
        }
    }
    if (scan.found.empty()) {
        if (!other_versions.empty()) {
            std::string ids;
            for (const auto &id : other_versions) ids += (ids.empty() ? "" : ", ") + id;
            if (fucomplete) {
                scan.note = "Found a save of another version of the game (" + ids + "). FUComplete is set to load " + wanted +
                            " saves: pick that version under FUComplete > Saves in Game settings, then choose the folder again.";
            } else {
                scan.note = "Found a save of another version of the game (" + ids + "). Only saves of your own version (" +
                            disc_id + ") can be imported for now: each version encrypts its saves with a different key.";
            }
        } else {
            scan.note = "No " + wanted + " save found there. Choose the folder that holds your saves: the PSP/SAVEDATA folder of the "
                        "memory stick, or PPSSPP's memory stick folder.";
        }
    }
    return scan;
}

Launcher::SaveImport Launcher::import_saves(const std::string &disc_id, const std::vector<SaveCandidate> &chosen) {
    SaveImport result;
    std::error_code ec;
    const fs::path game_dir = install::game_saves_dir(saves_dir_, saves_id(disc_id));
    const fs::path stick = game_dir / "PSP" / "SAVEDATA";
    const fs::path staging = game_dir / ".import";
    fs::create_directories(stick, ec);
    if (ec) {
        result.error = "Cannot create the saves folder: " + ec.message();
        return result;
    }
    for (const SaveCandidate &c : chosen) {
        const fs::path source = c.path;
        const std::string name = platform::to_utf8(fs::path(c.folder).filename());
        if (name.empty() || name == "." || name == ".." || !fs::is_regular_file(source / "PARAM.SFO", ec)) continue;
        // Copied next to the real place first (outside SAVEDATA, where the game would list it), then moved in.
        const fs::path staged = staging / name;
        fs::remove_all(staged, ec);
        fs::create_directories(staged, ec);
        for (fs::directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string file = platform::to_utf8(it->path().filename());
            if (!it->is_regular_file(ec) || file == "Thumbs.db" || file == "desktop.ini") continue;
            fs::copy_file(it->path(), staged / it->path().filename(), fs::copy_options::overwrite_existing, ec);
            if (ec) break;
        }
        if (ec) {
            result.error = "Could not copy " + name + ": " + ec.message();
            fs::remove_all(staged, ec);
            return result;
        }
        const fs::path target = stick / name;
        fs::path kept;
        if (fs::exists(target, ec)) {
            if (result.backup.empty()) result.backup = game_dir / "backups" / backup_stamp();
            fs::create_directories(result.backup, ec);
            kept = result.backup / name;
            fs::rename(target, kept, ec);
            if (ec) {
                result.error = "Could not keep a backup of your current save: " + ec.message();
                fs::remove_all(staged, ec);
                return result;
            }
        }
        fs::rename(staged, target, ec);
        if (ec) {
            result.error = "Could not put the save in place: " + ec.message();
            if (!kept.empty()) fs::rename(kept, target, ec); // give the player's own save back
            return result;
        }
        ++result.imported;
    }
    fs::remove_all(staging, ec);
    return result;
}

std::string Launcher::disc_id_for(const std::string &game_id) {
    std::lock_guard lock(mutex_);
    const CatalogEntry *e = nullptr;
    return chosen_copy(data_, game_id, &e) != nullptr ? std::string(e->disc_id) : std::string();
}

bool Launcher::select_game(const std::string &disc_id) {
    std::lock_guard lock(mutex_);
    for (const auto &g : data_["games"].as_array()) {
        const CatalogEntry *e = entry_for(g["discId"].as_string());
        if (e == nullptr || disc_id != e->disc_id || std::string(e->status) == "planned") continue;
        data_["selectedDisc"] = disc_id;
        save();
        return true;
    }
    return false;
}

void Launcher::load() {
    // launcher.json (settings, library, identity) used to sit next to the executable, which an update (a new folder)
    // leaves behind. It lives in the per-user data folder now; an old one is copied there once, never deleted.
    {
        std::error_code ec;
        const fs::path old = base_ / "launcher.json";
        if (!fs::exists(file_, ec) && fs::is_regular_file(old, ec)) {
            fs::create_directories(file_.parent_path(), ec);
            fs::copy_file(old, file_, fs::copy_options::skip_existing, ec);
        }
    }
    std::ifstream in(file_, std::ios::binary);
    if (in) {
        std::stringstream ss;
        ss << in.rdbuf();
        if (auto parsed = Json::parse(ss.str()); parsed && parsed->is_object()) data_ = std::move(*parsed);
    }
    in.close(); // Windows cannot replace the file while it is open when save() runs below.
    if (!data_.is_object()) data_ = Json(Json::Object{});
    bool changed = false;
    const std::string seed_hex = data_["identitySeed"].as_string();
    if (seed_hex.size() != 64 || !std::all_of(seed_hex.begin(), seed_hex.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
        std::uint8_t seed[32];
        platform::random_bytes(seed, sizeof seed);
        data_["identitySeed"] = to_hex(seed, sizeof seed);
        changed = true;
    }
    if (data_["pseudonym"].as_string().empty()) {
        data_["pseudonym"] = "Hunter";
        changed = true;
    }
    const bool migrate_global_tf = data_["settings"].is_object() && !data_["settings"].has("textureFilter") &&
                                   data_["settings"]["smoothTextures"].is_bool();
    Json settings = default_settings();
    for (const auto &[k, v] : data_["settings"].as_object()) settings[k] = v;
    if (migrate_global_tf) {
        settings["textureFilter"] = settings["smoothTextures"].as_bool() ? "linear" : "auto";
        changed = true;
    }
    const auto migrate_weapon_tree = [&changed](Json &s) { // it was a switch: on showed what the hunter has discovered
        if (!s["weaponTree"].is_bool()) return;
        s["weaponTree"] = s["weaponTree"].as_bool() ? 1 : 0;
        changed = true;
    };
    migrate_weapon_tree(settings);
    // The mouse camera used to work only with the analog camera on. Settings from before the aim speed, which came with
    // that change, keep what they did: with the analog camera off, so is the mouse's.
    const auto migrate_mouse_camera = [&changed](Json &s) {
        s["analogAimSpeed"] = 100;
        if (s["analogCamera"].is_bool() && !s["analogCamera"].as_bool()) s["mouseCamera"] = false;
        changed = true;
    };
    if (data_["settings"].is_object() && !data_["settings"].has("analogAimSpeed")) migrate_mouse_camera(settings);
    data_["settings"] = settings;
    if (data_["settings"].object().erase("useGameImage") != 0) changed = true; // the old automatic-picture switch
    if (!data_["gameSettings"].is_object()) data_["gameSettings"] = Json(Json::Object{});
    for (auto &[disc, gs] : data_["gameSettings"].object()) {
        // 3 Ultimate's copies from before the pictures between two of the game's start with them, but for those the player
        // had put at 30.
        if (gs.is_object() && !gs.has("nativeFrameRate") && std::ranges::any_of(catalog(), [&](const CatalogEntry &e) { return is_3ultimate(e) && e.disc_id == disc; })) {
            gs["nativeFrameRate"] = false;
            gs["fps"] = gs["frameCap"].is_number() && gs["frameCap"].as_number() == 30 ? 30 : 60;
            changed = true;
        }
        if (gs.is_object() && gs.has("weaponTree")) migrate_weapon_tree(gs);
        if (gs.is_object() && !gs.has("analogAimSpeed")) migrate_mouse_camera(gs);
        if (gs.is_object() && !gs.has("textureFilter") && gs["smoothTextures"].is_bool()) {
            gs["textureFilter"] = gs["smoothTextures"].as_bool() ? "linear" : "auto";
            changed = true;
        }
    }
    if (!data_["games"].is_array()) data_["games"] = Json(Json::Array{});
    // The cards and Home show the player's own icon; read it once for copies saved before icons existed.
    // A missing or broken icon just keeps the drawn scenery, and nothing is downloaded.
    // Covers and banners used to sit in launcher.json as base64; move them to the data folder once.
    for (auto &game : data_["games"].array()) {
        if (!game.is_object()) continue;
        const std::string disc_id = game["discId"].as_string();
        if (disc_id.empty()) continue;
        const auto migrate = [&](const char *url_key, const char *kind, const char *has_key, const char *version_key) {
            const std::string data_url = game[url_key].as_string();
            if (data_url.empty()) return;
            const bool valid = valid_image_data_url(data_url, 2 * 1024 * 1024);
            if (valid && write_art_file(data_dir_, disc_id, kind, data_url)) {
                game[has_key] = true;
                game[version_key] = game[version_key].as_number() + 1;
                game.object().erase(url_key);
                changed = true;
            } else if (!valid) {
                game.object().erase(url_key); // corrupt or unusable legacy data
                changed = true;
            }
        };
        migrate("coverUrl", "cover", "hasCover", "coverVersion");
        migrate("bannerUrl", "banner", "hasBanner", "bannerVersion");
        if (entry_for(disc_id) == nullptr) continue;
        if (game["picUrl"].is_string()) { // the old automatic PIC1 background: no longer used, drop it to keep launcher.json small
            game.object().erase("picUrl");
            changed = true;
        }
        if (!game["iconUrl"].as_string().empty()) continue;
        const std::string iso = game["isoPath"].as_string();
        if (iso.empty()) continue;
        const auto art = disc_art(platform::from_utf8(iso));
        if (!art.icon.empty()) {
            game["iconUrl"] = art.icon;
            changed = true;
        }
    }
    if (!data_["stats"].is_object()) data_["stats"] = no_stats();
    if (!data_["gameStats"].is_object()) {
        // Only the total of every game was kept before. With one copy in the library it is that copy's; with several it
        // cannot be told apart, and stays as the total alone.
        data_["gameStats"] = Json(Json::Object{});
        const auto &games = data_["games"].as_array();
        const std::string only = games.size() == 1 ? games[0]["discId"].as_string() : std::string();
        if (!only.empty() && data_["stats"]["sessions"].as_number() > 0) data_["gameStats"][only] = data_["stats"];
        changed = true;
    }
    if (changed) save();
}

void Launcher::save() {
    {
        std::error_code ec;
        fs::create_directories(file_.parent_path(), ec);
    }
    const fs::path tmp = file_.string() + ".tmp";
    bool written = false;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << data_.dump(true) << '\n';
        out.flush();
        out.close();
        written = static_cast<bool>(out);
    }
    std::error_code ec;
    if (!written) {
        // Full disk or no permission: keep the previous launcher.json (it holds the identity seed) as it is.
        if (fs::is_regular_file(tmp, ec)) fs::remove(tmp, ec);
        return;
    }
    fs::rename(tmp, file_, ec);
    if (!ec) return;
    // rename() normally replaces the old file. If this filesystem refuses, move the old one aside and put it back
    // when the new one cannot be placed.
    fs::path backup = file_;
    backup += ".old";
    fs::remove(backup, ec);
    fs::rename(file_, backup, ec);
    std::error_code move_ec;
    fs::rename(tmp, file_, move_ec);
    if (move_ec) {
        fs::rename(backup, file_, ec);
        fs::remove(tmp, ec);
        return;
    }
    fs::remove(backup, ec);
}

// The secret key of the player's Nostr identity (docs/14-rooms-and-friends.md section 4.3), derived from the identity
// seed so that the identity backup covers it. The UI makes the public key and the friend code from it.
std::string Launcher::nostr_key() const {
    std::uint8_t seed[32] = {};
    const std::string hex = data_["identitySeed"].as_string(); // 64 hex digits (load() makes sure)
    const auto digit = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    for (std::size_t i = 0; i < sizeof seed && i * 2 + 1 < hex.size(); ++i) {
        seed[i] = static_cast<std::uint8_t>(digit(hex[i * 2]) << 4 | digit(hex[i * 2 + 1]));
    }
    const auto key = hkdf_sha256(seed, sizeof seed, "mhf-nostr");
    return to_hex(key.data(), key.size());
}

const CatalogEntry *Launcher::entry_for(const std::string &disc_id) const {
    for (const auto &e : catalog()) {
        if (disc_id == e.disc_id) return &e;
    }
    return nullptr;
}

namespace {

// The catalog entry of a disc image whose PARAM.SFO says `sfo_disc_id`, or nullptr.
const CatalogEntry *identify(psp::IsoImage &image, const std::string &sfo_disc_id) {
    // A patched edition (its marker file is on the disc) wins over the plain release with the same disc id.
    const CatalogEntry *plain = nullptr;
    for (const auto &e : catalog()) {
        const std::string id = *e.sfo_disc_id != '\0' ? e.sfo_disc_id : e.disc_id;
        if (id != sfo_disc_id) continue;
        if (*e.marker_file == '\0') {
            if (plain == nullptr) plain = &e;
        } else if (const auto marker = image.find(e.marker_file)) {
            // An edition that adds no file of its own (Freedom DX) names the executable, which every disc has: it is
            // that edition's only when it has the edition's size (the release's is encrypted, and larger).
            if (std::string_view(e.marker_file) == "/PSP_GAME/SYSDIR/EBOOT.BIN") {
                if (marker->size != e.encrypted_executable_size) continue;
                // Two editions of one release can have executables of the same size (Freedom DX's Japanese and
                // English-translated patches): the hash tells them apart.
                if (install::sha1_hex(image.read_file(*marker, 0, marker->size)) != e.encrypted_executable_sha1) continue;
            }
            // A translation that changes only the game's data: the release's own text is not there.
            if (e.release_bytes_size != 0) {
                if (marker->size < e.release_bytes_offset + e.release_bytes_size) continue;
                const auto bytes = image.read_file(*marker, e.release_bytes_offset, static_cast<std::size_t>(e.release_bytes_size));
                if (install::sha1_hex(bytes) == e.release_bytes_sha1) continue;
            }
            return &e;
        }
    }
    return plain;
}

} // namespace

fs::path Launcher::programs_dir() const {
    std::error_code ec;
    const fs::path app = base_ / platform::kAppDir;
    return fs::is_directory(app, ec) ? app : base_;
}

fs::path Launcher::find_executable(const CatalogEntry &entry, bool updated) {
    std::vector<fs::path> candidates;
    if (has_code_library(entry)) {
        // The title's recompiled code: where the player located it, in the release's code/ folder, next to the launcher,
        // or next to the copy.
        const std::string name = code_library_name(entry, updated);
        const std::string configured = data_["codeLibraries"][updated ? entry.update_title_id : entry.disc_id].as_string();
        if (!configured.empty()) candidates.push_back(platform::from_utf8(configured));
#if defined(__APPLE__)
        if (in_app_bundle(programs_dir())) candidates.push_back(programs_dir().parent_path() / "Frameworks" / name);
#endif
        candidates.push_back(programs_dir() / "code" / name);
        candidates.push_back(base_ / name);
        candidates.push_back(base_ / "code" / name);
        candidates.push_back(install::game_dir(data_dir_, entry.disc_id) / name);
        for (const auto &g : data_["games"].as_array()) {
            if (g["discId"].as_string() == entry.disc_id) candidates.push_back(platform::from_utf8(g["isoPath"].as_string()).parent_path() / name);
        }
        for (const auto &c : candidates) {
            std::error_code ec;
            if (fs::is_regular_file(c, ec)) return fs::weakly_canonical(c, ec);
        }
        if (updated) {
            if (const auto code = update_code(entry, programs_dir(), data_dir_); code && code->ready()) return code->library;
        }
        return {};
    }
    // A PS2 disc's own program needs no preparing: the game's program reads it from the image.
    if (is_ps2(entry)) return (library_dir_.empty() ? programs_dir() : library_dir_) / game_program_name(entry);
    const std::string configured = data_["executablePath"].as_string();
    if (!configured.empty()) candidates.push_back(platform::from_utf8(configured));
    candidates.push_back(install::executable_path(data_dir_, entry.disc_id)); // prepared by the installer
    const std::string name = std::string(entry.disc_id) + "_EBOOT.BIN";
    candidates.push_back(base_ / ".." / "exe" / name);
    candidates.push_back(base_ / "exe" / name);
    candidates.push_back(base_ / name);
    for (const auto &g : data_["games"].as_array()) {
        if (g["discId"].as_string() != entry.disc_id) continue;
        const fs::path iso = platform::from_utf8(g["isoPath"].as_string());
        candidates.push_back(iso.parent_path() / name);
        candidates.push_back(iso.parent_path() / ".." / "exe" / name);
    }
    for (const auto &c : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(c, ec)) continue;
        if (entry.dev_executable_size != 0 && fs::file_size(c, ec) != entry.dev_executable_size) continue;
        return fs::weakly_canonical(c, ec);
    }
    return {};
}

std::string Launcher::prepare_code([[maybe_unused]] const CatalogEntry &entry, [[maybe_unused]] const Progress &progress) {
#if defined(__ANDROID__)
    return take_out(programs_dir() / "code" / code_library_name(entry, false), progress);
#else
    return {}; // the release's folder has it as it is
#endif
}

std::string Launcher::prepare_update_code(const CatalogEntry &entry, const Progress &progress) {
#if defined(__ANDROID__)
    // Its patch says which library it makes; the game's own code is only needed to make it.
    if (std::string error = take_out(programs_dir() / "code" / (std::string(entry.update_title_id) + ".patch"), {}); !error.empty()) return error;
#endif
    std::optional<UpdateCode> code;
    {
        std::lock_guard lock(mutex_);
        if (!find_executable(entry, true).empty()) return {};
        code = update_code(entry, programs_dir(), data_dir_);
    }
    if (!code) return "The updated game's recompiled code (" + code_library_name(entry, true) + ") was not found. Locate it in Settings.";
    if (std::string error = prepare_code(entry, progress); !error.empty()) return error;
    // Another release's goes first: it is of no use any more, and takes as much room as this one.
    std::error_code ec;
    for (const auto &old : fs::directory_iterator(code->library.parent_path(), ec)) {
        std::error_code ignored;
        fs::remove(old.path(), ignored);
    }
    const std::string error = ctr::code_patch::apply(code->base, code->patch, code->library, [&](double done) {
        if (progress.report) progress.report("preparing", done);
    });
#if defined(__ANDROID__)
    fs::remove(code->base, ec); // as large again, and the app still carries it
#endif
    if (error.empty()) return error;
    const bool files = error.find("damaged") != std::string::npos || error.find("version") != std::string::npos;
    return "The updated game could not be prepared: " + error + (files ? ". Download MHForever again and replace its files." : ".");
}

namespace {

// RetroAchievements' server: retroachievements.org, or MHF_RA_HOST for local checks (the game gets it too: the
// environment it starts with is the launcher's).
std::string ra_host() {
#if defined(_WIN32)
    char *v = nullptr;
    std::size_t n = 0;
    std::string out;
    if (_dupenv_s(&v, &n, "MHF_RA_HOST") == 0 && v) {
        out = v;
        std::free(v);
    }
    return out;
#else
    const char *v = std::getenv("MHF_RA_HOST");
    return v ? v : "";
#endif
}

const mhf::achievements::HttpTransport &ra_http() {
    static const mhf::achievements::HttpTransport http =
        mhf::achievements::system_transport(mhf::achievements::launcher_user_agent(MHF_VERSION_STRING));
    return http;
}

// The games whose programs sign in to RetroAchievements (docs/21-retroachievements.md): Freedom, Freedom Unite and
// Portable 3rd, the PSP games RetroAchievements has sets for, and Dos. Which copies have a set is RetroAchievements' to say, by
// the copy's hash (a copy it does not list is told so on the card).
bool ra_supported(const CatalogEntry &e) {
    const std::string_view game = e.game;
    return game == "mhfu" || game == "mhf1" || game == "mhp3" || game == "mhdos";
}

// "sealed:<base64>" where the system can seal it for the user (Windows), else "plain:<token>".
std::string seal_token(const std::string &token) {
    if (const auto sealed = platform::seal_secret(std::vector<std::uint8_t>(token.begin(), token.end()))) {
        return "sealed:" + base64_encode(*sealed);
    }
    return "plain:" + token;
}

std::string unseal_token(const std::string &stored) {
    if (stored.rfind("plain:", 0) == 0) return stored.substr(6);
    if (stored.rfind("sealed:", 0) == 0) {
        const auto bytes = base64_decode(std::string_view(stored).substr(7));
        if (!bytes) return {};
        const auto plain = platform::unseal_secret(*bytes);
        return plain ? std::string(plain->begin(), plain->end()) : std::string();
    }
    return {};
}

// The RetroAchievements hash of a PSP disc image (MD5 of PARAM.SFO and the encrypted EBOOT.BIN), empty when it cannot
// be read.
std::string psp_ra_hash(const fs::path &iso_path) {
    try {
        mhf::psp::IsoImage iso(iso_path);
        const auto sfo = iso.find("/PSP_GAME/PARAM.SFO");
        const auto eboot = iso.find("/PSP_GAME/SYSDIR/EBOOT.BIN");
        if (!sfo || !eboot) return {};
        return mhf::achievements::psp_disc_hash(iso.read_file(*sfo, 0, sfo->size), iso.read_file(*eboot, 0, eboot->size));
    } catch (const std::exception &) {
        return {};
    }
}

// The RetroAchievements hash of a PS2 disc image, empty when it cannot be read.
std::string ps2_ra_hash(const fs::path &iso_path) {
    try {
        mhf::psp::IsoImage iso(iso_path);
        const std::string boot = install::ps2_boot_file(iso);
        const auto program = iso.find("/" + boot);
        if (boot.empty() || !program) return {};
        return mhf::achievements::ps2_disc_hash(boot, iso.read_file(*program, 0, program->size));
    } catch (const std::exception &) {
        return {};
    }
}

} // namespace

std::string Launcher::ra_token() const {
    const Json &ra = std::as_const(data_)["retroAchievements"];
    return ra.is_object() ? unseal_token(ra["token"].as_string()) : std::string();
}

Json Launcher::ra_sign_in(const std::string &user, const std::string &password) {
    Json r;
    const auto result = mhf::achievements::sign_in(ra_http(), ra_host(), user, password, {});
    r["ok"] = result.ok;
    if (!result.ok) {
        r["error"] = result.error;
        r["refused"] = result.refused;
        return r;
    }
    std::lock_guard lock(mutex_);
    Json ra;
    ra["user"] = result.account.user;
    ra["displayName"] = result.account.display_name;
    ra["avatarUrl"] = result.account.avatar_url;
    ra["points"] = static_cast<double>(result.account.points);
    ra["pointsHardcore"] = static_cast<double>(result.account.points_hardcore);
    ra["token"] = seal_token(result.account.token);
    const Json &before = std::as_const(data_)["retroAchievements"];
    ra["enabled"] = before.is_object() ? before["enabled"].as_bool(true) : true;
    data_["retroAchievements"] = ra;
    save();
    return r;
}

void Launcher::ra_sign_out() {
    std::lock_guard lock(mutex_);
    data_.object().erase("retroAchievements");
    save();
}

void Launcher::ra_set_enabled(bool on) {
    std::lock_guard lock(mutex_);
    if (!std::as_const(data_)["retroAchievements"].is_object()) return;
    data_["retroAchievements"]["enabled"] = on;
    save();
}

Json Launcher::ra_game(const std::string &disc_id) {
    Json r;
    r["ok"] = false;
    mhf::achievements::Account account;
    fs::path iso;
    std::string hash;
    bool ps2 = false;
    {
        std::lock_guard lock(mutex_);
        const Json &ra = std::as_const(data_)["retroAchievements"];
        account.user = ra["user"].as_string();
        account.token = ra_token();
        for (const auto &g : data_["games"].as_array()) {
            if (g["discId"].as_string() != disc_id) continue;
            iso = platform::from_utf8(g["isoPath"].as_string());
            hash = g["raHash"].as_string();
        }
        const CatalogEntry *entry = entry_for(disc_id);
        if (entry == nullptr || !ra_supported(*entry)) {
            r["error"] = "This game has no RetroAchievements support yet.";
            return r;
        }
        ps2 = is_ps2(*entry);
    }
    if (account.user.empty() || account.token.empty()) {
        r["error"] = "Sign in to RetroAchievements in Settings.";
        return r;
    }
    if (hash.empty()) {
        hash = ps2 ? ps2_ra_hash(iso) : psp_ra_hash(iso);
        if (hash.empty()) {
            r["error"] = "Your copy could not be read. Add it again from the Library.";
            return r;
        }
        std::lock_guard lock(mutex_);
        for (auto &g : data_["games"].array()) {
            if (g["discId"].as_string() == disc_id) g["raHash"] = hash;
        }
        save();
    }
    const auto game = mhf::achievements::game_achievements(ra_http(), ra_host(), account, hash);
    if (!game.ok) {
        r["error"] = game.error;
        r["unknownCopy"] = game.unknown_copy;
        return r;
    }
    r["ok"] = true;
    r["title"] = game.title;
    r["iconUrl"] = game.icon_url;
    // Each set's counts; the top-level ones are the core set's (the game's own), as RetroAchievements counts them.
    struct Counts {
        double unlocked = 0, total = 0, points = 0, points_total = 0;
    };
    std::vector<Counts> counts(game.sets.size());
    Json list(Json::Array{});
    for (const auto &a : game.achievements) {
        Json e;
        e["id"] = static_cast<double>(a.id);
        e["set"] = static_cast<double>(a.set);
        e["title"] = a.title;
        e["description"] = a.description;
        e["points"] = static_cast<double>(a.points);
        e["badgeUrl"] = a.unlocked ? a.badge_url : a.badge_locked_url;
        e["unlocked"] = a.unlocked;
        e["rarity"] = static_cast<double>(a.rarity);
        list.array().push_back(std::move(e));
        if (a.set >= counts.size()) continue;
        Counts &c = counts[a.set];
        ++c.total;
        c.points_total += a.points;
        if (a.unlocked) {
            ++c.unlocked;
            c.points += a.points;
        }
    }
    Json sets(Json::Array{});
    for (std::size_t i = 0; i < game.sets.size(); ++i) {
        Json set;
        set["title"] = game.sets[i].title;
        set["iconUrl"] = game.sets[i].icon_url;
        set["core"] = game.sets[i].core;
        set["unlocked"] = counts[i].unlocked;
        set["total"] = counts[i].total;
        set["points"] = counts[i].points;
        set["pointsTotal"] = counts[i].points_total;
        sets.array().push_back(std::move(set));
    }
    const Counts core = counts.empty() ? Counts{} : counts[0];
    r["achievements"] = list;
    r["sets"] = sets;
    r["unlocked"] = core.unlocked;
    r["total"] = core.total;
    r["points"] = core.points;
    r["pointsTotal"] = core.points_total;
    // The account's points may have changed while the player played: a token check brings them.
    const auto check = mhf::achievements::sign_in(ra_http(), ra_host(), account.user, {}, account.token);
    if (check.ok) {
        std::lock_guard lock(mutex_);
        if (std::as_const(data_)["retroAchievements"].is_object()) {
            data_["retroAchievements"]["points"] = static_cast<double>(check.account.points);
            data_["retroAchievements"]["pointsHardcore"] = static_cast<double>(check.account.points_hardcore);
            data_["retroAchievements"]["avatarUrl"] = check.account.avatar_url;
            save();
        }
    }
    return r;
}

std::string Launcher::graphics_choice() {
    std::lock_guard lock(mutex_);
    const std::string choice = std::as_const(data_)["settings"]["graphicsCard"].as_string();
    return choice.empty() ? "auto" : choice;
}

Json Launcher::state() {
    std::lock_guard lock(mutex_);
    Json s;
    s["version"] = MHF_VERSION_STRING;
#if defined(_WIN32)
    s["platform"] = "windows";
#elif defined(__ANDROID__)
    s["platform"] = "android";
#elif defined(__APPLE__)
    s["platform"] = "macos";
#else
    s["platform"] = "linux";
#endif
    Json::Array cards; // the faster first
    for (const std::string &name : graphics::cards()) cards.emplace_back(name);
    s["graphicsCards"] = Json(cards);
    s["pseudonym"] = data_["pseudonym"];
    s["nostrKey"] = nostr_key();
    {
        // Never the token.
        const Json &ra = std::as_const(data_)["retroAchievements"];
        Json out;
        out["signedIn"] = ra.is_object() && !ra["user"].as_string().empty() && !ra["token"].as_string().empty();
        out["user"] = ra["user"].as_string();
        out["displayName"] = ra["displayName"].as_string();
        out["avatarUrl"] = ra["avatarUrl"].as_string();
        out["points"] = ra["points"].as_number();
        out["pointsHardcore"] = ra["pointsHardcore"].as_number();
        out["enabled"] = ra.is_object() ? ra["enabled"].as_bool(true) : true;
        s["retroAchievements"] = out;
    }
    s["friends"] = data_["friends"].is_array() ? data_["friends"] : Json(Json::Array{});
    s["blocked"] = data_["blocked"].is_array() ? data_["blocked"] : Json(Json::Array{});
    const CatalogEntry *shown = nullptr;
    chosen_copy(data_, kAnyGame, &shown);
    s["settings"] = settings_for(data_, shown != nullptr ? shown->disc_id : "");
    s["keyDefaults"] = default_settings()["keys"]; // what "Restore defaults" puts back
    s["padDefaults"] = default_settings()["pad"];
    s["actions"] = game_actions_json(shown != nullptr ? shown->game : "");
    s["stats"] = data_["stats"];
    s["savesFolder"] = platform::to_utf8(saves_dir_);
    s["savesFolderCustom"] = !data_["savesFolder"].as_string().empty();
    // The shown copy's texture pack is in its settings; whether it is MHForever's copy of it (removing deletes that).
    const std::string pack = s["settings"]["texturePack"].is_string() ? s["settings"]["texturePack"].as_string() : std::string();
    std::error_code pack_ec;
    s["texturePackMissing"] = !pack.empty() && !fs::is_directory(platform::from_utf8(pack), pack_ec);
    s["texturePackInstalled"] = shown != nullptr && !pack.empty() && platform::from_utf8(pack) == installed_texture_pack(shown->disc_id);
    s["mods"] = shown != nullptr ? mods_state(*shown) : Json(Json::Object{}); // the shown copy's mods
    s["fdxData"] = shown != nullptr && has_fdx_data(shown->disc_id); // Freedom DX's folder in the shown copy's saves
    Json games(Json::Array{});
    const CatalogEntry *playable = nullptr;
    for (const auto &g : data_["games"].as_array()) {
        const CatalogEntry *e = entry_for(g["discId"].as_string());
        if (e == nullptr) continue;
        Json out;
        out["id"] = e->game;
        out["title"] = e->title;
        out["region"] = region_name(*e);
        out["market"] = e->market;
        out["savesId"] = saves_id(e->disc_id); // the folder of its saves
        out["discId"] = e->disc_id;
        const std::string update = update_state(g);
        out["version"] = update.empty() ? e->version : e->update_version;
        // The game has an update, and its code is here to run it.
        if (*e->update_title_id != '\0' && (!update.empty() || !find_executable(*e, true).empty() || has_update_code(*e, programs_dir(), data_dir_))) {
            out["update"] = update.empty() ? "none" : update;
            out["updateVersion"] = e->update_version;
        }
        out["isoPath"] = g["isoPath"];
        out["verification"] = g["verification"];
        out["notice"] = copy_notice(*e, g["verification"].as_string());
        out["iconUrl"] = g["iconUrl"];
        const std::string disc = e->disc_id;
        std::error_code art_ec;
        out["hasCover"] = fs::is_regular_file(art_file(data_dir_, disc, "cover", ".jpg"), art_ec) ||
                          fs::is_regular_file(art_file(data_dir_, disc, "cover", ".png"), art_ec);
        out["coverVersion"] = g["coverVersion"].as_number();
        out["hasBanner"] = fs::is_regular_file(art_file(data_dir_, disc, "banner", ".jpg"), art_ec) ||
                           fs::is_regular_file(art_file(data_dir_, disc, "banner", ".png"), art_ec);
        out["bannerVersion"] = g["bannerVersion"].as_number();
        out["supported"] = std::string(e->status) != "planned";
        out["platform"] = e->platform;
        out["achievements"] = ra_supported(*e); // RetroAchievements (Home's card)
        out["modsOn"] = !std::as_const(data_)["gameSettings"][disc]["mods"].as_array().empty() ? mods_state(*e)["on"] : Json(0); // they pause them
        const Json &played = std::as_const(data_)["gameStats"][disc];
        out["stats"] = played.is_object() ? played : no_stats();
        games.array().push_back(out);
    }
    s["games"] = games;
    // Home, Settings and Play work on one copy of the game: the one the player chose, else the first playable.
    const Json *chosen = chosen_copy(data_, kAnyGame, &playable);
    s["selectedDisc"] = playable != nullptr ? std::string(playable->disc_id) : std::string();
    Json exe;
    const bool updated = playable != nullptr && !update_state(*chosen).empty();
    const fs::path found = playable ? find_executable(*playable, updated) : fs::path{};
    exe["path"] = platform::to_utf8(found);
    // The game's code may still be to prepare (a new release of MHForever): Play does it.
    exe["found"] = !found.empty() || playable == nullptr || (updated && has_update_code(*playable, programs_dir(), data_dir_)) ||
                   (!updated && has_code_library(*playable) && carried(code_library_name(*playable, false)));
    s["executable"] = exe;
    return s;
}

void Launcher::import_game_controls() {
    std::error_code ec;
    if (!fs::is_regular_file(controls_file(), ec)) return;
    Json keys, pad, room, server, music, sfx, volume, song_place, options, actions;
    std::vector<std::array<std::string, 3>> mod_options; // of the mods: which, the option, the value
    {
        std::ifstream in(controls_file());
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::size_t equals = line.find('=');
            if (equals == std::string::npos) continue;
            const std::string name = line.substr(0, equals), text = line.substr(equals + 1);
            if (name == "keymap") {
                const host::KeyBindings parsed = host::parse_keymap(text);
                for (const std::string_view action : host::kKeyActions) {
                    if (const std::string *key = host::key_binding(parsed, action)) keys[std::string(action)] = *key;
                }
            } else if (name == "room") { // the room the player chose in the game's Online tab
                room = text;
            } else if (name == "server") { // and the server
                server = text;
            } else if (name == "music-volume" || name == "sfx-volume" || name == "volume") { // the sliders of the game's Audio tab
                int value = 0;
                const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
                if (error == std::errc{} && end == text.data() + text.size()) (name == "music-volume" ? music : name == "sfx-volume" ? sfx : volume) = value;
            } else if (name.starts_with("mod-option.")) {
                if (const std::size_t tab = text.find('\t'); tab != std::string::npos) {
                    mod_options.push_back({text.substr(tab + 1), name.substr(11), text.substr(0, tab)});
                }
            } else if (name == "horn-songs" || name == "hud-size" || name.starts_with("option.")) {
                // What the game's in-game menu changes while playing: switches ("true", "false") and percentages, under
                // the launcher's own names. Only these settings; apply_settings checks each value.
                static constexpr std::string_view kGameOptions[] = {"damageNumbers", "damageOnlyMine", "damageStyle",
                                                                    "damageSize", "damageDuration", "damageSpread",
                                                                    "gatheringAssistance", "holdToGather", "trueWeaponValues", "fastSupplyBox", "fastTransitions", "hideHelmet", "questReturn", "sendAllToBox", "keyQuests", "loadouts", "weaponTree", "hallChat", "sharpnessGauge", "analogCamera", "pspControls", "scale", "fps",
                                                                    "analogCameraTurnSpeed", "analogCameraTiltSpeed", "analogAimSpeed",
                                                                    "mouseCamera", "mouseCameraSpeed", "textureFilter", "smaa", "fpsCounter", "packMipmaps", "anisotropy",
                                                                    "projectedShadows", "wholeMapShadows", "shadowQuality",
                                                                    "shadowDarkness", "widescreen", "screenLayout", "cornerSize", "fps", "frameCap", "nativeFrameRate",
                                                                    "renderScale", "integerScale", "screenFilter", "controlsHintSeen"};
                const std::string setting = name == "horn-songs" ? "hornSongs" : name == "hud-size" ? "hudSize" : name.substr(7);
                if (setting != "hornSongs" && setting != "hudSize" && std::ranges::find(kGameOptions, setting) == std::end(kGameOptions)) continue;
                int value = 0;
                const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
                if (text == "true" || text == "false") options[setting] = text == "true";
                else if (setting == "textureFilter" || setting == "screenLayout" || setting == "screenFilter") options[setting] = text;
                else if (error == std::errc{} && end == text.data() + text.size()) options[setting] = value;
            } else if (name == "actions") { // the advanced controls; checked_actions looks at each
                actions = Json(Json::Object{});
                for (const host::ActionBindings &a : host::parse_action_map(text)) actions[a.id] = host::format_bindings(a.list);
            } else if (name == "horn-songs-place") { // where the game's Video tab put the hunting horn's songs (or dragged them)
                song_place = text;
            } else if (name == "padmap") {
                const host::PadBindings parsed = host::parse_padmap(text);
                for (const std::string_view action : host::kPadActions) {
                    if (const std::string *source = host::pad_binding(parsed, action)) pad[std::string(action)] = *source;
                }
            }
        }
    }
    Json partial;
    partial["keys"] = keys;
    partial["pad"] = pad;
    if (actions.is_object()) partial["actions"] = actions;
    if (room.is_string()) partial["adhocRoom"] = room;
    if (server.is_string() && !server.as_string().empty()) partial["adhocServer"] = server; // the game never turns online play off
    if (music.is_number()) partial["musicVolume"] = music; // apply_settings keeps them within 0..100
    if (sfx.is_number()) partial["sfxVolume"] = sfx;
    if (volume.is_number()) partial["volume"] = volume; // a 3DS game's
    if (song_place.is_string()) partial["hornSongsPlace"] = song_place; // apply_settings checks the name
    if (options.is_object()) {
        for (const auto &[setting, value] : options.as_object()) partial[setting] = value;
    }
    std::string disc;
    {
        std::lock_guard lock(mutex_);
        const CatalogEntry *entry = nullptr;
        chosen_copy(data_, kAnyGame, &entry);
        // The game that wrote the file is the one that was started, even if the Library shows another copy by now.
        disc = !launched_disc_.empty() ? launched_disc_ : (entry != nullptr ? std::string(entry->disc_id) : std::string());
        apply_settings(disc, partial);
    }
    for (const auto &[mod, option, value] : mod_options) {
        if (!option.empty()) set_mod_option(disc, mod, option, value); // which checks all three
    }
    fs::remove(controls_file(), ec);
}

void Launcher::set_settings(const Json &partial) {
    std::lock_guard lock(mutex_);
    const CatalogEntry *entry = nullptr;
    chosen_copy(data_, kAnyGame, &entry);
    apply_settings(entry != nullptr ? entry->disc_id : "", partial);
}

// A cover for the Library card or a banner for Home, cropped by the player in the launcher. Empty clears it.
// The picture lives next to launcher.json; the settings only keep a small has/version pair.
void Launcher::set_game_art(const std::string &disc_id, const std::string &kind, const std::string &data_url) {
    std::lock_guard lock(mutex_);
    if (kind != "cover" && kind != "banner") return;
    for (auto &game : data_["games"].array()) {
        if (!game.is_object() || game["discId"].as_string() != disc_id) continue;
        const char *has_key = kind == "cover" ? "hasCover" : "hasBanner";
        const char *version_key = kind == "cover" ? "coverVersion" : "bannerVersion";
        if (data_url.empty()) {
            remove_art_files(data_dir_, disc_id, kind);
            game[has_key] = false;
        } else {
            if (!valid_image_data_url(data_url, 2 * 1024 * 1024)) return;
            if (!write_art_file(data_dir_, disc_id, kind, data_url)) return;
            game[has_key] = true;
        }
        game[version_key] = game[version_key].as_number() + 1;
        game.object().erase(kind == "cover" ? "coverUrl" : "bannerUrl");
        save();
        return;
    }
}

// The player's own cover/banner, read from the data folder on demand so the UI state does not carry the image.
std::string Launcher::game_art(const std::string &disc_id, const std::string &kind) {
    std::lock_guard lock(mutex_);
    if (kind != "cover" && kind != "banner") return {};
    for (const auto &game : data_["games"].as_array()) {
        if (!game.is_object() || game["discId"].as_string() != disc_id) continue;
        for (const std::string extension : {".jpg", ".png"}) {
            const fs::path path = art_file(data_dir_, disc_id, kind, extension);
            std::error_code ec;
            if (!fs::is_regular_file(path, ec)) continue;
            const auto size = fs::file_size(path, ec);
            if (ec || size == 0 || size > 2 * 1024 * 1024) return {};
            std::ifstream in(path, std::ios::binary);
            if (!in) return {};
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!in) return {};
            return "data:image/" + std::string(extension == ".png" ? "png" : "jpeg") + ";base64," +
                   base64_encode(bytes);
        }
        return {};
    }
    return {};
}

bool Launcher::store_game_art_bytes(const std::string &disc_id, const std::string &kind,
                                    const std::vector<std::uint8_t> &bytes, bool is_png, bool overwrite) {
    std::lock_guard lock(mutex_);
    if (kind != "cover" && kind != "banner") return false;
    for (auto &game : data_["games"].array()) {
        if (!game.is_object() || game["discId"].as_string() != disc_id) continue;
        if (!overwrite && has_art_file(data_dir_, disc_id, kind)) return false;
        if (!write_art_bytes(data_dir_, disc_id, kind, bytes, is_png)) return false;
        const char *has_key = kind == "cover" ? "hasCover" : "hasBanner";
        const char *version_key = kind == "cover" ? "coverVersion" : "bannerVersion";
        game[has_key] = true;
        game[version_key] = game[version_key].as_number() + 1;
        game.object().erase(kind == "cover" ? "coverUrl" : "bannerUrl");
        save();
        return true;
    }
    return false;
}

bool Launcher::should_auto_fetch_art(const std::string &disc_id) {
    std::lock_guard lock(mutex_);
    const Json &s = data_["settings"];
    const bool enabled = s["autoFetchArtwork"].is_bool() ? s["autoFetchArtwork"].as_bool() : true;
    if (!enabled || s["steamGridDbApiKey"].as_string().empty()) return false;
    const CatalogEntry *entry = entry_for(disc_id);
    if (entry == nullptr || entry->steamgriddb_id == 0) return false;
    const auto &games = data_["games"].as_array();
    const bool installed = std::any_of(games.begin(), games.end(), [&](const Json &g) {
        return g.is_object() && g["discId"].as_string() == disc_id;
    });
    if (!installed) return false;
    return !has_art_file(data_dir_, disc_id, "cover") || !has_art_file(data_dir_, disc_id, "banner");
}

Launcher::ArtFetchSummary Launcher::fetch_game_art(const std::string &disc_id_filter, bool overwrite,
                                                   const ArtFetchProgress &progress,
                                                   const std::atomic<bool> *cancel) {
    ArtFetchSummary summary;
    if (cancel != nullptr && cancel->load()) return summary;
    struct Target {
        std::string disc_id;
        std::string title;
        std::uint32_t sgdb_id = 0;
        std::uint32_t sgdb_fallback_id = 0;
        std::string art_lang;
        bool need_cover = false;
        bool need_banner = false;
    };
    std::string api_key;
    fs::path work_dir;
    std::vector<Target> targets;
    bool filter_matched = disc_id_filter.empty();
    {
        std::lock_guard lock(mutex_);
        api_key = data_["settings"]["steamGridDbApiKey"].as_string();
        work_dir = data_dir_ / "art" / ".tmp";
        if (api_key.empty()) {
            summary.error_code = steamgriddb::ErrorCode::MissingApiKey;
            summary.error = "Add a SteamGridDB API key in Settings first.";
            return summary;
        }
        for (const auto &g : data_["games"].as_array()) {
            if (!g.is_object()) continue;
            const std::string disc = g["discId"].as_string();
            if (!disc_id_filter.empty() && disc != disc_id_filter) continue;
            filter_matched = true;
            const CatalogEntry *e = entry_for(disc);
            if (e == nullptr || e->steamgriddb_id == 0) continue;
            ++summary.games_checked;
            const bool need_cover = overwrite || !has_art_file(data_dir_, disc, "cover");
            const bool need_banner = overwrite || !has_art_file(data_dir_, disc, "banner");
            if (!need_cover && !need_banner) {
                ++summary.skipped_existing;
                continue;
            }
            targets.push_back({disc, e->title, e->steamgriddb_id, e->steamgriddb_fallback_id,
                               e->artwork_language != nullptr ? std::string(e->artwork_language) : std::string("en"),
                               need_cover, need_banner});
        }
    }
    if (!filter_matched) {
        summary.error_code = steamgriddb::ErrorCode::NotFound;
        summary.error = "That copy is not in your library.";
        return summary;
    }
    if (!disc_id_filter.empty() && summary.games_checked == 0) {
        summary.error_code = steamgriddb::ErrorCode::NoArtwork;
        summary.error = "No SteamGridDB ID is configured for this game.";
        return summary;
    }
    if (targets.empty()) return summary;

    const auto is_fatal = [](steamgriddb::ErrorCode code) {
        return code == steamgriddb::ErrorCode::MissingApiKey || code == steamgriddb::ErrorCode::MissingCurl ||
               code == steamgriddb::ErrorCode::Unauthorized || code == steamgriddb::ErrorCode::RateLimited;
    };
    const auto still_needs = [&](const std::string &disc_id, const std::string &kind) {
        std::lock_guard lock(mutex_);
        const auto &games = data_["games"].as_array();
        const bool present = std::any_of(games.begin(), games.end(), [&](const Json &g) {
            return g.is_object() && g["discId"].as_string() == disc_id;
        });
        if (!present) return false;
        return overwrite || !has_art_file(data_dir_, disc_id, kind);
    };

    struct CacheKey {
        std::uint32_t sgdb_id = 0;
        std::uint32_t fallback_id = 0;
        std::string lang;
        steamgriddb::Kind kind = steamgriddb::Kind::Cover;
        auto operator<=>(const CacheKey &) const = default;
    };
    std::map<CacheKey, steamgriddb::FetchImageResult> cache;
    const auto fetch_cached = [&](const Target &target, steamgriddb::Kind kind) -> const steamgriddb::FetchImageResult & {
        const CacheKey key{target.sgdb_id, target.sgdb_fallback_id, target.art_lang, kind};
        auto it = cache.find(key);
        if (it == cache.end()) {
            it = cache.emplace(key, steamgriddb::fetch_best(target.sgdb_id, kind, api_key, work_dir, cancel,
                                                            target.art_lang, target.sgdb_fallback_id))
                     .first;
        }
        return it->second;
    };

    steamgriddb::ErrorCode first_error_code = steamgriddb::ErrorCode::None;
    std::string first_error;
    const int total = static_cast<int>(targets.size());
    int done = 0;
    for (const auto &t : targets) {
        if (cancel != nullptr && cancel->load()) break;
        ++done;
        bool saved_art = false;
        bool aborted = false;

        if (t.need_cover && still_needs(t.disc_id, "cover")) {
            const auto &res = fetch_cached(t, steamgriddb::Kind::Cover);
            if (cancel != nullptr && cancel->load()) break;
            if (res.error_code == steamgriddb::ErrorCode::None) {
                if (store_game_art_bytes(t.disc_id, "cover", res.bytes, res.is_png, overwrite)) {
                    ++summary.covers_updated;
                    saved_art = true;
                }
            } else if (is_fatal(res.error_code)) {
                summary.error_code = res.error_code;
                summary.error = res.error;
                aborted = true;
            } else if (first_error_code == steamgriddb::ErrorCode::None) {
                first_error_code = res.error_code;
                first_error = res.error;
            }
        }

        if (!aborted && !(cancel != nullptr && cancel->load()) && t.need_banner && still_needs(t.disc_id, "banner")) {
            const auto &res = fetch_cached(t, steamgriddb::Kind::Banner);
            if (cancel != nullptr && cancel->load()) break;
            if (res.error_code == steamgriddb::ErrorCode::None) {
                if (store_game_art_bytes(t.disc_id, "banner", res.bytes, res.is_png, overwrite)) {
                    ++summary.banners_updated;
                    saved_art = true;
                }
            } else if (is_fatal(res.error_code)) {
                summary.error_code = res.error_code;
                summary.error = res.error;
                aborted = true;
            } else if (first_error_code == steamgriddb::ErrorCode::None) {
                first_error_code = res.error_code;
                first_error = res.error;
            }
        }

        if (cancel != nullptr && cancel->load()) break;
        if (progress) progress(t.disc_id, t.title, done, total, saved_art);
        if (aborted) break;
    }

    if (summary.error_code == steamgriddb::ErrorCode::None && summary.covers_updated == 0 &&
        summary.banners_updated == 0 && first_error_code != steamgriddb::ErrorCode::None) {
        summary.error_code = first_error_code;
        summary.error = first_error;
    }
    std::error_code ec;
    fs::remove(work_dir, ec); // removes only when empty
    return summary;
}

// A room code as the game takes it: 8 characters of Crockford base32, "K7QF-29XM" -> "K7QF29XM" (O reads as 0, I and L
// as 1). Empty when the text is not one. The same rule as the game's (platforms/psp/runtime/src/adhocctl.cpp).
namespace {

std::string room_code(const std::string &text) {
    static const std::string alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    std::string code;
    for (const char raw : text) {
        if (raw == '-' || raw == ' ') continue;
        char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if (alphabet.find(c) == std::string::npos) return {};
        code.push_back(c);
    }
    return code.size() == 8 ? code : std::string();
}

} // namespace

void Launcher::apply_settings(const std::string &disc_id, const Json &partial) {
    Json &launcher_settings = data_["settings"];
    // The copy's settings start as what the launcher.json "settings" hold, so nobody loses what they had set.
    Json *own = nullptr;
    if (!disc_id.empty()) {
        Json &all = data_["gameSettings"];
        if (!all[disc_id].is_object()) {
            Json seed = starting_settings(data_, disc_id);
            for (const auto &[k, v] : launcher_settings.as_object()) {
                if (is_launcher_setting(k)) seed.object().erase(k);
            }
            all[disc_id] = seed;
        }
        own = &all[disc_id];
    }
    Json &s = own != nullptr ? *own : launcher_settings;
    // A launcher-wide choice, not a per-copy one: both cards and Home follow it.
    if (partial["useCustomArt"].is_bool()) launcher_settings["useCustomArt"] = partial["useCustomArt"];
    if (partial["showGameIcon"].is_bool()) launcher_settings["showGameIcon"] = partial["showGameIcon"];
    if (partial["autoFetchArtwork"].is_bool()) launcher_settings["autoFetchArtwork"] = partial["autoFetchArtwork"];
    if (partial["steamGridDbApiKey"].is_string()) {
        if (const auto clean = steamgriddb::sanitize_api_key(partial["steamGridDbApiKey"].as_string())) {
            launcher_settings["steamGridDbApiKey"] = *clean;
        }
    }
    const auto num = [&](const char *key, double lo, double hi) {
        if (partial[key].is_number()) s[key] = std::clamp(std::round(partial[key].as_number()), lo, hi);
    };
    num("scale", 1, 10); // whole multiples of the PSP's 480x272, as PPSSPP offers
    if (partial["fps"].is_number()) { // whole multiples of the game's 30 fps, 30..180
        s["fps"] = std::clamp(std::round(partial["fps"].as_number() / 30.0), 1.0, 6.0) * 30.0;
    }
    num("musicVolume", 0, 100);
    num("sfxVolume", 0, 100);
    num("volume", 0, 100);
    num("renderScale", 0, 8);
    num("shadowQuality", 0, 2);
    num("shadowDarkness", 0, 100);
    if (partial["frameCap"].is_number()) s["frameCap"] = partial["frameCap"].as_number() < 45 ? 30 : 60;
    if (partial["hudSize"].is_number()) { // the in-game menu's steps: 50, 60, ... 100
        s["hudSize"] = std::clamp(std::round(partial["hudSize"].as_number() / 10.0), 5.0, 10.0) * 10.0;
    }
    if (partial["cornerSize"].is_number()) { // 50, 60, ... 150
        s["cornerSize"] = std::clamp(std::round(partial["cornerSize"].as_number() / 10.0), 5.0, 15.0) * 10.0;
    }
    if (partial["screenLayout"].is_string()) {
        const std::string layout = partial["screenLayout"].as_string();
        for (const char *known : {"stacked", "top-corner", "top", "bottom-corner", "side", "hidden"}) {
            if (layout == known) s["screenLayout"] = layout;
        }
    }
    if (partial["screenFilter"].is_string() && (partial["screenFilter"].as_string() == "smooth" || partial["screenFilter"].as_string() == "sharp")) {
        s["screenFilter"] = partial["screenFilter"];
    }
    for (const char *key : {"analogCameraTurnSpeed", "analogCameraTiltSpeed"}) { // 50, 60, ... 200
        if (partial[key].is_number()) s[key] = std::clamp(std::round(partial[key].as_number() / 10.0), 5.0, 20.0) * 10.0;
    }
    if (partial["analogAimSpeed"].is_number()) { // 20, 30, ... 200
        s["analogAimSpeed"] = std::clamp(std::round(partial["analogAimSpeed"].as_number() / 10.0), 2.0, 20.0) * 10.0;
    }
    if (partial["mouseCameraSpeed"].is_number()) { // 25, 50, ... 300
        s["mouseCameraSpeed"] = std::clamp(std::round(partial["mouseCameraSpeed"].as_number() / 25.0), 1.0, 12.0) * 25.0;
    }
    if (partial["anisotropy"].is_number()) { // 1 (off), 2, 4, 8 or 16: the nearest power of two
        const double level = std::clamp(partial["anisotropy"].as_number(), 1.0, 16.0);
        s["anisotropy"] = std::exp2(std::round(std::log2(level)));
    }
    if (partial.has("textureFilter")) {
        if (partial["textureFilter"].is_string()) {
            const std::string mode = partial["textureFilter"].as_string();
            if (mode == "auto" || mode == "linear" || mode == "nearest") {
                s["textureFilter"] = mode;
                s["smoothTextures"] = (mode == "linear");
            }
        }
    } else if (partial["smoothTextures"].is_bool()) {
        const bool smooth = partial["smoothTextures"].as_bool();
        s["smoothTextures"] = smooth;
        s["textureFilter"] = smooth ? "linear" : "auto";
    }
    for (const char *key : {"fullscreen", "smaa", "fpsCounter", "packMipmaps", "projectedShadows", "wholeMapShadows", "widescreen", "integerScale", "controlsHintSeen", "nativeFrameRate", "removeMh3uDefenseBonus", "trueWeaponValues", "fastSupplyBox", "fastTransitions", "hideHelmet", "questReturn", "sendAllToBox", "keyQuests", "loadouts", "hallChat", "hallChangeEquipment", "hallSmithy", "hallFelyneMeal", "sharpnessGauge", "smithyBrowse", "smithyLayout",
                            "analogCamera", "pspControls", "mouseCamera", "hornSongs", "gatheringAssistance", "holdToGather", "skipIntro", "fucDosAudio", "fucHornTweak", "fucLaoEarlyKill", "fucFullChest",
                            "fucDrinkBuff", "fdxHoldToGather", "fdxTrueRaw", "fdxLaoEarlyKill", "fdxSnsDebuff", "fdxFileReplacer",
                            "fdxFelyneSkills", "fdxDrinkBuff", "fdxInstantSupply", "fdxOfflineTreasure"}) {
        if (partial[key].is_bool()) s[key] = partial[key];
    }
    num("weaponTree", 0, 2);
    if (partial["weaponTree"].is_bool()) s["weaponTree"] = partial["weaponTree"].as_bool() ? 1 : 0; // a game from before it was a choice
    if (const auto *game = entry_for(disc_id); game && has_damage_numbers(*game)) {
        for (const char *key : {"damageNumbers", "damageOnlyMine"})
            if (partial[key].is_bool()) s[key] = partial[key];
        const auto slider = [&](const char *key, double step, double lo, double hi) {
            if (partial[key].is_number())
                s[key] = std::clamp(std::round(partial[key].as_number() / step) * step, lo, hi);
        };
        slider("damageStyle", 1, 0, 1);
        slider("damageSize", 5, 30, 300);
        slider("damageDuration", 100, 400, 2000);
        slider("damageSpread", 10, 0, 200);
    }
    num("fucCamera", 1, 5);
    num("fdxDosBonus", 0, 2);
    num("fdxFov", 0, 255);
    num("fdxCamera", 1, 5);
    for (const auto &[key, names] : {std::pair{"fucSaveRegion", std::vector<const char *>(fuc::kSaveRegions.begin(), fuc::kSaveRegions.end())},
                                     std::pair{"fucFov", std::vector<const char *>(fuc::kFieldsOfView.begin(), fuc::kFieldsOfView.end())}}) {
        if (!partial[key].is_string()) continue;
        const std::string value = partial[key].as_string();
        if (std::find(names.begin(), names.end(), value) != names.end()) s[key] = value;
    }
    if (partial["hornSongsPlace"].is_string() && overlay::parse_song_spot(partial["hornSongsPlace"].as_string())) {
        s["hornSongsPlace"] = partial["hornSongsPlace"];
    }
    if (partial["language"].is_string()) {
        const std::string language = partial["language"].as_string();
        for (const char *known : {"", "en", "fr", "de", "es", "it"}) {
            if (language == known) {
                s["language"] = language;
                break;
            }
        }
    }
    if (partial["copyImage"].is_bool()) launcher_settings["copyImage"] = partial["copyImage"];
    if (partial["shareFriendLocation"].is_bool()) launcher_settings["shareFriendLocation"] = partial["shareFriendLocation"];
    if (partial["checkUpdates"].is_bool()) launcher_settings["checkUpdates"] = partial["checkUpdates"];
    if (partial["discordPresence"].is_bool()) launcher_settings["discordPresence"] = partial["discordPresence"];
    if (partial["graphicsCard"].is_string()) {
        const std::string choice = partial["graphicsCard"].as_string(), before = launcher_settings["graphicsCard"].as_string();
        if (std::ranges::find(graphics::kChoices, choice) != std::end(graphics::kChoices)) {
            if (choice == "auto") graphics::take_back(programs_dir(), before);
            launcher_settings["graphicsCard"] = choice;
        }
    }
    if (partial["adhocServer"].is_string() && valid_server(partial["adhocServer"].as_string())) launcher_settings["adhocServer"] = partial["adhocServer"];
    if (partial["vpnHost"].is_string() && valid_server(partial["vpnHost"].as_string())) launcher_settings["vpnHost"] = partial["vpnHost"];
    if (partial["adhocRoom"].is_string()) { // "" or a valid code; anything else is ignored
        const std::string text = partial["adhocRoom"].as_string(), code = room_code(text);
        if (text.empty() || !code.empty()) launcher_settings["adhocRoom"] = code;
    }
    if (partial["friendRelays"].is_array()) { // wss:// addresses only, at most 8; a list with any other is ignored
        const auto &list = partial["friendRelays"].as_array();
        const bool valid = list.size() <= 8 && std::all_of(list.begin(), list.end(), [](const Json &r) {
            const std::string url = r.as_string();
            return url.size() > 6 && url.size() <= 200 && url.rfind("wss://", 0) == 0 &&
                   std::all_of(url.begin(), url.end(), [](char c) { return c > 0x20 && c < 0x7F && c != '"' && c != '\\'; });
        });
        if (valid) launcher_settings["friendRelays"] = partial["friendRelays"];
    }
    if (partial["keys"].is_object()) {
        Json &keys = s["keys"];
        for (const auto &[action, value] : partial["keys"].as_object()) {
            const bool known = std::any_of(host::kKeyActions.begin(), host::kKeyActions.end(),
                                           [&](std::string_view name) { return action == name; });
            if (!known || !value.is_string()) continue;
            const std::string code = value.as_string();
            if (!valid_key_code(code)) continue;
            keys[action] = code;
        }
    }
    if (partial["pad"].is_object()) {
        Json &pad = s["pad"];
        for (const auto &[action, value] : partial["pad"].as_object()) {
            const bool known = std::any_of(host::kPadActions.begin(), host::kPadActions.end(),
                                           [&](std::string_view name) { return action == name; });
            if (!known || !value.is_string() || !valid_pad_value(action, value.as_string())) continue;
            pad[action] = value.as_string();
        }
    }
    // All of them at once: an action left out goes back to what it does without bindings of its own.
    if (const auto *game = entry_for(disc_id); game && partial["actions"].is_object()) s["actions"] = checked_actions(game->game, partial["actions"]);
    save();
}

namespace {

bool public_key(const std::string &text) {
    return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// Printable text, at most `bytes` long (UTF-8 bytes; cut at a character boundary).
std::string printable(const std::string &text, std::size_t bytes) {
    std::string out;
    for (const char c : text) {
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) out.push_back(c);
    }
    if (out.size() > bytes) {
        out.resize(bytes);
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) out.pop_back();
    }
    return out;
}

} // namespace

void Launcher::write_game_friends(const Json &entries) {
    std::string out;
    std::size_t lines = 0;
    for (const auto &e : entries.as_array()) {
        if (lines >= 64) break; // the menu shows far fewer
        const std::string kind = e["kind"].as_string(), key = e["key"].as_string(), state = e["state"].as_string();
        const std::string server = e["server"].as_string(), room = e["room"].as_string();
        if ((kind != "friend" && kind != "invite") || !public_key(key)) continue;
        if (state != "offline" && state != "launcher" && state != "playing") continue;
        if (!valid_server(server) || (!room.empty() && room_code(room) != room)) continue;
        out += kind + "\t" + key + "\t" + state + "\t" + server + "\t" + room + "\t" + printable(e["name"].as_string(), 48) + "\n";
        ++lines;
    }
    std::error_code ec;
    const fs::path file = game_friends_file(), temp = file.string() + ".tmp";
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        f << out;
        if (!f) return;
    }
    fs::rename(temp, file, ec); // in one step: the game never reads half a file
}

std::vector<std::pair<std::string, std::string>> Launcher::take_friend_actions() {
    std::vector<std::pair<std::string, std::string>> actions;
    std::error_code ec;
    const fs::path file = friend_actions_file(), taking = file.string() + ".taking";
    if (!fs::exists(file, ec)) return actions;
    fs::rename(file, taking, ec); // the game appends to a new file meanwhile; if it holds this one now, next time
    if (ec) return actions;
    std::ifstream in(taking, std::ios::binary);
    for (std::string line; std::getline(in, line) && actions.size() < 32;) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        const std::string action = line.substr(0, space), key = line.substr(space + 1);
        if ((action == "invite" || action == "dismiss") && public_key(key)) actions.emplace_back(action, key);
    }
    in.close();
    fs::remove(taking, ec);
    return actions;
}

void Launcher::set_friends(const Json &friends, const Json &blocked) {
    constexpr std::size_t kMaxFriends = 200, kMaxBlocked = 500;
    Json kept(Json::Array{}), kept_blocked(Json::Array{});
    for (const auto &f : friends.as_array()) {
        if (kept.array().size() >= kMaxFriends) break;
        const std::string key = f["key"].as_string();
        if (!public_key(key)) continue;
        const bool twice = std::any_of(kept.array().begin(), kept.array().end(), [&](const Json &k) { return k["key"].as_string() == key; });
        if (twice) continue;
        Json friend_entry;
        friend_entry["key"] = key;
        friend_entry["name"] = printable(f["name"].as_string(), 48);
        friend_entry["added"] = f["added"].is_number() ? f["added"] : Json(0.0);
        kept.array().push_back(friend_entry);
    }
    for (const auto &b : blocked.as_array()) {
        if (kept_blocked.array().size() < kMaxBlocked && public_key(b.as_string())) kept_blocked.array().push_back(b);
    }
    std::lock_guard lock(mutex_);
    data_["friends"] = kept;
    data_["blocked"] = kept_blocked;
    save();
}

void Launcher::set_pseudonym(const std::string &name) {
    std::string clean;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) clean.push_back(c);
    }
    if (clean.size() > 48) clean.resize(48); // UTF-8 bytes; the UI limits to 16 characters
    if (clean.empty()) return;
    std::lock_guard lock(mutex_);
    data_["pseudonym"] = clean;
    save();
}

namespace {

// Whether the file is a 3DS one: a cartridge image (NCSD: .cci, .3ds), a title (NCCH: .cxi) or an installable one (.cia).
bool is_3ds_file(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    unsigned char header[0x110] = {};
    if (!in.read(reinterpret_cast<char *>(header), sizeof header)) return false;
    static constexpr unsigned char kCia[] = {0x20, 0x20, 0, 0, 0, 0}; // the size of its header, then its type
    return std::memcmp(header + 0x100, "NCSD", 4) == 0 || std::memcmp(header + 0x100, "NCCH", 4) == 0 ||
           std::memcmp(header, kCia, sizeof kCia) == 0;
}

// The title id a cartridge image gives in its own header, which is never encrypted; nullopt for the other 3DS files.
std::optional<std::uint64_t> cartridge_title_id(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    unsigned char header[0x110] = {};
    if (!in.read(reinterpret_cast<char *>(header), sizeof header)) return std::nullopt;
    if (std::memcmp(header + 0x100, "NCSD", 4) != 0) return std::nullopt;
    std::uint64_t id = 0;
    for (int i = 7; i >= 0; --i) id = (id << 8) | header[0x108 + i];
    return id;
}

std::string title_id_text(std::uint64_t title_id) {
    char text[17];
    std::snprintf(text, sizeof text, "%016llX", static_cast<unsigned long long>(title_id));
    return text;
}

// The 3DS game whose title id, or whose update's, is `title_id`; null when MHForever does not know it.
const CatalogEntry *entry_of_title(std::uint64_t title_id, bool update) {
    const std::string wanted = title_id_text(title_id);
    for (const auto &e : catalog()) {
        if (!is_3ds(e)) continue;
        std::string id = update ? e.update_title_id : e.program_id;
        std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (id == wanted) return &e;
    }
    return nullptr;
}

bool says_encrypted(const std::exception &e) { return std::string_view(e.what()).find("encrypted") != std::string_view::npos; }

bool is_executable(const std::vector<std::uint8_t> &code, std::uint64_t size, const char *sha1) {
    if (size == 0 || code.size() != size) return false;
    Sha1 h;
    h.update(code.data(), code.size());
    const auto digest = h.finish();
    return to_hex(digest.data(), digest.size()) == sha1;
}

// How a cartridge's executable compares with the ones the recompiled code was made from ("verification" in launcher.json),
// and whether it carries the game's update. Nothing else is compared: a trimmed dump, or one another tool decrypted, is
// another file with the same executable, and a copy with the game's update in it has the update's.
std::pair<std::string, bool> check_cartridge(std::optional<ctr::CtrImage> &image, const CatalogEntry &entry) {
    if (!image) return {install::kCopyIncomplete, false};
    try {
        const auto code = image->code();
        if (is_executable(code, entry.dev_executable_size, entry.dev_executable_sha1)) return {install::kCopyVerified, false};
        if (is_executable(code, entry.update_executable_size, entry.update_executable_sha1)) return {install::kCopyVerified, true};
        // Updated, and changed by somebody else: the update's code is the nearest.
        return {install::kCopyDifferent, *entry.update_title_id != '\0' && image->exheader().remaster_version != 0};
    } catch (const std::exception &) {
        return {install::kCopyIncomplete, false};
    }
}

// What a copy's check was made on, kept next to its result: the check's own version (raise it when check_disc() or the
// values in region.toml change, and every copy is checked again) and the file's size and date. Empty when it is not there.
std::string check_stamp(const fs::path &file) {
    constexpr int kCheckVersion = 1;
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec) return {};
    const auto time = fs::last_write_time(file, ec);
    if (ec) return {};
    return std::to_string(kCheckVersion) + " " + std::to_string(size) + " " + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

// Whether the file is a Wii U one: a .wua, which says so in its last four bytes.
bool is_wiiu_file(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    unsigned char end[4] = {};
    static constexpr unsigned char kWua[] = {0x16, 0x9f, 0x52, 0xd6};
    return in.seekg(-4, std::ios::end) && in.read(reinterpret_cast<char *>(end), sizeof end) && std::memcmp(end, kWua, sizeof kWua) == 0;
}

std::vector<std::uint8_t> read_whole(wiiu::WuaArchive &archive, const wiiu::WuaArchive::File *file, std::uint64_t most) {
    if (file == nullptr || file->size > most) return {};
    std::vector<std::uint8_t> out(static_cast<std::size_t>(file->size));
    archive.read(*file, 0, out.data(), out.size());
    return out;
}

// A game in a .wua: the name of its folder and its title id, which its meta.xml says (the folder's name can be anything).
struct WiiuTitle {
    std::string folder, id;
};
std::vector<WiiuTitle> wiiu_titles(wiiu::WuaArchive &archive) {
    std::vector<WiiuTitle> out;
    for (const std::string &folder : archive.titles()) {
        const auto meta = read_whole(archive, archive.find(folder + "/meta/meta.xml"), 1u << 20);
        const std::string_view text(reinterpret_cast<const char *>(meta.data()), meta.size());
        const auto tag = text.find("<title_id");
        const auto from = tag == std::string_view::npos ? tag : text.find('>', tag);
        if (from == std::string_view::npos || from + 17 > text.size()) continue;
        std::string id(text.substr(from + 1, 16));
        std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (id.find_first_not_of("0123456789ABCDEF") == std::string::npos) out.push_back({folder, id});
    }
    return out;
}

// How the program in a .wua compares with the one the recompiled code was made from.
std::string check_wiiu_title(wiiu::WuaArchive &archive, const std::string &folder, const CatalogEntry &entry) {
    for (const auto &[name, file] : archive.list(folder + "/code")) {
        if (file == nullptr || !name.ends_with(".rpx")) continue;
        if (file->size != entry.dev_executable_size) return install::kCopyDifferent;
        return is_executable(read_whole(archive, file, 1u << 30), entry.dev_executable_size, entry.dev_executable_sha1) ? install::kCopyVerified
                                                                                                                       : install::kCopyDifferent;
    }
    return install::kCopyIncomplete;
}
std::string check_wiiu_copy(const fs::path &file, const CatalogEntry &entry) {
    try {
        wiiu::WuaArchive archive(file);
        for (const WiiuTitle &title : wiiu_titles(archive)) {
            if (title.id == entry.program_id) return check_wiiu_title(archive, title.folder, entry);
        }
    } catch (const std::exception &) {
        // Damaged.
    }
    return install::kCopyIncomplete;
}

// The game's picture in the console's menu: a TGA of 128x128, 32 bits, from the bottom up.
std::string wiiu_icon_png(wiiu::WuaArchive &archive, const std::string &folder) {
    constexpr int kSide = 128;
    const auto tga = read_whole(archive, archive.find(folder + "/meta/iconTex.tga"), 1u << 20);
    if (tga.size() < 18 + kSide * kSide * 4 || tga[0] != 0 || tga[2] != 2 || tga[12] != kSide || tga[14] != kSide || tga[16] != 32) return {};
    std::vector<std::uint8_t> rgb;
    rgb.reserve(kSide * kSide * 3);
    for (int y = kSide - 1; y >= 0; --y) {
        for (int x = 0; x < kSide; ++x) {
            const std::uint8_t *p = tga.data() + 18 + (y * kSide + x) * 4;
            rgb.insert(rgb.end(), {p[2], p[1], p[0]});
        }
    }
    return rgb_png_url(rgb, kSide);
}

std::string game_name(const CatalogEntry &e) { return std::string(e.title) + " (" + region_name(e) + ")"; }

} // namespace

Launcher::AddResult Launcher::add_3ds_game(const fs::path &file, const Progress &progress) {
    AddResult result;
    std::error_code ec;
    std::optional<std::uint64_t> title_id = cartridge_title_id(file);
    std::optional<ctr::CtrImage> image;
    std::string problem;
    try {
        image.emplace(file);
        if (!title_id) title_id = image->program_id();
    } catch (const std::exception &e) {
        problem = says_encrypted(e) ? "This file is encrypted: decrypt it first (GodMode9 on a 3DS: \"Decrypt file\")."
                                    : "This 3DS file could not be read: " + std::string(e.what()) + ".";
        if (!title_id) {
            result.error = problem;
            return result;
        }
    }
    const bool is_update = (*title_id >> 32) == 0x0004000E;
    const CatalogEntry *entry = entry_of_title(*title_id, is_update);
    if (entry == nullptr) {
        result.error = is_update ? "This update (" + title_id_text(*title_id) + ") is not one MHForever can run."
                                 : "This cartridge (" + title_id_text(*title_id) + ") is not one MHForever can run.";
        return result;
    }
    const auto describe = [&](const Json &record) {
        const std::string update = update_state(record);
        Json out;
        out["id"] = entry->game;
        out["title"] = entry->title;
        out["region"] = region_name(*entry);
        out["market"] = entry->market;
        out["discId"] = entry->disc_id;
        out["version"] = update.empty() ? entry->version : entry->update_version;
        out["isoPath"] = record["isoPath"];
        out["verification"] = record["verification"];
        out["notice"] = copy_notice(*entry, record["verification"].as_string());
        out["supported"] = std::string(entry->status) != "planned";
        out["platform"] = entry->platform;
        return out;
    };
    if (is_update) {
        if (const std::string error = set_game_update(entry->disc_id, file); !error.empty()) {
            result.error = error;
            return result;
        }
        std::lock_guard lock(mutex_);
        for (const auto &g : data_["games"].as_array()) {
            if (g["discId"].as_string() == entry->disc_id) result.game = describe(g);
        }
        return result;
    }
    if (!image && says_encrypted(std::runtime_error(problem))) {
        result.error = problem;
        return result;
    }
    // The runtime reads the files it needs from the cartridge in place (no installation step).
    if (progress.report) progress.report("checking", 0);
    const auto [verification, included] = check_cartridge(image, *entry);
    std::string icon;
    if (image) {
        try {
            icon = ctr_icon_png(*image);
        } catch (const std::exception &) {
        }
    }
    image.reset();
    std::string update = included ? "included" : ""; // update_state()
    if (progress.report) progress.report("checking", 1);
    // Now, with the progress in sight; if it cannot be, Play tries again and says why.
    (void)(update == "included" ? prepare_update_code(*entry, progress) : prepare_code(*entry, progress));
    fs::path stored = file;
    if (is_incoming(file, data_dir_)) {
        stored = install::game_dir(data_dir_, entry->disc_id) / ("cartridge" + file.extension().string());
        fs::create_directories(stored.parent_path(), ec);
        fs::rename(file, stored, ec);
        if (ec) {
            result.error = "Could not keep the copy: " + ec.message() + ".";
            return result;
        }
    }
    {
        std::lock_guard lock(mutex_);
        auto &games = data_["games"].array();
        bool had_update = false;
        for (const auto &g : games) had_update |= g["discId"].as_string() == entry->disc_id && update_state(g) == "added";
        games.erase(std::remove_if(games.begin(), games.end(),
                                   [&](const Json &g) { return g["discId"].as_string() == entry->disc_id; }),
                    games.end());
        // The same cartridge added again keeps the update added to it; one that carries it needs no other.
        if (had_update && update.empty()) update = "added";
        if (update == "included") fs::remove(update_file(data_dir_, entry->disc_id), ec);
        mod_shelves_.erase(entry->disc_id); // read again: another copy may take other mods
        if (update.empty()) fs::remove_all(updated_code_dir(programs_dir(), data_dir_, entry->disc_id), ec); // an updated copy was here
        Json g;
        g["discId"] = entry->disc_id;
        g["isoPath"] = platform::to_utf8(fs::weakly_canonical(stored, ec));
        g["verification"] = verification;
        g["checked"] = check_stamp(stored);
        if (!icon.empty()) g["iconUrl"] = icon;
        if (!update.empty()) g["update"] = update;
        result.game = describe(g);
        games.insert(games.begin(), g);
        save();
    }
    return result;
}

Launcher::AddResult Launcher::add_wiiu_game(const fs::path &file, const Progress &progress) {
    AddResult result;
    std::error_code ec;
    const CatalogEntry *entry = nullptr;
    std::string verification, icon;
    try {
        wiiu::WuaArchive archive(file);
        const auto titles = wiiu_titles(archive);
        std::string folder;
        for (const WiiuTitle &title : titles) {
            for (const auto &e : catalog()) {
                if (entry == nullptr && is_wiiu(e) && title.id == e.program_id) entry = &e, folder = title.folder;
            }
        }
        if (entry == nullptr) {
            result.error = titles.empty() ? "This .wua file holds no Wii U game." : "This Wii U game (" + titles.front().id + ") is not one MHForever can run.";
            return result;
        }
        if (progress.report) progress.report("checking", 0);
        verification = check_wiiu_title(archive, folder, *entry);
        try {
            icon = wiiu_icon_png(archive, folder);
        } catch (const std::exception &) {
        }
    } catch (const std::exception &e) {
        if (entry == nullptr) {
            result.error = "This Wii U file could not be read: " + std::string(e.what()) + ".";
            return result;
        }
        verification = install::kCopyIncomplete;
    }
    // The runtime reads the files it needs from the archive in place (no installation step).
    if (progress.report) progress.report("checking", 1);
    (void)prepare_code(*entry, progress);
    fs::path stored = file;
    if (is_incoming(file, data_dir_)) {
        stored = install::game_dir(data_dir_, entry->disc_id) / "disc.wua";
        fs::create_directories(stored.parent_path(), ec);
        fs::rename(file, stored, ec);
        if (ec) {
            result.error = "Could not keep the copy: " + ec.message() + ".";
            return result;
        }
    }
    std::lock_guard lock(mutex_);
    auto &games = data_["games"].array();
    games.erase(std::remove_if(games.begin(), games.end(), [&](const Json &g) { return g["discId"].as_string() == entry->disc_id; }), games.end());
    Json g;
    g["discId"] = entry->disc_id;
    g["isoPath"] = platform::to_utf8(fs::weakly_canonical(stored, ec));
    g["verification"] = verification;
    g["checked"] = check_stamp(stored);
    if (!icon.empty()) g["iconUrl"] = icon;
    games.insert(games.begin(), g);
    save();
    Json out;
    out["id"] = entry->game;
    out["title"] = entry->title;
    out["region"] = region_name(*entry);
    out["market"] = entry->market;
    out["discId"] = entry->disc_id;
    out["version"] = entry->version;
    out["isoPath"] = g["isoPath"];
    out["verification"] = verification;
    out["notice"] = copy_notice(*entry, verification);
    out["supported"] = std::string(entry->status) != "planned";
    out["platform"] = entry->platform;
    result.game = out;
    return result;
}

std::string Launcher::set_game_update(const std::string &disc_id, const fs::path &file) {
    const CatalogEntry *entry = entry_for(disc_id);
    const DropIncoming drop_incoming{file, data_dir_};
    if (entry == nullptr || *entry->update_title_id == '\0') return "This game has no update MHForever can use.";
    std::error_code ec;
    const fs::path target = update_file(data_dir_, disc_id);
    const auto state_now = [&]() -> std::optional<std::string> { // mutex_ held
        for (const auto &g : data_["games"].as_array()) {
            if (g["discId"].as_string() == disc_id) return update_state(g);
        }
        return std::nullopt;
    };
    {
        std::lock_guard lock(mutex_);
        const auto now = state_now();
        if (!now) return "This is the update of " + game_name(*entry) + ". Add your copy of the game first, then its update.";
        if (*now == "included") return "Your copy of " + game_name(*entry) + " already has the update.";
        if (file.empty() && now->empty()) return {};
    }
    const fs::path staged = target.parent_path() / ".update-incoming";
    if (!file.empty()) {
        try {
            ctr::CtrImage image{file};
            if (!image.is_update()) return "This file is not a game update. Choose the update's .cia, from your own 3DS.";
            const CatalogEntry *of = entry_of_title(image.program_id(), true);
            if (of != nullptr && of != entry) return "This is the update of " + game_name(*of) + ", and your copy is " + game_name(*entry) + ".";
            if (of == nullptr) return "This is the update of another game (" + title_id_text(image.program_id()) + ").";
            if (!is_executable(image.code(), entry->update_executable_size, entry->update_executable_sha1)) {
                return "This is not the update " + std::string(entry->update_version) + " MHForever knows: its executable is another one.";
            }
        } catch (const std::exception &e) {
            return says_encrypted(e) ? "This update is encrypted: decrypt it first (GodMode9 on a 3DS: \"Decrypt file\")."
                                     : "This file is not a game update MHForever can read. Choose the update's .cia, from your own 3DS.";
        }
        if (const std::string error = prepare_update_code(*entry); !error.empty()) return error;
        fs::create_directories(target.parent_path(), ec);
        if (is_incoming(file, data_dir_)) fs::rename(file, staged, ec);
        else fs::copy_file(file, staged, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            const std::string why = ec.message();
            fs::remove(staged, ec);
            return "Could not copy the update: " + why;
        }
    }
    std::lock_guard lock(mutex_);
    // The game saves in the same place with and without its update, as on the console; a copy of the saves is kept first.
    const fs::path saves = install::game_saves_dir(saves_dir_, saves_id(disc_id));
    const fs::path backup = saves / "backups" / backup_stamp();
    for (const char *part : {"savedata", "extdata"}) {
        if (!fs::is_directory(saves / part, ec)) continue;
        fs::create_directories(backup, ec);
        fs::copy(saves / part, backup / part, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            const std::string why = ec.message();
            fs::remove(staged, ec);
            return "Could not back up your saves: " + why;
        }
    }
    if (file.empty()) {
        fs::remove(target, ec);
        fs::remove_all(updated_code_dir(programs_dir(), data_dir_, disc_id), ec); // what prepare_update_code() made
    } else {
        fs::rename(staged, target, ec);
        if (ec) {
            const std::string why = ec.message();
            fs::remove(staged, ec);
            return "Could not put the update in place: " + why;
        }
    }
    for (auto &g : data_["games"].array()) {
        if (g["discId"].as_string() != disc_id) continue;
        if (file.empty()) g.object().erase("update");
        else g["update"] = "added";
    }
    mod_shelves_.erase(disc_id); // a mod's code is for the game with its update, or without it
    save();
    return {};
}

namespace {

// A disc image some tool has made smaller (CSO, ZSO, DAX, JSO, CHD), often still named .iso.
bool is_compressed_image(const fs::path &file) {
    std::array<char, 8> head{};
    std::ifstream(file, std::ios::binary).read(head.data(), head.size());
    const std::string_view start(head.data(), head.size());
    return start.starts_with("CISO") || start.starts_with("ZISO") || start.starts_with("JISO") || start.starts_with(std::string_view("DAX\0", 4)) ||
           start == "MComprHD";
}

} // namespace

Launcher::AddResult Launcher::add_game(const fs::path &iso, const Progress &progress) {
    AddResult result;
    std::error_code ec;
    const DropIncoming drop_incoming{iso, data_dir_}; // an image is moved on from there into its game's folder
    (void)fs::file_size(iso, ec);
    if (ec) {
        result.error = "The file could not be read.";
        return result;
    }
    if (is_3ds_file(iso)) {
        if (progress.report) progress.report("reading", 0);
        return add_3ds_game(iso, progress);
    }
    if (is_wiiu_file(iso)) {
#if defined(__APPLE__)
        result.error = "The Wii U game needs OpenGL 4.5, which macOS does not have. The 3DS version of 3 Ultimate can be played.";
        return result;
#endif
        if (progress.report) progress.report("reading", 0);
        return add_wiiu_game(iso, progress);
    }
    if (progress.report) progress.report("reading", 0);
    std::string disc_id, version;
    const CatalogEntry *entry = nullptr;
    try {
        psp::IsoImage image(iso);
        if (const std::string boot = install::ps2_boot_file(image); !boot.empty()) {
            // The disc's id is its program's name: "SLPM_662.80" is SLPM-66280.
            for (const char c : boot) {
                if (c != '.') disc_id += c == '_' ? '-' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            entry = identify(image, disc_id);
        } else {
            const auto sfo_entry = image.find("/PSP_GAME/PARAM.SFO");
            if (!sfo_entry) throw std::runtime_error("no PARAM.SFO");
            const auto sfo = psp::ParamSfo::parse(image.read_file(*sfo_entry, 0, sfo_entry->size));
            if (!sfo) throw std::runtime_error("bad PARAM.SFO");
            disc_id = sfo->string("DISC_ID");
            version = sfo->string("DISC_VERSION");
            entry = identify(image, disc_id);
        }
    } catch (const std::exception &) {
        result.error = is_compressed_image(iso)
                           ? "This disc image is compressed. Turn it back into a plain .iso and choose that one."
                           : "This file is not a disc image MHForever knows. Choose the .iso of your own UMD or PS2 disc, the .cci of your own 3DS cartridge, or the .wua of your own Wii U disc.";
        return result;
    }
    if (entry == nullptr) {
        result.error = "This disc (" + disc_id + ") is not one MHForever can run.";
        return result;
    }
    if (progress.report) progress.report("checking", 0);
    const std::string verification = install::check_disc(iso, *entry, decryptor_);
    if (progress.report) progress.report("checking", 1);
    // Set the game up from the image: prepare its executable (unless a usable one is already known, as in developer
    // builds) and keep a copy of the image when the player chose to. Planned regions are only recognised.
    fs::path stored_iso = iso;
    if (std::string(entry->status) != "planned") {
        bool have_executable = false;
        bool copy_image = false;
        {
            std::lock_guard lock(mutex_);
            have_executable = !find_executable(*entry).empty();
            copy_image = kAlwaysCopyImage || data_["settings"]["copyImage"].as_bool();
        }
        install::InstallOptions options;
        options.prepare_executable = !have_executable;
        options.copy_image = copy_image;
        options.move_image = drop_incoming.on;
        if (options.prepare_executable || options.copy_image) {
            auto installed = install::install_from_image(iso, *entry, data_dir_, options, decryptor_, progress);
            if (installed.error != install::InstallError::None) {
                result.error = installed.message;
                return result;
            }
            stored_iso = installed.image;
        }
    }
    const auto art = disc_art(stored_iso); // the image may have been moved there
    {
        std::lock_guard lock(mutex_);
        auto &games = data_["games"].array();
        games.erase(std::remove_if(games.begin(), games.end(),
                                   [&](const Json &g) { return g["discId"].as_string() == entry->disc_id; }),
                    games.end());
        Json g;
        g["discId"] = entry->disc_id;
        g["isoPath"] = platform::to_utf8(fs::weakly_canonical(stored_iso, ec));
        g["verification"] = verification;
        g["checked"] = check_stamp(stored_iso);
        if (!art.icon.empty()) g["iconUrl"] = art.icon;
        games.insert(games.begin(), g);
        save();
    }
    Json out;
    out["id"] = entry->game;
    out["title"] = entry->title;
    out["region"] = region_name(*entry);
    out["market"] = entry->market;
    out["discId"] = entry->disc_id;
    out["version"] = version.empty() ? std::string(entry->version) : version;
    out["isoPath"] = platform::to_utf8(stored_iso);
    out["verification"] = verification;
    out["notice"] = copy_notice(*entry, verification);
    out["supported"] = std::string(entry->status) != "planned";
    out["platform"] = entry->platform;
    result.game = out;
    return result;
}

bool Launcher::recheck_copies(const std::atomic<bool> *cancel) {
    struct Copy {
        std::string disc_id, image, checked;
    };
    std::vector<Copy> copies;
    {
        std::lock_guard lock(mutex_);
        for (const auto &g : data_["games"].as_array()) copies.push_back({g["discId"].as_string(), g["isoPath"].as_string(), g["checked"].as_string()});
    }
    bool changed = false;
    for (const auto &copy : copies) {
        if (cancel != nullptr && cancel->load()) break;
        const CatalogEntry *entry = entry_for(copy.disc_id);
        const fs::path file = platform::from_utf8(copy.image);
        const std::string stamp = check_stamp(file);
        if (entry == nullptr || stamp.empty() || stamp == copy.checked) continue; // a drive that is not connected waits for the next start
        std::string verification;
        if (is_3ds(*entry)) {
            std::optional<ctr::CtrImage> image;
            try {
                image.emplace(file);
            } catch (const std::exception &) {
                // Damaged: check_cartridge() says so.
            }
            verification = check_cartridge(image, *entry).first;
        } else if (is_wiiu(*entry)) {
            verification = check_wiiu_copy(file, *entry);
        } else {
            verification = install::check_disc(file, *entry, decryptor_);
        }
        if (verification == install::kCopyUnchecked) continue;
        std::lock_guard lock(mutex_);
        for (auto &g : data_["games"].array()) {
            if (g["discId"].as_string() != copy.disc_id || g["isoPath"].as_string() != copy.image) continue; // changed meanwhile
            changed |= g["verification"].as_string() != verification;
            g["verification"] = verification;
            g["checked"] = stamp;
            save();
        }
    }
    return changed;
}

void Launcher::remove_game(const std::string &id) {
    std::lock_guard lock(mutex_);
    auto &games = data_["games"].array();
    std::vector<std::string> removed; // disc ids whose installed data goes with them
    for (const auto &g : games) {
        const CatalogEntry *e = entry_for(g["discId"].as_string());
        if (e != nullptr && (id == e->game || id == e->disc_id)) removed.emplace_back(e->disc_id);
    }
    games.erase(std::remove_if(games.begin(), games.end(),
                               [&](const Json &g) {
                                   const CatalogEntry *e = entry_for(g["discId"].as_string());
                                   return e == nullptr || id == e->game || id == e->disc_id;
                               }),
                games.end());
    for (const auto &disc_id : removed) {
        std::error_code ec;
        fs::remove_all(install::game_dir(data_dir_, disc_id), ec); // only our own folder; never the player's image
        remove_art_files(data_dir_, disc_id, "cover");
        remove_art_files(data_dir_, disc_id, "banner");
#if defined(__ANDROID__)
        if (const CatalogEntry *e = entry_for(disc_id); e != nullptr && has_code_library(*e)) { // the app still carries it
            fs::remove(programs_dir() / "code" / code_library_name(*e, false), ec);
            fs::remove_all(updated_code_dir(programs_dir(), data_dir_, disc_id), ec);
        }
#endif
    }
    save();
}

bool Launcher::set_executable(const fs::path &path) {
    std::lock_guard lock(mutex_);
    std::error_code ec;
    const std::uint64_t size = fs::file_size(path, ec);
    if (ec) return false;
    // A 3DS title's recompiled code is built here, not prepared from the cartridge: its name says whose it is.
    for (const auto &e : catalog()) {
        if (!has_code_library(e)) continue;
        std::string name = platform::to_utf8(path.filename());
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const bool updated : {false, true}) {
            if (updated && *e.update_title_id == '\0') continue;
            std::string wanted = code_library_name(e, updated);
            std::transform(wanted.begin(), wanted.end(), wanted.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (name != wanted) continue;
            data_["codeLibraries"][updated ? e.update_title_id : e.disc_id] = platform::to_utf8(fs::weakly_canonical(path, ec));
            save();
            return true;
        }
    }
    for (const auto &e : catalog()) {
        if (is_ps2(e) || e.dev_executable_size == 0 || e.dev_executable_size != size) continue; // a PS2 disc's is read from the image
        const auto sha1 = sha1_file(path);
        if (sha1 && *sha1 == e.dev_executable_sha1) {
            data_["executablePath"] = platform::to_utf8(fs::weakly_canonical(path, ec));
            save();
            return true;
        }
    }
    return false;
}

// The games whose programs extract a wiki (and say so when their release is not mapped: exit code 3).
int Launcher::wiki_schema(const std::string &game_id) {
    static constexpr std::pair<std::string_view, int> kWikiSchemas[] = {{"mhfu", 12}, {"mhf2", 3}, {"mhf1", 4}, {"mhdos", 3},
                                                                       {"mh4u", 2}, {"mh3u", 4}, {"mhp3", 4}};
    for (const auto &[game, schema] : kWikiSchemas) {
        if (game == game_id) return schema;
    }
    return 0;
}

fs::path Launcher::wiki_file(const std::string &game_id) {
    std::lock_guard lock(mutex_);
    const CatalogEntry *entry = nullptr;
    if (chosen_copy(data_, game_id, &entry) == nullptr || entry == nullptr || wiki_schema(entry->game) == 0) return {};
    return data_dir_ / "wiki" / (std::string(entry->disc_id) + ".json");
}

bool Launcher::wiki_current(const fs::path &file, const std::string &game_id) {
    // Several games share a schema number. Check both fields in the reader's compact JSON header.
    const int schema = wiki_schema(game_id);
    if (!schema) return false;
    const std::string prefix = "{\"schema\":" + std::to_string(schema) + ",\"game\":\"" + game_id + "\"";
    std::ifstream in(file, std::ios::binary);
    std::string head(prefix.size(), '\0');
    return in.read(head.data(), static_cast<std::streamsize>(head.size())) && head == prefix;
}

Launcher::WikiPlan Launcher::plan_wiki(const std::string &game_id) {
    const fs::path file = wiki_file(game_id);
    WikiPlan plan;
    plan.launch = plan_launch_files(game_id);
    if (!plan.launch.error.empty()) return plan;
    if (file.empty()) {
        plan.launch.error = "This game has no wiki yet.";
        return plan;
    }
    plan.file = file;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    plan.launch.log = fs::path(file).replace_extension(".log"); // one per copy: a game read after it keeps this one's
    plan.launch.args.push_back("--extract-wiki");
    plan.launch.args.push_back(platform::to_utf8(file));
    return plan;
}

namespace {

constexpr const char *kWishlistEntries = "wishlist.json"; // beside the two files the game shares (host/wishlist.hpp)
constexpr std::size_t kMostWishes = 500, kMostWishMaterials = 200;

std::string read_text(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// In one step: whoever reads it never sees half a file.
bool replace_text(const fs::path &file, const std::string &text) {
    fs::path temp = file;
    temp += ".tmp";
    std::error_code ec;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) {
            fs::remove(temp, ec);
            return false;
        }
    }
    for (int attempt = 0; attempt < 5; ++attempt) { // Windows refuses while the game has the old one open
        fs::rename(temp, file, ec);
        if (!ec) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    fs::remove(temp, ec);
    return false;
}

int whole_number(const Json &n, int least, int most) {
    const double value = n.as_number(-1);
    return value >= least && value <= most && value == std::floor(value) ? static_cast<int>(value) : -1;
}

// The entry as it is kept, its items or its piece added to `wanted`; null for one that cannot be read.
Json clean_wish(const Json &entry, host::Wanted &wanted) {
    constexpr int kMostId = 0xFFFF, kMostQuantity = 9999;
    const std::string type = entry["type"].as_string();
    const int id = whole_number(entry["id"], 0, kMostId);
    if (id < 0) return {};
    Json out;
    out["type"] = type;
    out["id"] = id;
    out["name"] = entry["name"].as_string();
    if (type == "item") {
        const int quantity = whole_number(entry["quantity"], 1, kMostQuantity);
        if (id == 0 || quantity < 0) return {};
        out["quantity"] = quantity;
        wanted.add_item(id, quantity, entry["name"].as_string());
        return out;
    }
    if ((type != "piece" && type != "materials") || entry["kind"].as_string().empty()) return {};
    out["kind"] = entry["kind"];
    if (type == "piece") {
        wanted.add_piece(entry["kind"].as_string(), id, entry["name"].as_string());
        return out;
    }
    out["recipe"] = entry["recipe"].as_string();
    Json::Array items;
    for (const Json &m : entry["items"].as_array()) {
        const int item = whole_number(m["id"], 1, kMostId), quantity = whole_number(m["quantity"], 1, kMostQuantity);
        if (item < 0 || quantity < 0) continue;
        if (items.size() == kMostWishMaterials) break;
        Json one;
        one["id"] = item;
        one["quantity"] = quantity;
        one["name"] = m["name"].as_string();
        items.push_back(std::move(one));
        wanted.add_item(item, quantity, m["name"].as_string());
    }
    if (items.empty()) return {};
    out["items"] = std::move(items);
    return out;
}

} // namespace

fs::path Launcher::wishlist_folder(const std::string &game_id, std::string *game) {
    std::lock_guard lock(mutex_);
    const CatalogEntry *entry = nullptr;
    if (chosen_copy(data_, game_id, &entry) == nullptr || entry == nullptr) return {};
    if (game != nullptr) *game = entry->game;
    return install::game_saves_dir(saves_dir_, saves_id(entry->disc_id)) / "MHForever" / "wishlist";
}

Json Launcher::wishlist(const std::string &game_id, const std::optional<std::string> &hunter) {
    std::string game;
    const fs::path folder = wishlist_folder(game_id, &game);
    Json out;
    out["synced"] = game == "mhfu"; // games/mhfu/host/wishlist.hpp
    out["hunter"] = "";
    out["hunters"] = Json::Array{};
    out["entries"] = Json::Array{};
    out["owned"] = nullptr;
    out["ownedBy"] = "";
    if (folder.empty()) return out;

    struct Hunter {
        std::string key, name;
        bool own{};
    };
    std::vector<Hunter> hunters;
    std::string last; // the hunter last played
    fs::file_time_type last_time{};
    std::error_code ec;
    for (fs::directory_iterator it(folder / host::kWishlistHunters, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string key = platform::to_utf8(it->path().filename());
        const auto name = host::hunter_of_key(key);
        if (!name) continue;
        std::error_code none;
        const bool own = fs::is_regular_file(it->path() / kWishlistEntries, none);
        const auto time = fs::last_write_time(it->path() / host::kWishlistOwnedFile, none);
        const bool played = !none;
        if (played && (last.empty() || time > last_time)) last = key, last_time = time;
        if (own || played) hunters.push_back({key, *name, own});
    }
    std::ranges::sort(hunters, {}, &Hunter::name);
    const auto find = [&](const std::string &key) { return std::ranges::find(hunters, key, &Hunter::key); };
    Json::Array known;
    for (const auto &h : hunters) {
        Json one;
        one["key"] = h.key;
        one["name"] = h.name;
        one["own"] = h.own;
        known.push_back(std::move(one));
    }
    out["hunters"] = std::move(known);

    std::string shown = hunter.value_or(last);
    if (const auto at = find(shown); at == hunters.end() || !at->own) shown.clear();
    out["hunter"] = shown;
    const fs::path list = shown.empty() ? folder : folder / host::kWishlistHunters / shown;
    if (const auto kept = Json::parse(read_text(list / kWishlistEntries)); kept && kept->is_array()) out["entries"] = *kept;
    const std::string &has = shown.empty() ? last : shown;
    // Before the lists of each hunter, the game wrote one file beside the shared list.
    const fs::path numbers = has.empty() ? folder : folder / host::kWishlistHunters / has;
    if (const auto owned = host::parse_owned(read_text(numbers / host::kWishlistOwnedFile))) {
        Json::Object items, pieces;
        for (const auto &[id, count] : owned->items) items[std::to_string(id)] = count;
        for (const auto &[piece, count] : owned->pieces) pieces[piece.first + ":" + std::to_string(piece.second)] = count;
        Json have;
        have["items"] = std::move(items);
        have["pieces"] = std::move(pieces);
        out["owned"] = std::move(have);
        if (!has.empty()) out["ownedBy"] = find(has)->name;
    }
    return out;
}

Json Launcher::set_wishlist(const std::string &game_id, const std::string &hunter, const Json &entries) {
    fs::path folder = wishlist_folder(game_id);
    const bool known = hunter.empty() || host::hunter_of_key(hunter).has_value();
    bool done = false;
    if (!folder.empty() && known) {
        if (!hunter.empty()) folder = folder / host::kWishlistHunters / hunter;
        std::error_code ec;
        if (entries.is_array()) {
            host::Wanted wanted;
            Json::Array kept;
            for (const Json &entry : entries.as_array()) {
                if (kept.size() == kMostWishes) break;
                if (Json clean = clean_wish(entry, wanted); !clean.is_null()) kept.push_back(std::move(clean));
            }
            fs::create_directories(folder, ec);
            done = replace_text(folder / kWishlistEntries, Json(std::move(kept)).dump()) &&
                   replace_text(folder / host::kWishlistWantedFile, host::format_wanted(wanted));
        } else if (entries.is_null() && !hunter.empty()) {
            fs::remove(folder / host::kWishlistWantedFile, ec);
            done = !ec;
            if (done) fs::remove(folder / kWishlistEntries, ec), done = !ec;
            std::error_code full; // what the hunter has stays, as the game wrote it
            fs::remove(folder, full);
        }
    }
    Json out = wishlist(game_id, hunter);
    if (!done) out["error"] = "The wishlist could not be saved.";
    return out;
}

// The program, the copy and (not for a 3DS game) its executable, as plan_launch() finds them; no options.
Launcher::LaunchPlan Launcher::plan_launch_files(const std::string &game_id) {
    std::lock_guard lock(mutex_);
    LaunchPlan plan;
    const fs::path programs = programs_dir();
    plan.cwd = programs;
#if defined(__APPLE__)
    if (in_app_bundle(programs)) plan.cwd = programs.parent_path() / "Resources";
#endif
    std::error_code ec;
    const CatalogEntry *entry = nullptr;
    const Json *game = chosen_copy(data_, game_id, &entry);
    if (game == nullptr || entry == nullptr) {
        plan.error = "Add your copy of the game first.";
        return plan;
    }
    plan.program = (library_dir_.empty() ? programs : library_dir_) / game_program_name(*entry);
    if (!fs::is_regular_file(plan.program, ec)) {
        plan.error = "The game files are missing: " + game_program_name(*entry) + ".";
        return plan;
    }
    const fs::path iso = platform::from_utf8((*game)["isoPath"].as_string());
    if (!fs::is_regular_file(iso, ec)) {
        plan.error = "Your copy is no longer where it was (" + platform::to_utf8(iso) + "). Add it again from the Library.";
        return plan;
    }
    if (is_3ds(*entry)) {
        // The cartridge has its own executable, decrypted, and the recompiled code is not needed to read it.
        plan.args = {platform::to_utf8(iso)};
        return plan;
    }
    const fs::path exe = find_executable(*entry);
    if (exe.empty()) {
        plan.error = "The decrypted executable was not found. Locate it in Settings.";
        return plan;
    }
    plan.args = {"--iso", platform::to_utf8(iso), "--exe", platform::to_utf8(exe)};
    return plan;
}

std::optional<DiscordActivity> Launcher::playing(const std::string &disc_id, std::int64_t since) {
    std::lock_guard lock(mutex_);
    if (!data_["settings"]["discordPresence"].as_bool(true)) return std::nullopt;
    for (const auto &entry : catalog()) {
        if (entry.disc_id != disc_id) continue;
        DiscordActivity activity = discord_activity(entry.game, entry.title, entry.edition_name);
        activity.since = since;
        return activity;
    }
    return std::nullopt;
}

// What stops saves from being written to a folder, empty when nothing does. Known before the game opens, not after hours of play:
// Windows' controlled folder access, for one, refuses programs it does not know in Documents, where saves go.
static std::string saves_problem(const fs::path &folder) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path probe = folder / ".mhforever-write-test";
    bool written = false;
    {
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        written = out && out.put('1') && out.flush();
    }
    fs::remove(probe, ec);
    if (written) return {};
    std::string text = "The game could not save: MHForever is not allowed to write in " + platform::to_utf8(folder) +
                       ". Choose another Saves folder in Settings";
#if defined(_WIN32)
    text += ", or allow MHForever in Windows Security > Ransomware protection";
#endif
    return text + ".";
}

Launcher::LaunchPlan Launcher::plan_launch(const std::string &game_id) {
    LaunchPlan plan;
    const CatalogEntry *cartridge = nullptr;
    bool updated = false;
    {
        std::lock_guard lock(mutex_);
        const CatalogEntry *entry = nullptr;
        const Json *game = chosen_copy(data_, game_id, &entry);
        if (game != nullptr && has_code_library(*entry)) {
            cartridge = entry;
            updated = !update_state(*game).empty();
        }
    }
    if (cartridge != nullptr) plan.error = updated ? prepare_update_code(*cartridge) : prepare_code(*cartridge);
    if (!plan.error.empty()) return plan;
    std::lock_guard lock(mutex_);
    const fs::path programs = programs_dir();
    plan.cwd = programs;
#if defined(__APPLE__)
    if (in_app_bundle(programs)) plan.cwd = programs.parent_path() / "Resources";
    plan.log = data_dir_ / "game.log";
#else
    plan.log = programs / "game.log";
#endif
    std::error_code ec;
    const CatalogEntry *entry = nullptr;
    const Json *game = chosen_copy(data_, game_id, &entry);
    if (game == nullptr) {
        plan.error = "Add your copy of the game first.";
        return plan;
    }
    plan.disc_id = entry->disc_id;
    const std::string program = game_program_name(*entry);
    plan.program = (library_dir_.empty() ? programs : library_dir_) / program;
    if (!fs::is_regular_file(plan.program, ec)) {
        const std::string where = programs == base_ ? "next to the launcher" : "in MHForever's app folder";
        plan.error = "The game files are missing: " + program + " should be " + where + ".";
        return plan;
    }
    const fs::path iso = platform::from_utf8((*game)["isoPath"].as_string());
    if (!fs::is_regular_file(iso, ec)) {
        plan.error = "Your copy is no longer where it was (" + platform::to_utf8(iso) +
                     "). Add it again from the Library.";
        return plan;
    }
    if (plan.error = saves_problem(install::game_saves_dir(saves_dir_, saves_id(entry->disc_id))); !plan.error.empty()) return plan;
    const std::string update = is_3ds(*entry) ? update_state(*game) : std::string();
    const fs::path exe = find_executable(*entry, !update.empty());
    if (exe.empty()) {
        plan.error = has_code_library(*entry) ? "The game's recompiled code (" + code_library_name(*entry, !update.empty()) + ") was not found. Locate it in Settings."
                                    : std::string("The decrypted executable was not found (developer build). Locate it in Settings.");
        return plan;
    }
    const Json s = settings_for(data_, entry->disc_id);
    if (is_3ds(*entry)) {
        const fs::path update_path = update == "added" ? update_file(data_dir_, entry->disc_id) : fs::path();
        if (!update_path.empty() && !fs::is_regular_file(update_path, ec)) {
            plan.error = "The game's update is no longer there. Add it again in Game settings, or remove it.";
            return plan;
        }
        plan_3ds_launch(plan, *entry, iso, exe, update_path, s);
        return plan;
    }
    if (is_wiiu(*entry)) {
        plan_wiiu_launch(plan, *entry, iso, exe, s);
        return plan;
    }
    if (is_ps2(*entry)) {
        plan_ps2_launch(plan, *entry, iso, s);
        if (const fs::path mods = write_mod_list(*entry); !mods.empty()) {
            plan.args.push_back("--mods");
            plan.args.push_back(platform::to_utf8(mods));
        } else {
            add_ra_sign_in(plan, *entry); // paused while a mod is on, as below
        }
        return plan;
    }
    launched_disc_ = entry->disc_id;
    const auto num = [&](const char *key) { return std::to_string(static_cast<int>(s[key].as_number())); };
    const fs::path stick = install::game_saves_dir(saves_dir_, saves_id(entry->disc_id));
    import_legacy_saves(entry->disc_id);
    plan.args = {"--iso", platform::to_utf8(iso), "--exe", platform::to_utf8(exe), "--memstick",
                 platform::to_utf8(stick), "--window", "--scale", num("scale"), "--name",
                 data_["pseudonym"].as_string(), "--music-volume", num("musicVolume"), "--sfx-volume", num("sfxVolume")};
    if (s["fullscreen"].as_bool()) plan.args.push_back("--fullscreen");
    const std::string texture_filter = s["textureFilter"].is_string() ? s["textureFilter"].as_string()
                                                                      : (s["smoothTextures"].as_bool() ? "linear" : "auto");
    if (texture_filter == "linear" || texture_filter == "nearest") {
        plan.args.push_back("--texture-filter");
        plan.args.push_back(texture_filter);
    }
    if (s["smaa"].as_bool()) plan.args.push_back("--smaa");
    const std::string language = s["language"].as_string();
    if (!language.empty() && std::string_view(entry->market) != "JP") {
        // Straight into the chosen language: the game answers its own language screen (docs/06-mhfu-module.md). The
        // Japanese disc speaks only Japanese and has no such screen, so its copies never get the flag.
        plan.args.push_back("--language");
        plan.args.push_back(language);
    }
    if (s["widescreen"].as_bool()) plan.args.push_back("--widescreen");
    if (s["hudSize"].is_number() && s["hudSize"].as_number() < 100) {
        plan.args.push_back("--hud-size");
        plan.args.push_back(num("hudSize"));
    }
    if (has_damage_numbers(*entry)) {
        // Portable 3rd shares each program across languages. Preferences remain per copy.
        if (s["damageNumbers"].as_bool()) plan.args.push_back("--damage-numbers");
        if (s["damageOnlyMine"].as_bool()) plan.args.push_back("--damage-only-mine");
        for (const auto &[key, flag] : {std::pair{"damageStyle", "--damage-style"},
                                        std::pair{"damageSize", "--damage-size"},
                                        std::pair{"damageDuration", "--damage-duration"},
                                        std::pair{"damageSpread", "--damage-spread"}}) {
            if (s[key].is_number()) {
                plan.args.push_back(flag);
                plan.args.push_back(num(key));
            }
        }
    }
    const bool fucomplete = std::string_view(entry->edition) == "fuc";
    if (fucomplete) {
        // FUComplete reads its options from its save folder at every start: they are written there now. Its own true
        // raw display stands for "True weapon values" (it also covers element and status).
        fuc::Options options;
        const auto index = [](const std::string &value, const auto &names) {
            const auto it = std::find(names.begin(), names.end(), value);
            return it != names.end() ? static_cast<int>(it - names.begin()) : 0;
        };
        options.save_region = s["fucSaveRegion"].is_string() ? index(s["fucSaveRegion"].as_string(), fuc::kSaveRegions) : 1;
        options.true_raw = s["trueWeaponValues"].as_bool();
        options.dos_audio = s["fucDosAudio"].as_bool();
        options.fov = s["fucFov"].is_string() ? index(s["fucFov"].as_string(), fuc::kFieldsOfView) : 0;
        options.camera = s["fucCamera"].is_number() ? static_cast<int>(s["fucCamera"].as_number()) - 1 : 3;
        options.horn_tweak = s["fucHornTweak"].as_bool();
        options.lao_early_kill = s["fucLaoEarlyKill"].as_bool();
        options.full_chest = s["fucFullChest"].as_bool();
        options.drink_buff = s["fucDrinkBuff"].as_bool();
        if (const std::string problem = fuc::prepare(iso, stick, options); !problem.empty()) {
            plan.error = problem;
            return plan;
        }
    } else if (std::string_view(entry->edition).starts_with("fdx")) { // Freedom DX: fdx, fdx-us, fdx-jp, fdx-en
        // Freedom DX reads its options from FDXDAT on the memory stick at every start: they are written there now.
        fdx::Options options;
        options.hold_to_gather = s["fdxHoldToGather"].as_bool();
        options.true_raw = s["fdxTrueRaw"].as_bool();
        options.lao_early_kill = s["fdxLaoEarlyKill"].as_bool();
        options.sns_debuff = s["fdxSnsDebuff"].as_bool();
        options.file_replacer = s["fdxFileReplacer"].as_bool();
        options.felyne_skills = s["fdxFelyneSkills"].as_bool();
        options.drink_buff = s["fdxDrinkBuff"].as_bool();
        options.dos_bonus = s["fdxDosBonus"].is_number() ? static_cast<int>(s["fdxDosBonus"].as_number()) : 0;
        options.instant_supply = s["fdxInstantSupply"].as_bool();
        options.fov = s["fdxFov"].is_number() ? static_cast<int>(s["fdxFov"].as_number()) : 95;
        options.camera = s["fdxCamera"].is_number() ? static_cast<int>(s["fdxCamera"].as_number()) - 1 : 3;
        options.offline_treasure = s["fdxOfflineTreasure"].as_bool();
        if (const std::string problem = fdx::prepare(stick, options); !problem.empty()) {
            plan.error = problem;
            return plan;
        }
    } else if (s["trueWeaponValues"].as_bool()) {
        plan.args.push_back("--true-weapon-values");
    }
    if (s["fastTransitions"].as_bool()) plan.args.push_back("--fast-transitions");
    if (s["hideHelmet"].as_bool() && std::string_view(entry->game) == "mhfu") plan.args.push_back("--hide-helmet");
    if (s["sendAllToBox"].as_bool() && std::string_view(entry->game) == "mhfu") plan.args.push_back("--send-all-to-box");
    if (s["questReturn"].as_bool()) plan.args.push_back("--quest-return");
    if (s["keyQuests"].as_bool()) plan.args.push_back("--key-quests");
    if (s["hallChat"].as_bool()) plan.args.push_back("--hall-chat");
    if (s["loadouts"].as_bool()) plan.args.push_back("--loadouts");
    if (const double tree = s["weaponTree"].as_number(); tree != 0) plan.args.push_back(tree == 1 ? "--weapon-tree" : "--weapon-tree-all");
    if (s["fpsCounter"].as_bool()) plan.args.push_back("--fps-counter");
    if (s["fastSupplyBox"].as_bool()) plan.args.push_back("--fast-supply-box");
    if (s["hallChangeEquipment"].as_bool()) plan.args.push_back("--hall-change-equipment");
    if (s["hallSmithy"].as_bool()) plan.args.push_back("--hall-smithy");
    if (s["hallFelyneMeal"].as_bool()) plan.args.push_back("--hall-felyne-meal");
    if (s["sharpnessGauge"].as_bool()) plan.args.push_back("--sharpness-gauge");
    if (s["smithyBrowse"].as_bool()) {
        plan.args.push_back("--smithy-browse");
        if (s["smithyLayout"].as_bool()) plan.args.push_back("--smithy-layout");
    }
    if (s["analogCamera"].as_bool()) plan.args.push_back("--analog-camera");
    // The speeds even with the camera off: the in-game menu can turn it on while playing.
    for (const auto &[key, flag] : {std::pair{"analogCameraTurnSpeed", "--analog-camera-turn-speed"},
                                    std::pair{"analogCameraTiltSpeed", "--analog-camera-tilt-speed"},
                                    std::pair{"analogAimSpeed", "--analog-aim-speed"}}) {
        if (s[key].is_number() && s[key].as_number() != 100) {
            plan.args.push_back(flag);
            plan.args.push_back(num(key));
        }
    }
    if (s["mouseCamera"].as_bool()) plan.args.push_back("--mouse-camera");
    if (s["mouseCameraSpeed"].is_number() && s["mouseCameraSpeed"].as_number() != 100) { // even off: the in-game menu
        plan.args.push_back("--mouse-camera-speed");
        plan.args.push_back(num("mouseCameraSpeed"));
    }
    const std::string_view played = entry->game;
    const bool shares_enhancements = played == "mhfu" || played == "mhf1" || played == "mhf2" || played == "mhp3";
    if (shares_enhancements && s["skipIntro"].as_bool()) plan.args.push_back("--skip-intro");
    if (std::string_view(entry->game) == "mhfu" && s["gatheringAssistance"].as_bool()) {
        plan.args.push_back("--gathering-indicators");
        plan.args.push_back("--auto-gathering-tools");
    }
    if (shares_enhancements && s["holdToGather"].as_bool()) plan.args.push_back("--hold-to-gather");
    if (s["hornSongs"].as_bool()) plan.args.push_back("--horn-songs");
    if (s["hornSongsPlace"].is_string()) { // even with the songs off: the in-game menu can turn them on while playing
        plan.args.push_back("--horn-songs-place");
        plan.args.push_back(s["hornSongsPlace"].as_string());
    }
    if (s["texturePackEnabled"].is_bool() && s["texturePackEnabled"].as_bool() && s["texturePack"].is_string()) {
        // This copy's pack, used only while its folder is still there (a pack used where it is may have moved).
        std::error_code pack_ec;
        const std::string pack = s["texturePack"].as_string();
        if (!pack.empty() && fs::is_directory(platform::from_utf8(pack), pack_ec)) {
            plan.args.push_back("--texture-pack");
            plan.args.push_back(pack);
            if (s["packMipmaps"].as_bool()) plan.args.push_back("--pack-mipmaps");
            if (s["anisotropy"].is_number() && s["anisotropy"].as_number() != 16) {
                plan.args.push_back("--anisotropy");
                plan.args.push_back(num("anisotropy"));
            }
        }
    }
    if (s["textFont"].is_string() && !s["textFont"].as_string().empty()) {
        // The player's font, while its copy in the data folder is there.
        std::error_code font_ec;
        if (fs::is_regular_file(platform::from_utf8(s["textFont"].as_string()), font_ec)) {
            plan.args.push_back("--font");
            plan.args.push_back(s["textFont"].as_string());
        }
    }
    // The shadows' settings travel even while they are off, so that turning them on in the game's menu finds them.
    if (s["projectedShadows"].as_bool()) plan.args.push_back("--projected-shadows");
    if (!s["wholeMapShadows"].as_bool(true)) plan.args.push_back("--no-whole-map-shadows");
    if (s["shadowQuality"].is_number() && s["shadowQuality"].as_number() != 0) {
        plan.args.push_back("--shadow-quality");
        plan.args.push_back(num("shadowQuality"));
    }
    if (s["shadowDarkness"].is_number() && s["shadowDarkness"].as_number() != 50) {
        plan.args.push_back("--shadow-darkness");
        plan.args.push_back(num("shadowDarkness"));
    }
    if (s["fps"].as_number() > 30) {
        plan.args.push_back("--fps");
        plan.args.push_back(num("fps"));
    }
    // Always sent, so the game cannot fall back to defaults that differ from what the launcher shows.
    plan.args.push_back("--keymap");
    plan.args.push_back(host::format_keymap(key_bindings_from(s["keys"])));
    plan.args.push_back("--padmap");
    plan.args.push_back(host::format_padmap(pad_bindings_from(s["pad"])));
    if (const std::string actions = actions_option(entry->game, s["actions"]); !actions.empty()) {
        plan.args.push_back("--actions");
        plan.args.push_back(actions);
    }
    plan.args.push_back("--controls-file"); // where the game writes what the player changes in its menu
    plan.args.push_back(platform::to_utf8(controls_file()));
    if (const std::string server = s["adhocServer"].as_string(); !server.empty()) {
        // Online play: the server, and a virtual MAC that is the same on every launch (a locally administered address made
        // from the identity, which never leaves this computer).
        Sha256 sha;
        const std::string material = "mhf-adhoc-mac" + data_["identitySeed"].as_string();
        sha.update(material.data(), material.size());
        const auto digest = sha.finish();
        char mac[18];
        std::snprintf(mac, sizeof mac, "02:%02X:%02X:%02X:%02X:%02X", digest[0], digest[1], digest[2], digest[3], digest[4]);
        plan.args.push_back("--adhoc-server");
        plan.args.push_back(server);
        plan.args.push_back("--adhoc-mac");
        plan.args.push_back(mac);
        // The VPN server's certificate and address (docs/34-vpn-server.md). Also when another server is chosen: the game's
        // menu can change to it.
        if (std::string_view(entry->platform) == "psp") {
            if (!s["vpnCertificate"].as_string().empty() && fs::is_regular_file(vpn_file(), ec)) {
                plan.args.push_back("--vpn-profile");
                plan.args.push_back(platform::to_utf8(vpn_file()));
            }
            if (const std::string host = s["vpnHost"].as_string(); !host.empty()) {
                plan.args.push_back("--vpn-host");
                plan.args.push_back(host);
            }
        }
        if (const std::string room = s["adhocRoom"].as_string(); !room.empty()) {
            plan.args.push_back("--adhoc-room");
            plan.args.push_back(room);
        }
        // Friends in the game's Online tab (the launcher keeps the first file current while the game runs).
        fs::remove(friend_actions_file(), ec);
        plan.args.push_back("--friends-file");
        plan.args.push_back(platform::to_utf8(game_friends_file()));
        plan.args.push_back("--friend-actions-file");
        plan.args.push_back(platform::to_utf8(friend_actions_file()));
    }
    if (const fs::path mods = write_mod_list(*entry); !mods.empty()) {
        plan.args.push_back("--mods");
        plan.args.push_back(platform::to_utf8(mods));
    } else {
        add_ra_sign_in(plan, *entry); // achievements are for the game as it is: paused while a mod is on
    }
    fs::create_directories(stick, ec);
    return plan;
}

// The VPN server's certificate: a copy only this user can read, since the player's private key is in it. The file is
// checked first, so one that mhf-vpn would refuse is refused here, where the player chooses it.
std::string Launcher::set_vpn_certificate(const fs::path &file) {
    constexpr std::uintmax_t kLargest = 1024 * 1024; // such a file is a few kilobytes
    constexpr const char *kNotOne = "This is not an OpenVPN certificate file. Choose the .ovpn file the VPN's people gave you.";
    constexpr const char *kNotCopied = "The certificate could not be copied.";
    std::error_code ec;
    Json &settings = data_["settings"];
    if (file.empty()) {
        fs::remove(vpn_file(), ec);
        settings["vpnCertificate"] = "";
        save();
        return {};
    }
    if (fs::file_size(file, ec) > kLargest || ec) return kNotOne;
    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (!in.is_open() || in.bad()) return "The certificate file could not be read.";
    if (const vpn::Profile profile = vpn::read_profile(text); !profile.error.empty()) return profile.error;
    // Written next to the copy and moved over it, so a failure leaves the certificate in use as it was.
    const fs::path part = fs::path(vpn_file()) += ".part";
    fs::remove(part, ec);
    bool written = false;
    {
        std::ofstream out(part, std::ios::binary);
        out.close(); // empty until only this user can read it
        fs::permissions(part, fs::perms::owner_read | fs::perms::owner_write, ec);
        if (!ec) {
            out.open(part, std::ios::binary);
            out << text;
            out.close();
            written = !out.fail();
        }
    }
    if (written) fs::rename(part, vpn_file(), ec);
    if (!written || ec) {
        fs::remove(part, ec);
        return kNotCopied;
    }
    settings["vpnCertificate"] = platform::to_utf8(file.filename());
    save();
    return {};
}

// RetroAchievements: the games that support it read the sign-in from their environment and clear it.
void Launcher::add_ra_sign_in(LaunchPlan &plan, const CatalogEntry &entry) const {
    if (const Json &ra = std::as_const(data_)["retroAchievements"]; ra.is_object() && ra["enabled"].as_bool(true) && ra_supported(entry)) {
        const std::string token = ra_token();
        if (!ra["user"].as_string().empty() && !token.empty()) {
            plan.env.emplace_back("MHF_RA_USER", ra["user"].as_string());
            plan.env.emplace_back("MHF_RA_TOKEN", token);
        }
    }
}

// A PS2 game: its own program with the disc image and its folder in the saves, where the memory card is (mc0.ps2).
void Launcher::plan_ps2_launch(LaunchPlan &plan, const CatalogEntry &entry, const fs::path &image, const Json &s) {
    launched_disc_ = entry.disc_id;
    const auto num = [&](const char *key) { return std::to_string(static_cast<int>(s[key].as_number())); };
    const fs::path card = install::game_saves_dir(saves_dir_, saves_id(entry.disc_id));
    plan.args = {"--iso", platform::to_utf8(image), "--saves", platform::to_utf8(card), "--scale", num("scale")};
    if (s["fullscreen"].as_bool()) plan.args.push_back("--fullscreen");
    if (const std::string filter = s["textureFilter"].as_string(); filter == "linear" || filter == "nearest") {
        plan.args.push_back("--texture-filter");
        plan.args.push_back(filter);
    }
    if (s["fps"].as_number() > 30) {
        plan.args.push_back("--fps");
        plan.args.push_back(num("fps"));
    }
    if (s["widescreen"].as_bool()) plan.args.push_back("--widescreen");
    if (s["volume"].is_number() && s["volume"].as_number() < 100) {
        plan.args.push_back("--volume");
        plan.args.push_back(num("volume"));
    }
    std::error_code pack_ec;
    if (s["texturePackEnabled"].is_bool() && s["texturePackEnabled"].as_bool() && s["texturePack"].is_string() &&
        fs::is_directory(platform::from_utf8(s["texturePack"].as_string()), pack_ec)) {
        plan.args.push_back("--texture-pack");
        plan.args.push_back(s["texturePack"].as_string());
        if (s["packMipmaps"].as_bool()) plan.args.push_back("--pack-mipmaps");
        if (s["anisotropy"].is_number() && s["anisotropy"].as_number() != 16) {
            plan.args.push_back("--anisotropy");
            plan.args.push_back(num("anisotropy"));
        }
    }
    if (s["pspControls"].as_bool()) plan.args.push_back("--psp-controls");
    // The camera's settings even without the PSP controls it needs: the in-game menu can turn them on while playing.
    if (s["analogCamera"].as_bool()) plan.args.push_back("--analog-camera");
    for (const auto &[key, flag] : {std::pair{"analogCameraTurnSpeed", "--analog-camera-turn-speed"},
                                    std::pair{"analogCameraTiltSpeed", "--analog-camera-tilt-speed"},
                                    std::pair{"analogAimSpeed", "--analog-aim-speed"}}) {
        if (s[key].is_number() && s[key].as_number() != 100) {
            plan.args.push_back(flag);
            plan.args.push_back(num(key));
        }
    }
#if !defined(__ANDROID__) // a drag on the screen is the right stick there
    if (s["mouseCamera"].as_bool()) plan.args.push_back("--mouse-camera");
    if (s["mouseCameraSpeed"].is_number() && s["mouseCameraSpeed"].as_number() != 100) {
        plan.args.push_back("--mouse-camera-speed");
        plan.args.push_back(num("mouseCameraSpeed"));
    }
#endif
    plan.args.push_back("--keymap");
    plan.args.push_back(host::format_keymap(key_bindings_from(s["keys"])));
    plan.args.push_back("--padmap");
    plan.args.push_back(host::format_padmap(pad_bindings_from(s["pad"])));
    if (const std::string actions = actions_option(entry.game, s["actions"]); !actions.empty()) {
        plan.args.push_back("--actions");
        plan.args.push_back(actions);
    }
    plan.args.push_back("--controls-file");
    plan.args.push_back(platform::to_utf8(controls_file()));
    std::error_code ec;
    fs::create_directories(card, ec);
}

// 3 Ultimate's: 30 pictures a second from the game, or its own 60, and up to how many on the screen.
static void add_frame_rate(Launcher::LaunchPlan &plan, const Json &s) {
    if (s["nativeFrameRate"].as_bool()) return plan.args.push_back("--native-rate");
    plan.args.push_back("--fps");
    plan.args.push_back(std::to_string(s["fps"].is_number() ? static_cast<int>(s["fps"].as_number()) : 60));
}

// A 3DS game: the runtime with the cartridge, the title's code and its own folder in the saves (save data, extra data,
// texture packs under textures/<title id>). The PSP games' controls, audio and enhancement settings do not apply.
void Launcher::plan_3ds_launch(LaunchPlan &plan, const CatalogEntry &entry, const fs::path &image, const fs::path &code, const fs::path &update,
                               const Json &s) {
    launched_disc_ = entry.disc_id;
    const auto num = [&](const char *key) { return std::to_string(static_cast<int>(s[key].as_number())); };
    const fs::path data = install::game_saves_dir(saves_dir_, saves_id(entry.disc_id));
    plan.args = {platform::to_utf8(image), "--code", platform::to_utf8(code), "--data", platform::to_utf8(data), "--scale", num("scale")};
    if (!update.empty()) {
        plan.args.push_back("--update");
        plan.args.push_back(platform::to_utf8(update));
    }
    if (const fs::path mods = write_mod_list(entry); !mods.empty()) {
        plan.args.push_back("--mods");
        plan.args.push_back(platform::to_utf8(mods));
    }
    const std::string layout = s["screenLayout"].is_string() ? s["screenLayout"].as_string() : "top-corner";
    plan.args.push_back("--layout");
    plan.args.push_back(layout);
    if (s["cornerSize"].is_number() && s["cornerSize"].as_number() != 100) {
        plan.args.push_back("--corner-size");
        plan.args.push_back(num("cornerSize"));
    }
    if (s["widescreen"].as_bool()) {
        plan.args.push_back("--widescreen");
        plan.args.push_back("16:9");
    }
    if (s["hudSize"].is_number() && s["hudSize"].as_number() < 100) {
        plan.args.push_back("--hud-size");
        plan.args.push_back(num("hudSize"));
    }
    if (s["fullscreen"].as_bool()) plan.args.push_back("--fullscreen");
    if (s["renderScale"].is_number() && s["renderScale"].as_number() >= 1) {
        plan.args.push_back("--render");
        plan.args.push_back(num("renderScale"));
    }
    if (s["integerScale"].as_bool()) plan.args.push_back("--integer-scale");
    if (std::string_view(entry.game) == "mh3u" && s["removeMh3uDefenseBonus"].as_bool())
        plan.args.push_back("--mh3u-no-defense-bonus");
    if (s["controlsHintSeen"].as_bool()) plan.args.push_back("--controls-hint-seen");
    if (s["screenFilter"].is_string() && s["screenFilter"].as_string() == "sharp") {
        plan.args.push_back("--screen-filter");
        plan.args.push_back("sharp");
    }
    if (s["volume"].is_number() && s["volume"].as_number() < 100) {
        plan.args.push_back("--volume");
        plan.args.push_back(num("volume"));
    }
    if (s["analogCamera"].as_bool()) plan.args.push_back("--analog-camera");
    for (const auto &[key, flag] : {std::pair{"analogCameraTurnSpeed", "--analog-camera-turn-speed"},
                                    std::pair{"analogCameraTiltSpeed", "--analog-camera-tilt-speed"},
                                    std::pair{"analogAimSpeed", "--analog-aim-speed"},
                                    std::pair{"mouseCameraSpeed", "--mouse-camera-speed"}}) {
        if (s[key].is_number() && s[key].as_number() != 100) {
            plan.args.push_back(flag);
            plan.args.push_back(num(key));
        }
    }
    // The same bindings as a PSP game's, by position (the runtime maps east to A, south to B, north to X, west to Y).
    plan.args.push_back("--keymap");
    plan.args.push_back(host::format_keymap(key_bindings_from(s["keys"])));
    plan.args.push_back("--padmap");
    plan.args.push_back(host::format_padmap(pad_bindings_from(s["pad"])));
    if (const std::string actions = actions_option(entry.game, s["actions"]); !actions.empty()) {
        plan.args.push_back("--actions");
        plan.args.push_back(actions);
    }
    // Never above the game's own 60 frames a second: the runtime's faster refresh slows the game and its music on most computers.
    if (is_3ultimate(entry)) add_frame_rate(plan, s);
    else if (s["frameCap"].is_number() && s["frameCap"].as_number() == 30) {
        plan.args.push_back("--fps");
        plan.args.push_back("30");
    }
    plan.args.push_back("--controls-file"); // where the in-game menu writes the screens the player chose
    plan.args.push_back(platform::to_utf8(controls_file()));
    std::error_code ec;
    fs::create_directories(data, ec);
}

// A Wii U game: the runtime with the copy, the title's code and its own folder in the saves.
void Launcher::plan_wiiu_launch(LaunchPlan &plan, const CatalogEntry &entry, const fs::path &image, const fs::path &code, const Json &s) {
    launched_disc_ = entry.disc_id;
    const fs::path data = install::game_saves_dir(saves_dir_, saves_id(entry.disc_id));
    plan.args = {platform::to_utf8(image), "--code", platform::to_utf8(code), "--data", platform::to_utf8(data),
                 "--layout", s["screenLayout"].is_string() ? s["screenLayout"].as_string() : "top-corner"};
    for (const auto &[key, flag] : {std::pair{"cornerSize", "--corner-size"}, std::pair{"hudSize", "--hud-size"}, std::pair{"volume", "--volume"},
                                    std::pair{"mouseCameraSpeed", "--mouse-camera-speed"}}) {
        if (s[key].is_number() && s[key].as_number() != 100) {
            plan.args.push_back(flag);
            plan.args.push_back(std::to_string(static_cast<int>(s[key].as_number())));
        }
    }
    add_frame_rate(plan, s);
    if (s["fullscreen"].as_bool()) plan.args.push_back("--fullscreen");
    // By position, as for a 3DS game: east is A, south B, north X, west Y; select and start are - and +.
    plan.args.push_back("--keymap");
    plan.args.push_back(host::format_keymap(key_bindings_from(s["keys"])));
    plan.args.push_back("--padmap");
    plan.args.push_back(host::format_padmap(pad_bindings_from(s["pad"])));
    if (const std::string actions = actions_option(entry.game, s["actions"]); !actions.empty()) {
        plan.args.push_back("--actions");
        plan.args.push_back(actions);
    }
    plan.args.push_back("--controls-file"); // where the in-game menu writes what the player changes
    plan.args.push_back(platform::to_utf8(controls_file()));
    std::error_code ec;
    fs::create_directories(data, ec);
}

void Launcher::record_session(const std::string &disc_id, std::int64_t seconds) {
    std::lock_guard lock(mutex_);
    const auto now = static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const auto add = [&](Json &stats) {
        if (!stats.is_object()) stats = no_stats();
        stats["secondsPlayed"] = static_cast<std::int64_t>(stats["secondsPlayed"].as_number()) + seconds;
        stats["sessions"] = static_cast<std::int64_t>(stats["sessions"].as_number()) + 1;
        stats["lastPlayed"] = now;
    };
    add(data_["stats"]);
    // Kept apart from the library's entries, so a copy that is removed and added again keeps its own.
    if (!disc_id.empty()) add(data_["gameStats"][disc_id]);
    save();
}

Json Launcher::identity_backup() {
    std::lock_guard lock(mutex_);
    Json b;
    b["format"] = "mhforever-identity";
    b["version"] = 1;
    b["pseudonym"] = data_["pseudonym"];
    b["identitySeed"] = data_["identitySeed"];
    b["warning"] = "Keep this file private: it is your identity. Anyone with it can pretend to be you.";
    return b;
}

} // namespace mhf::launcher
