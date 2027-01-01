// The launcher's `mhf_*` functions (launcher/ui/src/bridge.ts documents the protocol), shared by the desktop's window
// (main.cpp) and Android's (android_bridge.cpp). Long work runs on worker threads and reports back through
// `window.__mhfEvent`.

#include "app.hpp"

#include "discord_presence.hpp"
#include "graphics_cards.hpp"
#include "install/data_dir.hpp"
#include "platform.hpp"
#include "probe.hpp"
#include "texture_names.hpp"
#include "texture_pack.hpp"
#include "updater.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using mhf::launcher::DiscordPresence;
using mhf::launcher::Json;
using mhf::launcher::Launcher;
namespace graphics = mhf::launcher::graphics;
namespace platform = mhf::launcher::platform;
namespace install = mhf::launcher::install;
namespace fs = std::filesystem;

struct App {
    mhf::launcher::app::Host host;
    std::unique_ptr<Launcher> launcher;
    std::atomic<bool> busy{false}; // a verification or a game session is running
    std::atomic<bool> shutting_down{false};
    std::thread worker;

    // Runs `js` in the page (safe from any thread).
    void eval(std::string js) {
        if (shutting_down.load()) return;
        host.eval(std::move(js));
    }
    void emit(const Json &event) {
        if (shutting_down.load()) return;
        eval("window.__mhfEvent(" + event.dump() + ")");
    }
    void emit_state() {
        if (shutting_down.load()) return;
        Json e;
        e["type"] = "state";
        e["state"] = launcher->state();
        emit(e);
    }
    void run_in_background(std::function<void()> work) {
        if (worker.joinable()) worker.join();
        worker = std::thread(std::move(work));
    }
};

App g_app;

Json args_of(const char *req) {
    auto parsed = Json::parse(req ? req : "[]");
    return parsed && parsed->is_array() ? *parsed : Json(Json::Array{});
}

void reply(const char *id, const Json &value) { g_app.host.answer(id, value.dump()); }

void *native_window() { return g_app.host.window ? g_app.host.window() : nullptr; }

// In Steam's Game Mode the launcher's window steps aside while the game runs, and comes back when it closes.
void show_launcher(bool shown) {
    if (!platform::game_mode()) return;
    g_app.host.dispatch([shown] { platform::show_window(native_window(), shown); });
}

void on_get_state(const char *id, const Json &) { reply(id, g_app.launcher->state()); }

void on_set_settings(const char *id, const Json &args) {
    g_app.launcher->set_settings(args.as_array().empty() ? Json() : args.as_array()[0]);
    reply(id, g_app.launcher->state());
}

void on_set_game_art(const char *id, const Json &args) {
    const auto &a = args.as_array();
    if (a.size() >= 3) g_app.launcher->set_game_art(a[0].as_string(), a[1].as_string(), a[2].as_string());
    reply(id, g_app.launcher->state());
}

void on_get_game_art(const char *id, const Json &args) {
    const auto &a = args.as_array();
    const std::string url = a.size() >= 2 ? g_app.launcher->game_art(a[0].as_string(), a[1].as_string()) : std::string();
    reply(id, Json(url));
}

// Background SteamGridDB artwork downloads (never hold g_app.busy, so Play and Settings stay responsive).
// Joined cleanly on shutdown (app::stop(), before the window is destroyed) so the worker never touches freed state.
std::atomic<bool> g_art_fetching{false};
std::mutex g_art_thread_mutex;
std::thread g_art_thread;

bool start_art_fetch(const std::string &disc_id, bool overwrite, bool auto_fetch) {
    std::thread previous;
    {
        std::lock_guard lock(g_art_thread_mutex);
        if (g_app.shutting_down.load() || g_art_fetching.exchange(true)) return false;
        previous = std::move(g_art_thread);
        g_art_thread = std::thread([disc_id, overwrite, auto_fetch] {
            const auto summary = g_app.launcher->fetch_game_art(
                disc_id, overwrite,
                [&](const std::string &d, const std::string &title, int done, int total, bool saved_art) {
                    if (g_app.shutting_down.load()) return;
                    Json p;
                    p["type"] = "artFetchProgress";
                    p["discId"] = d;
                    p["title"] = title;
                    p["done"] = done;
                    p["total"] = total;
                    g_app.emit(p);
                    if (saved_art) g_app.emit_state();
                },
                &g_app.shutting_down);
            g_art_fetching = false;
            if (g_app.shutting_down.load()) return;
            g_app.emit_state();
            Json done;
            done["type"] = "artFetchDone";
            done["covers"] = summary.covers_updated;
            done["banners"] = summary.banners_updated;
            done["skipped"] = summary.skipped_existing;
            done["autoFetch"] = auto_fetch;
            if (!summary.error.empty()) {
                done["error"] = summary.error;
                done["errorCode"] = mhf::launcher::steamgriddb::error_code_name(summary.error_code);
            }
            g_app.emit(done);
        });
    }
    if (previous.joinable()) previous.join();
    return true;
}

void on_fetch_game_art(const char *id, const Json &args) {
    Json r;
    const auto &a = args.as_array();
    const std::string disc_id = a.empty() ? std::string() : a[0].as_string();
    const bool overwrite = a.size() >= 2 && a[1].as_bool();
    const std::string key = g_app.launcher->state()["settings"]["steamGridDbApiKey"].as_string();
    if (key.empty()) {
        r["started"] = false;
        r["error"] = "Add a SteamGridDB API key in Settings first.";
        reply(id, r);
        return;
    }
    if (!start_art_fetch(disc_id, overwrite, false)) {
        r["started"] = false;
        r["error"] = "Artwork download is already in progress.";
        reply(id, r);
        return;
    }
    r["started"] = true;
    reply(id, r);
}

