#include "cli.hpp"

#include "discord_presence.hpp"
#include "graphics_cards.hpp"
#include "launcher.hpp"
#include "platform.hpp"
#include "steamgriddb.hpp"
#include "updater.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <thread>

namespace fs = std::filesystem;

namespace mhf::launcher::cli {
namespace {

#ifndef MHF_VERSION_STRING
#define MHF_VERSION_STRING "dev"
#endif

// The settings `--set` changes (the others, such as the controls, are changed in the game's own menu).
constexpr const char *kBoolSettings[] = {"damageNumbers", "damageOnlyMine", "removeMh3uDefenseBonus", "nativeFrameRate",
                                         "fullscreen", "smoothTextures", "smaa", "fpsCounter", "packMipmaps", "trueWeaponValues", "fastSupplyBox", "fastTransitions", "hideHelmet", "giveAnyItem", "questReturn", "sendAllToBox", "keyQuests", "loadouts", "hallChat", "hallChangeEquipment", "hallSmithy", "hallFelyneMeal", "sharpnessGauge",
                                         "smithyBrowse", "smithyLayout", "analogCamera", "pspControls", "mouseCamera", "hornSongs", "gatheringAssistance", "holdToGather", "skipIntro",
                                         "projectedShadows", "wholeMapShadows", "widescreen", "useCustomArt", "showGameIcon", "autoFetchArtwork",
                                         "discordPresence"};
constexpr const char *kNumberSettings[] = {"damageStyle", "damageSize", "damageDuration", "damageSpread",
                                           "scale", "fps", "frameCap", "hudSize", "musicVolume", "sfxVolume",
                                           "analogCameraTurnSpeed", "analogCameraTiltSpeed", "analogAimSpeed", "mouseCameraSpeed", "anisotropy",
                                           "shadowQuality", "shadowDarkness", "renderScale", "weaponTree", "volume"};

bool is_launcher_only_setting(const std::string &name) {
    return name == "useCustomArt" || name == "showGameIcon" || name == "autoFetchArtwork" || name == "steamGridDbApiKey" ||
           name == "discordPresence" || name == "graphicsCard";
}

void usage() {
    std::fprintf(stderr,
                 "MHForever without a window.\n\n"
                 "  --install <image.iso> [--in-place | --copy]   add your copy of the game (once)\n"
                 "  --list                                        your copies and their settings\n"
                 "  --set <name>=<value>... [--disc <disc id>]    change a copy's settings\n"
                 "        fullscreen, smoothTextures, smaa, fpsCounter, packMipmaps, trueWeaponValues, fastSupplyBox, fastTransitions, hideHelmet, giveAnyItem, questReturn, sendAllToBox, keyQuests, loadouts, hallChat, hallChangeEquipment, hallSmithy, hallFelyneMeal, sharpnessGauge,\n"
                 "        smithyBrowse, smithyLayout, holdToGather, projectedShadows, wholeMapShadows, widescreen, useCustomArt,\n"
                 "        showGameIcon, autoFetchArtwork, discordPresence: true or false\n"
                 "        graphicsCard auto, high or low: on Windows with two, which the games get\n"
                 "        Freedom Unite and Portable 3rd: damageNumbers and damageOnlyMine true or false,\n"
                 "        damageStyle 1 (Classic, default) or 0 (Modern), damageSize 30-300, damageDuration 400-2000, damageSpread 0-200\n"
                 "        steamGridDbApiKey: - (read from stdin), <key>, or empty to clear\n"
                 "        textureFilter: auto, linear or nearest\n"
                 "        scale 1-10, fps 30-180, hudSize 50-100, musicVolume 0-100, sfxVolume 0-100,\n"
                 "        anisotropy 1 (off), 2, 4, 8 or 16 (texture packs), shadowQuality 0-2, shadowDarkness 0-100,\n"
                 "        weaponTree 0 (off), 1 (the weapons discovered) or 2 (every weapon),\n"
                 "        Dos: pspControls true or false, volume 0-100 (4 Ultimate's too)\n"
                 "        renderScale 1-8, or 0 to match the display (4 Ultimate; scale is its window's size)\n"
                 "        frameCap 30 or 60 (4 Ultimate)\n"
                 "        nativeFrameRate: true or false (off by default; 3 Ultimate): 60 fps from the game, without fps\n"
                 "        removeMh3uDefenseBonus: true or false (off by default; 3 Ultimate)\n"
                 "        Innate defense 50 to 1 (49 fewer); armor, skills and item modifiers unchanged. Restart the game.\n"
                 "  --font <font file> | default [--disc <id>]    a copy's text font (.ttf or .otf), or the default\n"
                 "  --mods [add <file or folder> | on|off|up|down|remove <mod> | replace <mod> <name>] [--disc <id>]\n"
                 "  --texture-pack <folder> | on | off [--disc <id>]\n"
                 "                                                a copy's texture pack (PPSSPP format), used where it is\n"
                 "  --fetch-artwork [<disc id>] [--force]         download covers and banners from SteamGridDB\n"
                 "  --play [<disc id>]                            start the game and wait until it ends\n"
                 "  --update                                      update MHForever\n"
                 "  --version\n\n"
                 "The copy used is the one chosen in the launcher, else the first one that can be played; a disc id such as\n"
                 "ULES01213 (Europe), ULUS10391 (North America), ULJM05500 (Japan) or ULJM05500-FUC (FUComplete) for\n"
                 "Freedom Unite, or ULES00318 (Europe), ULUS10084 (North America), ULJM05066 (Japan) or ULES00318-FDX\n"
                 "(Freedom DX) for Freedom, or ULES00851 (Europe) or ULUS10266 (North America) for Freedom 2, or\n"
                 "ULJM05800 (Japan), ULJM05800-EN (English patch), NPJB40001 (HD Ver.) or NPJB40001-EN (HD Ver., English\n"
                 "patch) for Portable 3rd, or SLPM-66280 (Japan) or SLPM-66280-EN (English patch) for Dos, picks another.\n");
}

bool contains(const char *const *list, std::size_t count, const std::string &name) {
    return std::any_of(list, list + count, [&](const char *item) { return name == item; });
}

// `--install <image.iso> [--in-place | --copy]`: the same setup as "Add my copy", without the window.
int install(const std::vector<std::string> &args) {
    fs::path iso;
    std::optional<bool> copy;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--install") continue;
        if (args[i] == "--in-place") copy = false;
        else if (args[i] == "--copy") copy = true;
        else if (!args[i].empty() && args[i][0] != '-') iso = platform::from_utf8(args[i]);
        else {
            std::fprintf(stderr, "unknown option: %s\n", args[i].c_str());
            return 2;
        }
    }
    if (iso.empty()) {
        std::fprintf(stderr, "usage: MHForever --install <image.iso> [--in-place | --copy]\n");
        return 2;
    }
    Launcher launcher(platform::install_dir());
    if (copy) {
        Json settings;
        settings["copyImage"] = *copy;
        launcher.set_settings(settings);
    }
    mhf::launcher::Progress progress{[](const char *phase, double fraction) {
        std::fprintf(stderr, "\r%-10s %3d%%", phase, static_cast<int>(fraction * 100));
        if (fraction >= 1) std::fputc('\n', stderr);
    }};
    const auto result = launcher.add_game(iso, progress);
    if (!result.game) {
        std::fprintf(stderr, "error: %s\n", result.error.c_str());
        return 1;
    }
    const std::string installed_disc = (*result.game)["discId"].as_string();
    std::printf("%s (%s) is ready. Image: %s\n", (*result.game)["title"].as_string().c_str(),
                installed_disc.c_str(), (*result.game)["isoPath"].as_string().c_str());
    if (const std::string notice = (*result.game)["notice"].as_string(); !notice.empty()) std::printf("Note: %s\n", notice.c_str());
    if (launcher.should_auto_fetch_art(installed_disc)) {
        const auto art = launcher.fetch_game_art(installed_disc, false);
        if (art.covers_updated > 0 || art.banners_updated > 0) {
            std::printf("Downloaded artwork (%d cover, %d banner).\n", art.covers_updated, art.banners_updated);
        } else if (!art.error.empty()) {
            std::fprintf(stderr, "note: could not download artwork (%s)\n", art.error.c_str());
        }
    }
    return 0;
}

// `--update`: the same update as the launcher's "Update now", without the window.
int update() {
    Launcher launcher(platform::install_dir());
    const fs::path work = launcher.data_dir() / "update";
    update::remove_old(platform::install_dir());
    std::string error;
    const auto release = update::check(work, MHF_VERSION_STRING, error);
    if (!release) {
        if (!error.empty()) {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 1;
        }
        std::printf("MHForever %s is the latest version.\n", MHF_VERSION_STRING);
        return 0;
    }
    std::printf("Updating MHForever %s to %s (%s)\n", MHF_VERSION_STRING, release->version.c_str(), release->archive.c_str());
    error = update::apply(*release, work, platform::install_dir(), [](const char *phase, double fraction) {
        std::fprintf(stderr, "\r%-12s %3d%%", phase, static_cast<int>(fraction * 100));
        if (fraction >= 1.0) std::fputc('\n', stderr);
    });
    if (!error.empty()) {
        std::fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
    }
    std::printf("%s is installed. Start MHForever again.\n", release->version.c_str());
    return 0;
}

// Picks the copy the other commands work on; false (and a message) when `disc_id` is not in the library.
bool choose_copy(Launcher &launcher, const std::string &disc_id) {
    if (disc_id.empty() || launcher.select_game(disc_id)) return true;
    std::fprintf(stderr, "error: %s is not in your library (see --list)\n", disc_id.c_str());
    return false;
}

void print_copies(Launcher &launcher) {
    launcher.recheck_copies();
    const Json state = launcher.state();
    const Json &games = state["games"];
    if (games.as_array().empty()) {
        std::printf("No copy of the game yet: add yours with --install <image.iso>\n");
        return;
    }
    const Json &s = state["settings"];
    for (const auto &g : games.as_array()) {
        const bool chosen = g["discId"].as_string() == state["selectedDisc"].as_string();
        std::printf("%s %s  %s, %s\n    %s\n", chosen ? "*" : " ", g["discId"].as_string().c_str(), g["title"].as_string().c_str(),
                    g["region"].as_string().c_str(), g["isoPath"].as_string().c_str());
        if (const std::string notice = g["notice"].as_string(); !notice.empty()) std::printf("    Note: %s\n", notice.c_str());
    }
    std::printf("\nSettings of the copy marked *:\n");
    for (const char *name : kNumberSettings) {
        if (s[name].is_number()) std::printf("  %-18s %d\n", name, static_cast<int>(s[name].as_number()));
    }
    if (s["textureFilter"].is_string()) std::printf("  %-18s %s\n", "textureFilter", s["textureFilter"].as_string().c_str());
    for (const char *name : kBoolSettings) {
        if (s[name].is_bool()) std::printf("  %-18s %s\n", name, s[name].as_bool() ? "true" : "false");
    }
    const bool has_sgdb_key = s["steamGridDbApiKey"].is_string() && !s["steamGridDbApiKey"].as_string().empty();
    std::printf("  %-18s %s\n", "steamGridDbApiKey", has_sgdb_key ? "(set)" : "(not set)");
}

// `--list`.
int list() {
    Launcher launcher(platform::install_dir());
    print_copies(launcher);
    return 0;
}

// `--set name=value ... [--disc <disc id>]`.
int set(const std::vector<std::string> &args) {
    Json partial;
    std::string disc_id;
    bool any = false;
    bool needs_copy = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string &a = args[i];
        if (a == "--set") continue;
        if (a == "--disc" && i + 1 < args.size()) {
            disc_id = args[++i];
            needs_copy = true;
            continue;
        }
        const auto eq = a.find('=');
        if (eq == std::string::npos || eq == 0) {
            std::fprintf(stderr, "error: expected name=value, got '%s'\n", a.c_str());
            return 2;
        }
        const std::string name = a.substr(0, eq), value = a.substr(eq + 1);
        if (!is_launcher_only_setting(name)) needs_copy = true;
        // Keep old --set scripts working. apply_settings ignores the retired damageCalculated switch.
        if (contains(kBoolSettings, std::size(kBoolSettings), name) || name == "damageCalculated") {
            if (value == "true" || value == "on" || value == "yes" || value == "1") partial[name] = true;
            else if (value == "false" || value == "off" || value == "no" || value == "0") partial[name] = false;
            else {
                std::fprintf(stderr, "error: %s is true or false\n", name.c_str());
                return 2;
            }
        } else if (name == "steamGridDbApiKey") {
            std::string raw = value;
            if (value == "-") {
                if (!std::getline(std::cin, raw)) raw.clear();
            }
            const auto clean = steamgriddb::sanitize_api_key(raw);
            if (!clean) {
                std::fprintf(stderr, "error: steamGridDbApiKey contains invalid characters or is too long\n");
                return 2;
            }
            partial[name] = *clean;
        } else if (name == "graphicsCard") {
            if (std::find(std::begin(graphics::kChoices), std::end(graphics::kChoices), value) == std::end(graphics::kChoices)) {
                std::fprintf(stderr, "error: %s is auto, high or low\n", name.c_str());
                return 2;
            }
            partial[name] = value;
        } else if (name == "textureFilter") {
            if (value == "auto" || value == "linear" || value == "nearest") {
                partial[name] = value;
            } else {
                std::fprintf(stderr, "error: %s is auto, linear or nearest\n", name.c_str());
                return 2;
            }
        } else if (contains(kNumberSettings, std::size(kNumberSettings), name)) {
            char *end = nullptr;
            const long number = std::strtol(value.c_str(), &end, 10);
            if (value.empty() || *end != '\0') {
                std::fprintf(stderr, "error: %s is a whole number\n", name.c_str());
                return 2;
            }
            partial[name] = static_cast<double>(number);
        } else {
            std::fprintf(stderr, "error: unknown setting '%s'\n", name.c_str());
            return 2;
        }
        any = true;
    }
    if (!any) {
        usage();
        return 2;
    }
    Launcher launcher(platform::install_dir());
    const bool has_games = !launcher.state()["games"].as_array().empty();
    if (needs_copy) {
        if (!has_games) {
            std::fprintf(stderr, "error: add your copy of the game first (--install <image.iso>)\n");
            return 1;
        }
        if (!choose_copy(launcher, disc_id)) return 2;
    }
    launcher.set_settings(partial); // clamps every value to what the game accepts
    if (has_games) print_copies(launcher);
    else std::printf("Settings saved.\n");
    return 0;
}