void on_set_pseudonym(const char *id, const Json &args) {
    if (!args.as_array().empty()) g_app.launcher->set_pseudonym(args.as_array()[0].as_string());
    reply(id, g_app.launcher->state());
}

// The game wiki (docs/17-wiki.md). The game program reads it from the player's copy in the background, once per copy
// (and again when a launcher reads a newer layout); the UI asks for it and hears when it is ready.
// One game at a time: the others wait their turn, each asked for once.
std::mutex g_wiki_mutex;              // what follows
std::deque<std::string> g_wiki_games; // the game being read, then those waiting
std::thread g_wiki_worker;

// Whether `game` is being read or waits for it: its end will come as a "wiki" event.
bool wiki_reading(const std::string &game) {
    std::lock_guard lock(g_wiki_mutex);
    return std::find(g_wiki_games.begin(), g_wiki_games.end(), game) != g_wiki_games.end();
}

// Reads the wiki of `game` from its copy; what came of it, as the UI's event.
Json read_wiki(const std::string &game) {
    const auto plan = g_app.launcher->plan_wiki(game);
    Json e;
    e["type"] = "wiki";
    e["game"] = game;
    if (!plan.launch.error.empty()) {
        e["status"] = "unavailable";
        e["message"] = plan.launch.error;
        return e;
    }
    std::string error;
    auto process = platform::Process::start(plan.launch.program, plan.launch.args, plan.launch.cwd, plan.launch.log, error);
    const int code = process ? process->wait() : -1;
    if (code == 0 && Launcher::wiki_current(plan.file, game)) {
        e["status"] = "ready";
    } else if (code == 3) {
        e["status"] = "unavailable";
        e["message"] = "The wiki is not available for this release yet.";
    } else {
        e["status"] = "failed";
        e["message"] = process ? "The wiki could not be read from your copy (details in " + platform::to_utf8(plan.launch.log) + ")."
                               : error;
    }
    return e;
}

void start_wiki(const std::string &game) {
    if (Launcher::wiki_schema(game) == 0) return;
    std::lock_guard lock(g_wiki_mutex);
    if (std::find(g_wiki_games.begin(), g_wiki_games.end(), game) != g_wiki_games.end()) return;
    g_wiki_games.push_back(game);
    if (g_wiki_games.size() > 1) return;                // the worker takes it after the others
    if (g_wiki_worker.joinable()) g_wiki_worker.join(); // it emptied the list, and needs the lock no more
    g_wiki_worker = std::thread([game] {
        for (std::string now = game; !now.empty();) {
            const Json e = read_wiki(now);
            {
                std::lock_guard next(g_wiki_mutex);
                g_wiki_games.pop_front();
                if (g_app.shutting_down.load()) g_wiki_games.clear();
                now = g_wiki_games.empty() ? std::string() : g_wiki_games.front();
            }
            g_app.emit(e); // once it left the list, so that the page, which asks again, gets the file
        }
    });
}

// mhf_getWiki(game): {status: "ready", wiki: {...}} when the file is there, else {status: "building"} and the work
// starts; its end comes as a "wiki" event.
void on_get_wiki(const char *id, const Json &args) {
    const std::string game = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    const fs::path file = g_app.launcher->wiki_file(game);
    Json r;
    if (file.empty()) {
        r["status"] = "unavailable";
        r["message"] = "This game has no wiki yet.";
        reply(id, r);
        return;
    }
    if (!wiki_reading(game) && Launcher::wiki_current(file, game)) {
        std::ifstream in(file, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        // The file is already JSON: it goes to the page as it is, without being parsed here.
        g_app.host.answer(id, "{\"status\":\"ready\",\"wiki\":" + content + "}");
        return;
    }
    start_wiki(game);
    r["status"] = "building";
    reply(id, r);
}

// mhf_rebuildWiki(game): reads it again from the copy.
void on_rebuild_wiki(const char *id, const Json &args) {
    const std::string game = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    Json r;
    if (Launcher::wiki_schema(game) == 0) {
        r["status"] = "unavailable";
        r["message"] = "This game has no wiki yet.";
        reply(id, r);
        return;
    }
    if (!wiki_reading(game)) {
        std::error_code ec;
        if (const auto file = g_app.launcher->wiki_file(game); !file.empty()) fs::remove(file, ec);
        start_wiki(game);
    }
    r["status"] = "building";
    reply(id, r);
}

// mhf_getWishlist(game, hunter), mhf_setWishlist(game, hunter, entries): Launcher::wishlist, Launcher::set_wishlist.
void on_get_wishlist(const char *id, const Json &args) {
    const auto &a = args.as_array();
    std::optional<std::string> hunter;
    if (a.size() > 1 && a[1].is_string()) hunter = a[1].as_string();
    reply(id, g_app.launcher->wishlist(a.empty() ? std::string() : a[0].as_string(), hunter));
}
void on_set_wishlist(const char *id, const Json &args) {
    const auto &a = args.as_array();
    if (a.size() < 3 || !a[1].is_string()) return reply(id, g_app.launcher->wishlist(a.empty() ? std::string() : a[0].as_string()));
    reply(id, g_app.launcher->set_wishlist(a[0].as_string(), a[1].as_string(), a[2]));
}

void on_add_game(const char *id, const Json &) {
    Json r;
    if (g_app.busy) {
        r["started"] = false;
        reply(id, r);
        return;
    }
    const auto file = platform::open_file(native_window(), "Choose your copy of the game", "Disc and cartridge images",
                                          {"*.iso", "*.cso", "*.cci", "*.3ds", "*.cxi", "*.cia", "*.wua"});
    r["started"] = file.has_value();
    reply(id, r);
    if (!file) return;
    g_app.busy = true;
    const fs::path iso = *file;
    g_app.run_in_background([iso] {
        const std::string name = platform::to_utf8(iso.filename());
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        mhf::launcher::Progress progress{[&](const char *phase, double fraction) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last < std::chrono::milliseconds(60) && fraction < 1) return;
            last = now;
            Json e;
            e["type"] = "verify";
            e["phase"] = phase;
            e["progress"] = fraction;
            e["file"] = name;
            g_app.emit(e);
        }};
        auto result = g_app.launcher->add_game(iso, progress);
        Json e;
        if (result.game) {
            e["type"] = "verified";
            e["game"] = *result.game;
            // The wiki is read from the copy now, so that it is there the first time the player opens it.
            const std::string id = (*result.game)["id"].as_string();
            if ((*result.game)["supported"].as_bool() && Launcher::wiki_schema(id) != 0) start_wiki(id);
        } else {
            e["type"] = "verifyFailed";
            e["message"] = result.error;
        }
        g_app.emit(e);
        g_app.emit_state();
        g_app.busy = false;
        if (result.game && !g_app.shutting_down.load()) {
            const std::string added_disc = (*result.game)["discId"].as_string();
            if (g_app.launcher->should_auto_fetch_art(added_disc)) {
                start_art_fetch(added_disc, false, true);
            }
        }
    });
}

void on_remove_game(const char *id, const Json &args) {
    if (!args.as_array().empty()) g_app.launcher->remove_game(args.as_array()[0].as_string());
    reply(id, g_app.launcher->state());
}

// Saves found in a folder the player chose, waiting for the player to confirm the import.
struct PendingSaves {
    std::string disc_id;
    std::vector<Launcher::SaveCandidate> found;
} g_pending_saves;

void on_scan_saves(const char *id, const Json &args) {
    Json r;
    r["picked"] = false;
    g_pending_saves = {};
    const std::string disc = args.as_array().empty() ? std::string() : g_app.launcher->disc_id_for(args.as_array()[0].as_string());
    if (disc.empty()) {
        r["error"] = "Add your copy of the game first.";
        reply(id, r);
        return;
    }
    const auto folder = platform::open_folder(native_window(), "Choose the folder that holds your saves (PSP/SAVEDATA, or PPSSPP's memory stick folder)");
    if (!folder) {
        reply(id, r);
        return;
    }
    const auto scan = g_app.launcher->scan_saves(disc, *folder);
    r["picked"] = true;
    r["note"] = scan.note;
    Json::Array found;
    for (const auto &c : scan.found) {
        Json j;
        j["folder"] = c.folder;
        j["title"] = c.title;
        j["exists"] = c.exists;
        found.push_back(j);
    }
    r["found"] = Json(found);
    g_pending_saves = {disc, scan.found};
    reply(id, r);
}

void on_import_saves(const char *id, const Json &) {
    Json r;
    const auto pending = std::move(g_pending_saves);
    g_pending_saves = {};
    const auto result = g_app.launcher->import_saves(pending.disc_id, pending.found);
    r["imported"] = result.imported;
    r["backup"] = result.backup.empty() ? std::string() : platform::to_utf8(result.backup);
    r["error"] = result.error;
    reply(id, r);
}

// Android: copies a game's saves into a folder the player chooses, in the shape Import saves reads. On the desktop the
// saves are already in the player's own folders.
void on_export_saves(const char *id, const Json &args) {
    Json r;
    r["picked"] = false;
#if defined(__ANDROID__)
    const std::string disc = args.as_array().empty() ? std::string() : g_app.launcher->disc_id_for(args.as_array()[0].as_string());
    const fs::path saves = install::game_saves_dir(g_app.launcher->saves_dir(), mhf::launcher::saves_id(disc)) / "PSP" / "SAVEDATA";
    std::error_code ec;
    if (disc.empty() || !fs::is_directory(saves, ec) || fs::is_empty(saves, ec)) {
        r["error"] = "There are no saves yet.";
    } else if (const auto error = platform::android_hooks().export_folder(saves, "MHForever saves " + disc)) {
        r["picked"] = true;
        r["error"] = *error;
    }
#else
    (void)args;
#endif
    reply(id, r);
}

// Android: offers the last game's log to the player's other apps, for a report. On the desktop it is a file in the
// release's app/ folder, which anyone can open.
void on_share_log(const char *id, const Json &) {
    Json r;
    r["error"] = "";
#if defined(__ANDROID__)
    const fs::path log = g_app.launcher->programs_dir() / "game.log";
    std::error_code ec;
    if (!fs::is_regular_file(log, ec) || fs::file_size(log, ec) == 0) r["error"] = "There is no log yet. Play a game first.";
    else r["error"] = platform::android_hooks().share_log(log, MHF_VERSION_STRING);
#endif
    reply(id, r);
}

// Settings > Storage: a folder for the saves (args: [] to choose one, ["default"] to go back to the default one). Replies
// with what happened and the new state.
void on_saves_folder(const char *id, const Json &args) {
    Json r;
    const bool reset = !args.as_array().empty() && args.as_array()[0].as_string() == "default";
    const std::optional<fs::path> folder = reset ? std::optional<fs::path>(fs::path()) :
                                                   platform::open_folder(native_window(), "Choose where to keep your saves");
    r["picked"] = folder.has_value();
    if (folder) {
        const auto change = g_app.launcher->set_saves_folder(*folder);
        r["copied"] = change.copied;
        r["error"] = change.error;
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}

// Texture packs (Game settings > Texture pack), for the copy of the game Game settings shows. mode: "review" asks for a folder and reviews the pack in it (nothing changes;
// on Android the pack in it is copied at once, as "copy" does, and the reply has "copying"),
// "use" uses the reviewed pack where it is, "copy" copies it into the data folder on a thread of its own
// (texturePackProgress events, then texturePackDone or texturePackFailed), "cancel" stops a copy, "on" / "off" switch
// the pack, "none" forgets it (deleting the copy in the data folder).
std::mutex g_pack_mutex;
fs::path g_pack_reviewed;               // the folder the last review was of
std::string g_pack_disc;                // and the copy it was for
std::atomic<bool> g_pack_cancel{false}; // a copy should stop
std::atomic<bool> g_pack_copying{false};

using PackProgress = std::function<bool(double, const std::string &)>;

// Runs `work` on a thread of its own, which says in the page how it goes.
void copy_pack(std::function<bool(const PackProgress &, std::string &)> work) {
    if (g_pack_copying.exchange(true)) return;
    g_pack_cancel = false;
    std::thread([work = std::move(work)] {
        std::string error;
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        const bool ok = work([&last](double share, const std::string &file) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last >= std::chrono::milliseconds(100) || share >= 1.0) {
                last = now;
                Json e;
                e["type"] = "texturePackProgress";
                e["progress"] = share;
                e["file"] = file;
                g_app.emit(e);
            }
            return !g_pack_cancel.load();
        }, error);
        g_pack_copying = false;
        Json e;
        e["type"] = ok ? "texturePackDone" : "texturePackFailed";
        e["message"] = error;
        g_app.emit(e);
        g_app.emit_state();
    }).detach();
}