// `--fetch-artwork [<disc id>] [--force]`: downloads covers and banners from SteamGridDB using the saved API key.
int fetch_artwork(const std::vector<std::string> &args) {
    std::string disc_id;
    bool force = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string &a = args[i];
        if (a == "--fetch-artwork") continue;
        if (a == "--force") force = true;
        else if (!a.empty() && a[0] != '-' && disc_id.empty()) disc_id = a;
        else {
            std::fprintf(stderr, "unknown option: %s\n", a.c_str());
            return 2;
        }
    }
    Launcher launcher(platform::install_dir());
    const auto summary = launcher.fetch_game_art(disc_id, force);
    if (!disc_id.empty() && summary.error_code == steamgriddb::ErrorCode::NotFound && summary.games_checked == 0) {
        std::fprintf(stderr, "error: %s is not in your library (see --list)\n", disc_id.c_str());
        return 2;
    }
    if (!summary.error.empty() && summary.covers_updated == 0 && summary.banners_updated == 0) {
        std::fprintf(stderr, "error: %s\n", summary.error.c_str());
        return 1;
    }
    if (summary.covers_updated > 0 || summary.banners_updated > 0) {
        std::printf("Downloaded %d cover(s) and %d banner(s).\n", summary.covers_updated, summary.banners_updated);
        if (!summary.error.empty()) {
            std::fprintf(stderr, "note: %s\n", summary.error.c_str());
            return 1;
        }
        return 0;
    }
    if (summary.skipped_existing > 0) {
        std::printf("All copies already have artwork (use --force to replace).\n");
    } else {
        std::printf("No copies in your library yet.\n");
    }
    return summary.error_code == steamgriddb::ErrorCode::None ? 0 : 1;
}