#if defined(__ANDROID__)
// Copies the pack in a folder the player chose (platform::AndroidHooks::pick_tree) into the data folder.
bool install_android_pack(const std::string &tree, const std::string &disc, const PackProgress &progress, std::string &error) {
    progress(0.0, "");
    const auto documents = platform::android_hooks().list_tree(tree);
    if (!documents) {
        error = "The folder cannot be read.";
        return false;
    }
    std::vector<std::string> paths;
    for (const auto &d : *documents) paths.push_back(d.path);
    // A PS2 game's pack has no ini: any folder with images of one (platforms/ps2/tools/texture_names.hpp).
    const bool ps2 = g_app.launcher->is_ps2_disc(disc);
    const std::optional<std::string> pack = !ps2 ? mhf::psp::textures::Pack::locate(paths, disc)
                                            : std::any_of(paths.begin(), paths.end(), mhf::ps2::is_texture_file) ? std::optional<std::string>("") : std::nullopt;
    if (!pack) {
        const bool zip = std::any_of(paths.begin(), paths.end(), [](const std::string &p) { return p.ends_with(".zip"); });
        error = zip ? "Unzip the pack first, then choose its folder."
              : ps2 ? "No texture pack here: choose the folder that holds the pack's images."
                    : "No texture pack here: choose the folder that holds textures.ini (or the pack's main folder).";
        return false;
    }
    std::vector<Launcher::PackFile> files;
    std::vector<std::string> ids;
    for (const auto &d : *documents) {
        if (!d.path.starts_with(*pack)) continue;
        files.push_back({d.path.substr(pack->size()), d.size});
        ids.push_back(d.id);
    }
    const auto copy = [&](std::size_t file, const fs::path &to, std::string &why) {
        why = platform::android_hooks().copy_document(tree, ids[file], to);
        return why.empty();
    };
    // Four at once: most of the time goes in asking the system for each of thousands of small files.
    return g_app.launcher->install_texture_pack(disc, files, copy, 4, progress, error);
}
#endif