// `--font <font file> | default [--disc <disc id>]`: the copy's text font, as Game settings > Text font.
int font(const std::vector<std::string> &args) {
    std::string disc_id, file;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--font") continue;
        if (args[i] == "--disc" && i + 1 < args.size()) disc_id = args[++i];
        else if (!args[i].empty() && args[i][0] != '-') file = args[i];
        else {
            std::fprintf(stderr, "unknown option: %s\n", args[i].c_str());
            return 2;
        }
    }
    if (file.empty()) {
        std::fprintf(stderr, "usage: MHForever --font <font file> | default [--disc <disc id>]\n");
        return 2;
    }
    Launcher launcher(platform::install_dir());
    if (!choose_copy(launcher, disc_id)) return 2;
    const std::string chosen = launcher.disc_id_for("");
    const std::string error = launcher.set_text_font(chosen, file == "default" ? fs::path() : platform::from_utf8(file));
    if (!error.empty()) {
        std::fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
    }
    const Json name = launcher.state()["settings"]["textFontName"];
    std::printf("%s: text font %s\n", chosen.c_str(), name.is_string() ? name.as_string().c_str() : "default");
    return 0;
}

// `--texture-pack <folder> | on | off [--disc <disc id>]`: the copy's texture pack, as Game settings > Texture pack with
// "Use where it is": the folder that holds textures.ini, the pack's main folder or PPSSPP's PSP/TEXTURES/<id>. "off"
// turns the pack off and keeps it chosen, "on" turns it back on.
int texture_pack(const std::vector<std::string> &args) {
    std::string disc_id, folder;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--texture-pack") continue;
        if (args[i] == "--disc" && i + 1 < args.size()) disc_id = args[++i];
        else if (!args[i].empty() && args[i][0] != '-') folder = args[i];
        else {
            std::fprintf(stderr, "unknown option: %s\n", args[i].c_str());
            return 2;
        }
    }
    if (folder.empty()) {
        std::fprintf(stderr, "usage: MHForever-cli --texture-pack <folder> | on | off [--disc <disc id>]\n");
        return 2;
    }
    Launcher launcher(platform::install_dir());
    if (!choose_copy(launcher, disc_id)) return 2;
    const std::string chosen = launcher.disc_id_for("");
    if (folder == "on" || folder == "off") {
        if (folder == "on" && !launcher.state()["settings"]["texturePack"].is_string()) {
            std::fprintf(stderr, "error: %s has no texture pack yet: give the pack's folder\n", chosen.c_str());
            return 1;
        }
        launcher.set_texture_pack_enabled(chosen, folder == "on");
    } else {
        const Json review = launcher.review_texture_pack(chosen, platform::from_utf8(folder));
        if (!review["ok"].as_bool() || !launcher.set_texture_pack(chosen, platform::from_utf8(folder))) {
            std::fprintf(stderr, "error: %s\n", review["error"].as_string().c_str());
            return 1;
        }
        for (const auto &w : review["warnings"].as_array()) std::printf("note: %s\n", w.as_string().c_str());
    }
    const Json state = launcher.state();
    const Json &s = state["settings"];
    if (s["texturePack"].is_string()) {
        std::printf("%s: texture pack %s, %s\n    %s\n", chosen.c_str(), s["texturePackEnabled"].as_bool() ? "on" : "off",
                    s["texturePackSummary"].is_string() ? s["texturePackSummary"].as_string().c_str() : "",
                    s["texturePack"].as_string().c_str());
    }
    return 0;
}

// `--mods [add <file or folder> | on <mod> | off <mod> | remove <mod> | up <mod> | down <mod> | replace <mod> <name> |
// set <mod> <option> <value> | defaults <mod>]
// [--disc <disc id>]`: the copy's mods, as Game settings > Mods; on its own it lists them. `replace` says what an
// equipment mod replaces, by the name the launcher shows.
int mods(const std::vector<std::string> &args) {
    std::string disc_id;
    std::vector<std::string> words;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--mods") continue;
        if (args[i] == "--disc" && i + 1 < args.size()) disc_id = args[++i];
        else words.push_back(args[i]);
    }
    const std::string action = words.empty() ? "" : words[0];
    const std::size_t wanted = action.empty() ? 0 : action == "set" ? 4 : action == "replace" ? 3 : 2;
    const bool known = action.empty() || action == "add" || action == "on" || action == "off" || action == "remove" ||
                       action == "up" || action == "down" || action == "replace" || action == "set" || action == "defaults";
    if (!known || words.size() != wanted) {
        std::fprintf(stderr, "usage: MHForever-cli --mods [add <file or folder> | on|off|up|down|remove|defaults <mod> | replace <mod> <name> | set <mod> <option> <value>] "
                             "[--disc <disc id>]\n");
        return 2;
    }
    Launcher launcher(platform::install_dir());
    if (!choose_copy(launcher, disc_id)) return 2;
    const std::string chosen = launcher.disc_id_for("");
    if (action == "add") {
        const auto imported = launcher.import_mods(chosen, platform::from_utf8(words[1]));
        if (!imported.error.empty()) {
            std::fprintf(stderr, "error: %s\n", imported.error.c_str());
            return 1;
        }
    } else if (action == "replace") {
        std::string key;
        const Json details = launcher.mod_details(chosen, words[1]);
        for (const auto &c : details["choices"].as_array()) {
            if (c["name"].as_string() == words[2]) key = c["key"].as_string();
        }
        if (key.empty()) {
            std::fprintf(stderr, "error: %s cannot replace \"%s\"\n", words[1].c_str(), words[2].c_str());
            return 1;
        }
        launcher.set_mod(chosen, words[1], true, key);
    } else if (action == "set" || action == "defaults") {
        const bool one = action == "set";
        if ((one && words[2].empty()) || !launcher.set_mod_option(chosen, words[1], one ? words[2] : "", one ? words[3] : "")) {
            std::fprintf(stderr, "error: %s has no such option, or it does not take that value\n", words[1].c_str());
            return 1;
        }
    } else if (action == "on" || action == "off") {
        launcher.set_mod(chosen, words[1], action == "on");
    } else if (action == "up" || action == "down") {
        launcher.move_mod(chosen, words[1], action == "up" ? -1 : 1);
    } else if (action == "remove") {
        launcher.remove_mod(chosen, words[1]);
    }
    const Json state = launcher.state();
    for (const auto &m : state["mods"]["items"].as_array()) {
        std::printf("%-3s %s: %s (%s)%s%s\n", m["on"].as_bool() ? "on" : "off", m["id"].as_string().c_str(), m["name"].as_string().c_str(),
                    m["kind"].as_string().c_str(), m["replaces"].as_string().empty() ? "" : " replaces ", m["replaces"].as_string().c_str());
        for (const char *line : {"problem", "note"}) {
            if (!m[line].as_string().empty()) std::printf("    %s\n", m[line].as_string().c_str());
        }
        for (const auto &c : m["conflicts"].as_array()) std::printf("    %s wins over it\n", c.as_string().c_str());
        for (const auto &o : m["options"].as_array()) {
            std::printf("    %s = %s (%s)\n", o["name"].as_string().c_str(), o["value"].as_string().c_str(), o["label"].as_string().c_str());
        }
    }
    return 0;
}