void on_texture_pack(const char *id, const Json &args) {
    Json r;
    const auto &a = args.as_array();
    const std::string mode = a.empty() ? std::string() : a[0].as_string();
    const std::string disc = g_app.launcher->disc_id_for("");
    r["error"] = std::string();
    if (disc.empty() && mode != "cancel") {
        r["error"] = std::string("Add your copy of the game first.");
    } else if (mode == "on" || mode == "off") {
        g_app.launcher->set_texture_pack_enabled(disc, mode == "on");
    } else if (mode == "none") {
        if (!g_pack_copying) g_app.launcher->set_texture_pack(disc, fs::path());
    } else if (mode == "review") {
        r["picked"] = false;
#if defined(__ANDROID__)
        // The app cannot read the folder by path, so it is not reviewed or used where it is: the pack in it is copied.
        if (g_pack_copying) {
            r["error"] = std::string("A pack is being copied already.");
        } else if (const auto tree = platform::android_hooks().pick_tree("Choose the texture pack's folder")) {
            r["picked"] = true;
            r["copying"] = true;
            copy_pack([tree = *tree, disc](const PackProgress &progress, std::string &error) {
                return install_android_pack(tree, disc, progress, error);
            });
        }
#else
        if (const std::optional<fs::path> folder = platform::open_folder(native_window(), "Choose the texture pack's folder")) {
            r["picked"] = true;
            r["review"] = g_app.launcher->review_texture_pack(disc, *folder);
            std::lock_guard lock(g_pack_mutex);
            g_pack_reviewed = platform::from_utf8(r["review"]["folder"].as_string());
            g_pack_disc = disc;
        }
#endif
    } else if (mode == "use") {
        std::lock_guard lock(g_pack_mutex);
        if (g_pack_reviewed.empty() || g_pack_disc != disc || !g_app.launcher->set_texture_pack(disc, g_pack_reviewed)) {
            r["error"] = std::string("That folder holds no usable pack.");
        }
    } else if (mode == "copy") {
        fs::path folder;
        {
            std::lock_guard lock(g_pack_mutex);
            if (g_pack_disc == disc) folder = g_pack_reviewed;
        }
        if (folder.empty() || g_pack_copying) {
            r["error"] = std::string(folder.empty() ? "Choose a pack first." : "A pack is being copied already.");
        } else {
            copy_pack([folder, disc](const PackProgress &progress, std::string &error) {
                return g_app.launcher->install_texture_pack(disc, folder, progress, error);
            });
        }
    } else if (mode == "cancel") {
        g_pack_cancel = true;
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}


#if defined(__ANDROID__)
// Copies a folder the player chose (platform::AndroidHooks::pick_tree) into `parent`, where it can be read: `to` is the
// copy. An error, or empty.
std::string copy_tree(const std::string &tree, const fs::path &parent, fs::path &to) {
    const auto documents = platform::android_hooks().list_tree(tree);
    if (!documents) return "The folder cannot be read.";
    if (documents->size() > 2000) return "That folder holds too many files. Choose the mod's own folder.";
    // Its name, which the mod keeps: a document's id is where it is ("primary:Download/A mod/mod.ini"). Where it is not,
    // the same name for the same folder.
    std::string name = "mod_" + std::to_string(std::hash<std::string>{}(tree));
    if (!documents->empty()) {
        const auto &d = documents->front();
        if (d.id.ends_with("/" + d.path)) {
            const std::string folder = d.id.substr(0, d.id.size() - d.path.size() - 1);
            if (const std::string last = folder.substr(folder.find_last_of("/:") + 1); !last.empty() && last != "." && last != "..") name = last;
        }
    }
    to = parent / platform::from_utf8(name);
    std::error_code ec;
    for (const auto &d : *documents) {
        const fs::path file = to / platform::from_utf8(d.path);
        fs::create_directories(file.parent_path(), ec);
        if (std::string why = platform::android_hooks().copy_document(tree, d.id, file); !why.empty()) return why;
    }
    return {};
}
#endif

// The chosen copy's mods (Game settings > Mods): see mhf_mods in bridge.ts.
void on_mods(const char *id, const Json &args) {
    const auto &a = args.as_array();
    const auto text = [&](std::size_t i) { return i < a.size() ? a[i].as_string() : std::string(); };
    const std::string action = text(0), mod = text(1);
    const std::string disc = g_app.launcher->disc_id_for("");
    Json r(Json::Object{});
    if (action == "details") {
        r["details"] = g_app.launcher->mod_details(disc, mod);
        reply(id, r);
        return;
    }
    if ((action == "file" || action == "folder") && g_app.busy) {
        r["error"] = "Close the game first.";
    } else if (action == "file" || action == "folder") {
        std::string tree;
        std::optional<fs::path> from;
        if (action == "file") {
            from = platform::open_file(native_window(), "Choose a mod", "Mods", g_app.launcher->mod_file_types(disc));
        } else {
#if defined(__ANDROID__)
            if (const auto picked = platform::android_hooks().pick_tree("Choose the mod's folder")) {
                tree = *picked;
                from = fs::path();
            }
#else
            from = platform::open_folder(native_window(), "Choose the mod's folder");
#endif
        }
        if (from) {
            // A few hundred megabytes at most, with the window alive meanwhile.
            g_app.busy = true;
            g_app.run_in_background([call = std::string(id), disc, tree, from = *from] {
                Json done(Json::Object{});
                std::string error;
                fs::path source = from;
#if defined(__ANDROID__)
                std::error_code ec;
                if (!tree.empty()) {
                    const fs::path parent = g_app.launcher->data_dir() / "incoming" / "mod";
                    fs::remove_all(parent, ec);
                    source = parent / "mod";
                    error = copy_tree(tree, parent, source);
                }
#endif
                if (error.empty()) {
                    const auto imported = g_app.launcher->import_mods(disc, source);
                    error = imported.error;
                    if (!imported.added.empty()) done["added"] = static_cast<int>(imported.added.size());
                }
#if defined(__ANDROID__)
                fs::remove_all(source.parent_path(), ec); // the app's copy of what was chosen
#endif
                if (!error.empty()) done["error"] = error;
                g_app.busy = false;
                if (g_app.shutting_down.load()) return;
                done["state"] = g_app.launcher->state();
                reply(call.c_str(), done);
            });
            return;
        }
    } else if (action == "on" || action == "off") {
        g_app.launcher->set_mod(disc, mod, action == "on");
    } else if (action == "choose") {
        g_app.launcher->set_mod(disc, mod, true, text(2));
    } else if (action == "option" && !text(2).empty()) {
        g_app.launcher->set_mod_option(disc, mod, text(2), text(3));
    } else if (action == "defaults") {
        g_app.launcher->set_mod_option(disc, mod, "", "");
    } else if (action == "up" || action == "down") {
        g_app.launcher->move_mod(disc, mod, action == "up" ? -1 : 1);
    } else if (action == "remove") {
        g_app.launcher->remove_mod(disc, mod);
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}

void on_pick_executable(const char *id, const Json &) {
    if (const auto file = platform::open_file(native_window(), "Locate the decrypted executable or the recompiled code (developer build)",
                                              "Executables and libraries", {"*.BIN", "*.bin", "*.elf", "*.prx", "*.dll", "*.so", "*.dylib"})) {
        g_app.launcher->set_executable(*file);
    }
    reply(id, g_app.launcher->state());
}

// HunterVerse's VPN certificate: 'add' asks for the .ovpn file and keeps a copy, 'remove' forgets it.
void on_hunterverse_certificate(const char *id, const Json &args) {
    const std::string mode = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    Json r(Json::Object{});
    std::string error;
    if (mode == "remove") {
        error = g_app.launcher->set_hunterverse_certificate({});
    } else if (mode == "add") {
        if (const auto file = platform::open_file(native_window(), "Choose the .ovpn file from HunterVerse's e-mail", "OpenVPN certificates", {"*.ovpn", "*.conf"})) {
            error = g_app.launcher->set_hunterverse_certificate(*file);
        }
    }
    if (!error.empty()) r["error"] = error;
    r["state"] = g_app.launcher->state();
    reply(id, r);
}

// The chosen copy's Freedom DX folder: asks for it and copies it into the copy's saves.
void on_fdx_data(const char *id, const Json &) {
    Json r(Json::Object{});
    const std::string disc_id = g_app.launcher->disc_id_for("");
    if (const auto folder = platform::open_folder(native_window(), "Choose the FDXDAT folder from your Freedom DX download")) {
        r["picked"] = true;
        if (const std::string error = g_app.launcher->set_fdx_data(disc_id, *folder); !error.empty()) r["error"] = error;
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}

// The chosen copy's game update (3DS, Game settings > Game update): 'add' asks for the update's .cia and keeps a copy of
// it, 'remove' goes back to the game without it.
void on_game_update(const char *id, const Json &args) {
    const std::string mode = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    Json r(Json::Object{});
    const std::string disc_id = g_app.launcher->disc_id_for("");
    if (g_app.busy) {
        r["error"] = "Close the game first.";
    } else if (mode == "add") {
        if (const auto file = platform::open_file(native_window(), "Choose the game's update", "3DS game updates", {"*.cia", "*.cxi"})) {
            // Checked, copied and its code prepared: a few seconds, with the window alive.
            g_app.busy = true;
            g_app.run_in_background([call = std::string(id), disc_id, file = *file] {
                Json done(Json::Object{});
                done["picked"] = true;
                if (const std::string error = g_app.launcher->set_game_update(disc_id, file); !error.empty()) done["error"] = error;
                g_app.busy = false;
                if (g_app.shutting_down.load()) return;
                done["state"] = g_app.launcher->state();
                reply(call.c_str(), done);
            });
            return;
        }
    } else if (mode == "remove") {
        if (const std::string error = g_app.launcher->set_game_update(disc_id, {}); !error.empty()) r["error"] = error;
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}

// The chosen copy's text font: 'choose' asks for a font file, 'default' goes back to Liberation Sans with the HD text.
void on_text_font(const char *id, const Json &args) {
    const std::string mode = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    Json r(Json::Object{});
    const std::string disc_id = g_app.launcher->disc_id_for("");
    if (mode == "choose") {
        if (const auto file = platform::open_file(native_window(), "Choose a font", "Fonts", {"*.ttf", "*.otf", "*.ttc", "*.TTF", "*.OTF"})) {
            r["picked"] = true;
            if (const std::string error = g_app.launcher->set_text_font(disc_id, *file); !error.empty()) r["error"] = error;
        }
    } else if (mode == "default") {
        g_app.launcher->set_text_font(disc_id, {});
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}

void on_copy_text(const char *id, const Json &args) {
    const bool ok = !args.as_array().empty() && platform::copy_to_clipboard(native_window(), args.as_array()[0].as_string());
    reply(id, Json(ok));
}

// Measures one ad hoc server for the Online settings on a thread of its own (a slow server must not hold the window), and
// replies with the milliseconds it took to connect, or null when it could not.
void on_probe_server(const char *id, const Json &args) {
    const std::string server = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    std::thread([call = std::string(id), server] {
        // A saved address is at most 253 bytes; the derived relay address can add ":65535".
        const auto ms = server.empty() || server.size() > 259 ? std::nullopt : mhf::launcher::probe_server(server, 3000);
        g_app.host.answer(call, (ms ? Json(*ms) : Json(nullptr)).dump());
    }).detach();
}

// RetroAchievements: [user, password] -> {ok, error, refused}, then a state event. The password goes to
// RetroAchievements and is dropped here.
void on_ra_sign_in(const char *id, const Json &args) {
    const auto &a = args.as_array();
    std::string user = a.size() > 0 ? a[0].as_string() : std::string();
    std::string password = a.size() > 1 ? a[1].as_string() : std::string();
    std::thread([call = std::string(id), user = std::move(user), password = std::move(password)]() mutable {
        Json r = g_app.launcher->ra_sign_in(user, password);
        std::fill(password.begin(), password.end(), '\0');
        g_app.host.answer(call, r.dump());
        g_app.emit_state();
    }).detach();
}

void on_ra_sign_out(const char *id, const Json &) {
    g_app.launcher->ra_sign_out();
    reply(id, g_app.launcher->state());
    g_app.emit_state();
}

void on_ra_set_enabled(const char *id, const Json &args) {
    if (!args.as_array().empty()) g_app.launcher->ra_set_enabled(args.as_array()[0].as_bool(true));
    reply(id, g_app.launcher->state());
    g_app.emit_state();
}

// [discId] -> Launcher::ra_game, then a state event (the account's points).
// [achievementId] -> {opened}: that achievement's page on retroachievements.org in the system's browser. Only a
// number is taken, so the page can open nothing else.
void on_ra_open_achievement(const char *id, const Json &args) {
    const double n = args.as_array().empty() ? 0.0 : args.as_array()[0].as_number();
    bool opened = false;
    if (n >= 1 && n < 4294967296.0 && n == static_cast<double>(static_cast<std::uint64_t>(n))) {
        opened = platform::open_in_browser("https://retroachievements.org/achievement/" +
                                           std::to_string(static_cast<std::uint64_t>(n)));
    }
    Json out;
    out["opened"] = opened;
    reply(id, out);
}

void on_ra_game(const char *id, const Json &args) {
    const std::string disc = args.as_array().empty() ? std::string() : args.as_array()[0].as_string();
    std::thread([call = std::string(id), disc] {
        const Json r = g_app.launcher->ra_game(disc);
        g_app.host.answer(call, r.dump());
        g_app.emit_state();
    }).detach();
}

void on_set_friends(const char *id, const Json &args) {
    const auto &a = args.as_array();
    if (a.size() >= 2) g_app.launcher->set_friends(a[0], a[1]);
    reply(id, g_app.launcher->state());
}

void on_set_game_friends(const char *id, const Json &args) {
    if (!args.as_array().empty()) g_app.launcher->write_game_friends(args.as_array()[0]);
    reply(id, Json(true));
}

void on_export_identity(const char *id, const Json &) {
    Json r;
    r["saved"] = false;
    if (const auto file = platform::save_file(native_window(), "Back up my identity", "mhforever-identity.json")) {
        bool written = false;
        {
            std::ofstream out(*file, std::ios::binary | std::ios::trunc);
            out << g_app.launcher->identity_backup().dump(true) << '\n';
            written = static_cast<bool>(out);
        }
        r["saved"] = written && platform::finish_save(*file);
    }
    reply(id, r);
}

// Where a game names the card it draws with.
std::string start_of_log(const fs::path &log) {
    std::ifstream in(log, std::ios::binary);
    std::string out(256u * 1024u, '\0');
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<std::size_t>(in.gcount()));
    return out;
}

std::string tail_of_log(const fs::path &log, std::size_t lines) {
    std::ifstream in(log);
    std::vector<std::string> all;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty()) all.push_back(line);
    }
    std::string out;
    for (std::size_t i = all.size() > lines ? all.size() - lines : 0; i < all.size(); ++i) out += all[i] + "\n";
    return out;
}

void on_select_game(const char *id, const Json &args) {
    if (!args.as_array().empty()) g_app.launcher->select_game(args.as_array()[0].as_string());
    reply(id, g_app.launcher->state());
}

// ---------------------------------------------------------------- updates (docs/07-launcher-ux.md)

namespace update = mhf::launcher::update;

std::mutex g_update_mutex;
std::optional<update::Release> g_update; // a newer release, once the check found one

Json update_info(const update::Release &release) {
    Json e;
    e["version"] = release.version;
    e["page"] = release.page;
    e["size"] = static_cast<double>(release.archive_size);
    return e;
}

// The program a restart starts: on Linux the starter (MHForever) beside the app/ folder this window is in.
fs::path launcher_program() {
#if defined(_WIN32)
    return platform::install_dir() / "MHForever.exe";
#else
    return platform::install_dir() / "MHForever";
#endif
}

// Asks GitHub for the latest release on a thread of its own; when it is newer, the UI hears of it. Any failure (offline,
// GitHub's rate limit) just means no update this time.
void check_for_update() {
    std::thread([] {
        std::string error;
        const auto release = update::check(g_app.launcher->data_dir() / "update", MHF_VERSION_STRING, error);
        if (!release) return; // none newer, or offline or GitHub's rate limit: no update this time
        {
            std::lock_guard lock(g_update_mutex);
            g_update = *release;
        }
        Json e = update_info(*release);
        e["type"] = "update";
        g_app.emit(e);
    }).detach();
}

void on_update_info(const char *id, const Json &) {
    std::lock_guard lock(g_update_mutex);
    reply(id, g_update ? update_info(*g_update) : Json(nullptr));
}

// Downloads the new release, checks it against the SHA-256 GitHub gives for it, puts its files in place (the replaced
// ones are kept as <name>.old until the next start) and restarts the launcher. Nothing is changed unless all of that works.
void on_install_update(const char *id, const Json &) {
    Json r;
    std::optional<update::Release> release;
    {
        std::lock_guard lock(g_update_mutex);
        release = g_update;
    }
    r["started"] = release.has_value() && !g_app.busy;
    reply(id, r);
    if (!r["started"].as_bool()) return;
    g_app.busy = true;
    g_app.run_in_background([release = *release] {
        const fs::path work = g_app.launcher->data_dir() / "update";
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        const auto phase = [&](const char *name, double progress) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last < std::chrono::milliseconds(100) && progress < 1.0) return;
            last = now;
            Json e;
            e["type"] = "updateProgress";
            e["phase"] = name;
            e["progress"] = progress;
            g_app.emit(e);
        };
        const auto fail = [](const std::string &message) {
            Json e;
            e["type"] = "updateFailed";
            e["message"] = message;
            g_app.busy = false;
            g_app.emit(e);
        };
        if (const std::string error = update::apply(release, work, platform::install_dir(), phase); !error.empty()) {
            return fail(error);
        }
        Json e;
        e["type"] = "updateReady";
        e["version"] = release.version;
        g_app.emit(e);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500)); // the UI says it restarts
        std::string error;
#if defined(__APPLE__)
        // The new bundle is at the same path: LaunchServices starts it as a new application (-n, this one still runs).
        const auto bundle = update::app_bundle(platform::install_dir());
        const bool restarted = bundle && platform::Process::start("/usr/bin/open", {"-n", platform::to_utf8(*bundle)},
                                                                  bundle->parent_path(), work / "restart.log", error);
        if (!restarted) {
#else
        if (!platform::Process::start(launcher_program(), {}, platform::install_dir(), work / "restart.log", error)) {
#endif
            return fail("The update is installed: start MHForever again. (" + error + ")");
        }
        g_app.host.terminate();
    });
}