// `--play [<disc id>]`: starts the game as the launcher's Play button does, and stays until it ends (a launcher entry in
// Steam's game mode needs the program it started to keep running). What the player changes in the game's menu is kept.
int play(const std::vector<std::string> &args) {
    std::string disc_id;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--play") continue;
        if (!args[i].empty() && args[i][0] != '-') disc_id = args[i];
        else {
            std::fprintf(stderr, "unknown option: %s\n", args[i].c_str());
            return 2;
        }
    }
    Launcher launcher(platform::install_dir());
    if (!choose_copy(launcher, disc_id)) return 2;
    auto plan = launcher.plan_launch("");
    if (!plan.error.empty()) {
        std::fprintf(stderr, "error: %s\n", plan.error.c_str());
        return 1;
    }
    std::string error;
    graphics::apply(plan.program, launcher.graphics_choice());
    auto process = platform::Process::start(plan.program, plan.args, plan.cwd, plan.log, error, plan.env);
    if (!process) {
        std::fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
    }
    std::fprintf(stderr, "Playing. The game's log is %s\n", platform::to_utf8(plan.log).c_str());
    const auto started = std::chrono::steady_clock::now();
    auto looked = started;
    DiscordPresence discord;
    discord.show(launcher.playing(plan.disc_id, std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
    int code = 0;
    while (true) {
        if (auto exited = process->poll()) {
            code = *exited;
            break;
        }
        if (std::chrono::steady_clock::now() - looked > std::chrono::seconds(2)) {
            looked = std::chrono::steady_clock::now();
            std::error_code ec;
            if (fs::exists(launcher.controls_file(), ec)) launcher.import_game_controls();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    discord.show(std::nullopt);
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
    if (code != 0 && seconds < 10) {
        std::fprintf(stderr, "The game closed right away (code %d). Its log is in %s\n", code, platform::to_utf8(plan.log).c_str());
        return 1;
    }
    launcher.import_game_controls();
    if (seconds >= 5) launcher.record_session(plan.disc_id, seconds);
    return 0;
}

} // namespace

bool handles(const std::string &first_argument) {
    return first_argument == "--install" || first_argument == "--update" || first_argument == "--list" ||
           first_argument == "--set" || first_argument == "--font" || first_argument == "--texture-pack" || first_argument == "--mods" ||
           first_argument == "--fetch-artwork" || first_argument == "--play" || first_argument == "--version" ||
           first_argument == "--help" || first_argument == "-h";
}

int run(const std::vector<std::string> &args) {
    if (args.size() < 2) {
        usage();
        return 2;
    }
    const std::string &mode = args[1];
    if (mode == "--update") return update();
    // What a finished update replaced or moved (updater.hpp, remove_old), as the window does at its start: a Steam Deck
    // may only ever run `MHForever-cli --play`.
    if (handles(mode) && mode != "--version" && mode != "--help" && mode != "-h") update::remove_old(platform::install_dir());
    if (mode == "--install") return install(args);
    if (mode == "--list") return list();
    if (mode == "--set") return set(args);
    if (mode == "--font") return font(args);
    if (mode == "--texture-pack") return texture_pack(args);
    if (mode == "--mods") return mods(args);
    if (mode == "--fetch-artwork") return fetch_artwork(args);
    if (mode == "--play") return play(args);
    if (mode == "--version") {
        std::printf("MHForever %s\n", MHF_VERSION_STRING);
        return 0;
    }
    usage();
    return mode == "--help" || mode == "-h" ? 0 : 2;
}

} // namespace mhf::launcher::cli