void on_play(const char *id, const Json &args) {
    Json r;
    if (g_app.busy || args.as_array().empty()) {
        r["started"] = false;
        reply(id, r);
        return;
    }
    r["started"] = true;
    reply(id, r);
    g_app.busy = true;
    const std::string game = args.as_array()[0].as_string();
    g_app.run_in_background([game] {
        const auto phase = [](const char *p) {
            Json e;
            e["type"] = "launch";
            e["phase"] = p;
            g_app.emit(e);
        };
        const auto fail = [](const std::string &message) {
            Json e;
            e["type"] = "launchFailed";
            e["message"] = message;
            g_app.emit(e);
            g_app.busy = false;
        };
        phase("checking");
        auto plan = g_app.launcher->plan_launch(game);
        if (!plan.error.empty()) return fail(plan.error);
        std::this_thread::sleep_for(std::chrono::milliseconds(350)); // let the step animate
        std::string error;
        const std::string graphics_choice = g_app.launcher->graphics_choice();
        graphics::apply(plan.program, graphics_choice); // at every start: Windows keeps it by path, and a new release may have another
        auto process = platform::Process::start(plan.program, plan.args, plan.cwd, plan.log, error, plan.env);
        if (!process) return fail(error);
        phase("starting");
        const auto started = std::chrono::steady_clock::now();
        auto looked = started;
        const std::int64_t since = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        DiscordPresence discord;
        discord.show(g_app.launcher->playing(plan.disc_id, since));
        bool running = false;
        int code = 0;
        while (true) {
            if (auto exited = process->poll()) {
                code = *exited;
                break;
            }
            // What the player changes in the game's menu (the room, the server) reaches the UI while they play: friends
            // see where they are.
            if (std::chrono::steady_clock::now() - looked > std::chrono::seconds(2)) {
                looked = std::chrono::steady_clock::now();
                std::error_code ec;
                if (fs::exists(g_app.launcher->controls_file(), ec)) {
                    g_app.launcher->import_game_controls();
                    g_app.emit_state();
                }
                discord.show(g_app.launcher->playing(plan.disc_id, since)); // the switch in Settings acts at once
                for (const auto &[action, key] : g_app.launcher->take_friend_actions()) { // Invite, Not now in the game's menu
                    Json e;
                    e["type"] = "gameFriend";
                    e["action"] = action;
                    e["key"] = key;
                    g_app.emit(e);
                }
            }
            if (!running && std::chrono::steady_clock::now() - started > std::chrono::milliseconds(1500)) {
                running = true;
                phase("running");
                show_launcher(false);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        discord.show(std::nullopt);
        if (running) show_launcher(true);
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        if (code != 0 && seconds < 10) {
#if defined(__ANDROID__)
            const std::string where = "Its log can be shared from Settings > About";
#else
            const std::string where = "Its log is in " + platform::to_utf8(plan.log);
#endif
            return fail("The game closed right away (code " + std::to_string(code) + "). " + where + ".\n\n" + tail_of_log(plan.log, 4));
        }
        g_app.launcher->import_game_controls();
        if (seconds >= 5) g_app.launcher->record_session(plan.disc_id, seconds);
        Json e;
        e["type"] = "exited";
        e["code"] = code;
        e["seconds"] = static_cast<std::int64_t>(seconds);
        // The game drew with the slower card, and nobody asked for it.
        if (const auto &cards = graphics::cards(); cards.size() > 1 && graphics_choice != "low") {
            const std::string used = graphics::card_in_log(start_of_log(plan.log), cards);
            if (!used.empty() && used != cards.front()) {
                e["slowCard"] = used;
                e["fastCard"] = cards.front();
            }
        }
        g_app.emit(e);
        g_app.emit_state();
        g_app.busy = false;
    });
}

} // namespace

namespace mhf::launcher::app {

const std::vector<Binding> &bindings() {
    static const std::vector<Binding> table = {
        {"mhf_getState", on_get_state},
        {"mhf_setSettings", on_set_settings},
        {"mhf_setGameArt", on_set_game_art},
        {"mhf_getGameArt", on_get_game_art},
        {"mhf_fetchGameArt", on_fetch_game_art},
        {"mhf_setPseudonym", on_set_pseudonym},
        {"mhf_addGame", on_add_game},
        {"mhf_removeGame", on_remove_game},
        {"mhf_pickExecutable", on_pick_executable},
        {"mhf_hunterverseCertificate", on_hunterverse_certificate},
        {"mhf_savesFolder", on_saves_folder},
        {"mhf_texturePack", on_texture_pack},
        {"mhf_mods", on_mods},
        {"mhf_updateInfo", on_update_info},
        {"mhf_installUpdate", on_install_update},
        {"mhf_scanSaves", on_scan_saves},
        {"mhf_importSaves", on_import_saves},
        {"mhf_exportSaves", on_export_saves},
        {"mhf_shareLog", on_share_log},
        {"mhf_selectGame", on_select_game},
        {"mhf_play", on_play},
        {"mhf_copyText", on_copy_text},
        {"mhf_textFont", on_text_font},
        {"mhf_fdxData", on_fdx_data},
        {"mhf_gameUpdate", on_game_update},
        {"mhf_exportIdentity", on_export_identity},
        {"mhf_setFriends", on_set_friends},
        {"mhf_setGameFriends", on_set_game_friends},
        {"mhf_probeServer", on_probe_server},
        {"mhf_raSignIn", on_ra_sign_in},
        {"mhf_raSignOut", on_ra_sign_out},
        {"mhf_raSetEnabled", on_ra_set_enabled},
        {"mhf_raGame", on_ra_game},
        {"mhf_raOpenAchievement", on_ra_open_achievement},
        {"mhf_getWiki", on_get_wiki},
        {"mhf_rebuildWiki", on_rebuild_wiki},
        {"mhf_getWishlist", on_get_wishlist},
        {"mhf_setWishlist", on_set_wishlist},
    };
    return table;
}

// Copies whose check is missing or old (Launcher::recheck_copies), looked at while the launcher is already in use.
std::thread g_check_thread;

void call(Handler handler, const char *id, const char *request) { handler(id, args_of(request)); }

void start(std::unique_ptr<Launcher> launcher, Host host, bool check_updates) {
    g_app.launcher = std::move(launcher);
    g_app.host = std::move(host);
    g_check_thread = std::thread([] {
        if (g_app.launcher->recheck_copies(&g_app.shutting_down)) g_app.emit_state();
    });
    if (!check_updates) return;
    update::remove_old(platform::install_dir()); // what the last update replaced, now that it is not running
    if (g_app.launcher->state()["settings"]["checkUpdates"].as_bool()) check_for_update();
}

void stop() {
    g_app.shutting_down = true;
    {
        std::thread art;
        {
            std::lock_guard lock(g_art_thread_mutex);
            art = std::move(g_art_thread);
        }
        if (art.joinable()) art.join();
    }
    if (g_check_thread.joinable()) g_check_thread.join(); // it stops after the copy it is reading
    if (g_app.worker.joinable()) g_app.worker.detach(); // a running game keeps going after the launcher closes
    if (g_wiki_worker.joinable()) g_wiki_worker.detach(); // an extraction under way finishes on its own
}

} // namespace mhf::launcher::app
