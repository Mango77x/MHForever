// The launcher's entry point: a system web view showing the embedded UI, with `mhf_*` functions bound for it
// (launcher/ui/src/bridge.ts documents the protocol). Long work runs on worker threads and reports back through
// `window.__mhfEvent`.

#include "cli.hpp"
#include "launcher.hpp"
#include "platform.hpp"
#include "probe.hpp"
#include "updater.hpp"

#include "webview/webview.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

extern const unsigned char kUiHtml[];
extern const std::size_t kUiHtmlSize;

namespace {

using mhf::launcher::Json;
using mhf::launcher::Launcher;
namespace platform = mhf::launcher::platform;
namespace fs = std::filesystem;

struct App {
    webview_t view{};
    std::unique_ptr<Launcher> launcher;
    std::atomic<bool> busy{false}; // a verification or a game session is running
    std::atomic<bool> shutting_down{false};
    std::thread worker;

    // Runs `js` on the UI thread (safe from any thread).
    void eval(std::string js) {
        if (shutting_down.load()) return;
        auto *payload = new std::string(std::move(js));
        webview_dispatch(
            view,
            [](webview_t w, void *arg) {
                std::unique_ptr<std::string> s(static_cast<std::string *>(arg));
                webview_eval(w, s->c_str());
            },
            payload);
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

void reply(const char *id, const Json &value) { webview_return(g_app.view, id, 0, value.dump().c_str()); }

using Handler = void (*)(const char *id, const Json &args);

void bind(const char *name, Handler handler) {
    webview_bind(
        g_app.view, name,
        [](const char *id, const char *req, void *arg) {
            reinterpret_cast<Handler>(arg)(id, args_of(req));
        },
        reinterpret_cast<void *>(handler));
}

void *native_window() { return webview_get_window(g_app.view); }

// In Steam's Game Mode the launcher's window steps aside while the game runs, and comes back when it closes.
void show_launcher(bool shown) {
    if (!platform::game_mode()) return;
    webview_dispatch(
        g_app.view, [](webview_t, void *arg) { platform::show_window(native_window(), arg != nullptr); },
        shown ? &g_app : nullptr);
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
// Joined cleanly on shutdown before webview_destroy() so the worker never touches freed state.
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
std::atomic<bool> g_wiki_running{false};
std::thread g_wiki_worker;

void start_wiki(const std::string &game) {
    if (g_wiki_running.exchange(true)) return;
    if (g_wiki_worker.joinable()) g_wiki_worker.join();
    g_wiki_worker = std::thread([game] {
        const auto plan = g_app.launcher->plan_wiki(game);
        Json e;
        e["type"] = "wiki";
        e["game"] = game;
        if (!plan.launch.error.empty()) {
            e["status"] = "unavailable";
            e["message"] = plan.launch.error;
        } else {
            std::string error;
            auto process = platform::Process::start(plan.launch.program, plan.launch.args, plan.launch.cwd,
                                                    plan.launch.log, error);
            const int code = process ? process->wait() : -1;
            if (code == 0 && Launcher::wiki_current(plan.file)) {
                e["status"] = "ready";
            } else if (code == 3) {
                e["status"] = "unavailable";
                e["message"] = "The wiki is not available for this release yet.";
            } else {
                e["status"] = "failed";
                e["message"] = process ? "The wiki could not be read from your copy (details in " +
                                             platform::to_utf8(plan.launch.log) + ")."
                                       : error;
            }
        }
        g_wiki_running = false;
        g_app.emit(e);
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
    if (!g_wiki_running && Launcher::wiki_current(file)) {
        std::ifstream in(file, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        // The file is already JSON: it goes to the page as it is, without being parsed here.
        webview_return(g_app.view, id, 0, ("{\"status\":\"ready\",\"wiki\":" + content + "}").c_str());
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
    if (g_wiki_running) {
        r["status"] = "building";
    } else {
        std::error_code ec;
        if (const auto file = g_app.launcher->wiki_file(game); !file.empty()) fs::remove(file, ec);
        start_wiki(game);
        r["status"] = "building";
    }
    reply(id, r);
}

void on_add_game(const char *id, const Json &) {
    Json r;
    if (g_app.busy) {
        r["started"] = false;
        reply(id, r);
        return;
    }
    const auto file = platform::open_file(native_window(), "Choose your copy of the game", "Disc and cartridge images",
                                          {"*.iso", "*.cso", "*.cci", "*.3ds"});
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
            if ((*result.game)["supported"].as_bool()) start_wiki((*result.game)["id"].as_string());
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

// Texture packs (Game settings > Texture pack), for the copy of the game Game settings shows. mode: "review" asks for a folder and reviews the pack in it (nothing changes),
// "use" uses the reviewed pack where it is, "copy" copies it into the data folder on a thread of its own
// (texturePackProgress events, then texturePackDone or texturePackFailed), "cancel" stops a copy, "on" / "off" switch
// the pack, "none" forgets it (deleting the copy in the data folder).
std::mutex g_pack_mutex;
fs::path g_pack_reviewed;               // the folder the last review was of
std::string g_pack_disc;                // and the copy it was for
std::atomic<bool> g_pack_cancel{false}; // a copy should stop
std::atomic<bool> g_pack_copying{false};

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
        if (const std::optional<fs::path> folder = platform::open_folder(native_window(), "Choose the texture pack's folder")) {
            r["picked"] = true;
            r["review"] = g_app.launcher->review_texture_pack(disc, *folder);
            std::lock_guard lock(g_pack_mutex);
            g_pack_reviewed = platform::from_utf8(r["review"]["folder"].as_string());
            g_pack_disc = disc;
        }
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
        if (folder.empty() || g_pack_copying.exchange(true)) {
            r["error"] = std::string(folder.empty() ? "Choose a pack first." : "A pack is being copied already.");
        } else {
            g_pack_cancel = false;
            std::thread([folder, disc] {
                std::string error;
                auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
                const bool ok = g_app.launcher->install_texture_pack(disc, folder, [&last](double share, const std::string &file) {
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
    } else if (mode == "cancel") {
        g_pack_cancel = true;
    }
    r["state"] = g_app.launcher->state();
    reply(id, r);
}


void on_pick_executable(const char *id, const Json &) {
    if (const auto file = platform::open_file(native_window(), "Locate the decrypted executable or the recompiled code (developer build)",
                                              "Executables and libraries", {"*.BIN", "*.bin", "*.elf", "*.prx", "*.dll", "*.so"})) {
        g_app.launcher->set_executable(*file);
    }
    reply(id, g_app.launcher->state());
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
        auto *payload = new std::pair<std::string, std::string>(call, (ms ? Json(*ms) : Json(nullptr)).dump());
        webview_dispatch(
            g_app.view,
            [](webview_t w, void *arg) {
                std::unique_ptr<std::pair<std::string, std::string>> p(static_cast<std::pair<std::string, std::string> *>(arg));
                webview_return(w, p->first.c_str(), 0, p->second.c_str());
            },
            payload);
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
        std::ofstream out(*file, std::ios::binary | std::ios::trunc);
        out << g_app.launcher->identity_backup().dump(true) << '\n';
        r["saved"] = static_cast<bool>(out);
    }
    reply(id, r);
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
        if (!platform::Process::start(launcher_program(), {}, platform::install_dir(), work / "restart.log", error)) {
            return fail("The update is installed: start MHForever again. (" + error + ")");
        }
        webview_dispatch(g_app.view, [](webview_t w, void *) { webview_terminate(w); }, nullptr);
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
        auto process = platform::Process::start(plan.program, plan.args, plan.cwd, plan.log, error);
        if (!process) return fail(error);
        phase("starting");
        const auto started = std::chrono::steady_clock::now();
        auto looked = started;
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
        if (running) show_launcher(true);
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        if (code != 0 && seconds < 10) {
            return fail("The game closed right away (code " + std::to_string(code) + "). Its log is in " +
                        platform::to_utf8(plan.log) + ".\n\n" + tail_of_log(plan.log, 4));
        }
        g_app.launcher->import_game_controls();
        if (seconds >= 5) g_app.launcher->record_session(seconds);
        Json e;
        e["type"] = "exited";
        e["code"] = code;
        e["seconds"] = static_cast<std::int64_t>(seconds);
        g_app.emit(e);
        g_app.emit_state();
        g_app.busy = false;
    });
}

#if defined(_WIN32)
// A window-subsystem program has no console of its own: borrow the one it was started from.
void attach_parent_console() {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
}
#endif

} // namespace

#if defined(_WIN32)
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    // Paint the window in the launcher's ground colour from the first frame (no white flash).
    SetEnvironmentVariableW(L"WEBVIEW2_DEFAULT_BACKGROUND_COLOR", L"FF0B0C10");
    const bool debug = GetEnvironmentVariableW(L"MHF_LAUNCHER_DEBUG", nullptr, 0) > 0;
    {
        // WinMain leaves the CRT's __wargv unset, so read the wide command line directly.
        int wargc = 0;
        LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        if (wargv != nullptr) {
            std::vector<std::string> args;
            for (int i = 0; i < wargc; ++i) args.push_back(platform::to_utf8(fs::path(wargv[i])));
            LocalFree(wargv);
            if (args.size() > 1 && (args[1] == "--install" || args[1] == "--update")) {
                attach_parent_console();
                return mhf::launcher::cli::run(args);
            }
        }
    }
#else
int main(int argc, char **argv) {
    const bool debug = std::getenv("MHF_LAUNCHER_DEBUG") != nullptr;
    if (argc > 1 && mhf::launcher::cli::handles(argv[1])) return mhf::launcher::cli::run(std::vector<std::string>(argv, argv + argc));
#endif
    g_app.launcher = std::make_unique<Launcher>(platform::install_dir());
    g_app.view = webview_create(debug ? 1 : 0, nullptr);
    if (g_app.view == nullptr) {
#if defined(_WIN32)
        platform::show_error("MHForever",
                             "The launcher needs the Microsoft Edge WebView2 Runtime, which is part of Windows 11 and "
                             "most Windows 10 installations.\n\nInstall it from "
                             "https://developer.microsoft.com/microsoft-edge/webview2/ and start the launcher again.");
#else
        platform::show_error("MHForever", "The launcher needs WebKitGTK (libwebkit2gtk-4.1).");
#endif
        return 1;
    }
    webview_set_title(g_app.view, "MHForever");
    webview_set_size(g_app.view, 960, 640, WEBVIEW_HINT_MIN);
    webview_set_size(g_app.view, 1280, 800, WEBVIEW_HINT_NONE);
    platform::style_window(native_window());

    bind("mhf_getState", on_get_state);
    bind("mhf_setSettings", on_set_settings);
    bind("mhf_setGameArt", on_set_game_art);
    bind("mhf_getGameArt", on_get_game_art);
    bind("mhf_fetchGameArt", on_fetch_game_art);
    bind("mhf_setPseudonym", on_set_pseudonym);
    bind("mhf_addGame", on_add_game);
    bind("mhf_removeGame", on_remove_game);
    bind("mhf_pickExecutable", on_pick_executable);
    bind("mhf_savesFolder", on_saves_folder);
    bind("mhf_texturePack", on_texture_pack);
    bind("mhf_updateInfo", on_update_info);
    bind("mhf_installUpdate", on_install_update);
    bind("mhf_scanSaves", on_scan_saves);
    bind("mhf_importSaves", on_import_saves);
    bind("mhf_selectGame", on_select_game);
    bind("mhf_play", on_play);
    bind("mhf_copyText", on_copy_text);
    bind("mhf_textFont", on_text_font);
    bind("mhf_fdxData", on_fdx_data);
    bind("mhf_exportIdentity", on_export_identity);
    bind("mhf_setFriends", on_set_friends);
    bind("mhf_setGameFriends", on_set_game_friends);
    bind("mhf_probeServer", on_probe_server);
    bind("mhf_getWiki", on_get_wiki);
    bind("mhf_rebuildWiki", on_rebuild_wiki);

    update::remove_old(platform::install_dir()); // what the last update replaced, now that it is not running
    if (g_app.launcher->state()["settings"]["checkUpdates"].as_bool()) check_for_update();
    webview_set_html(g_app.view, std::string(reinterpret_cast<const char *>(kUiHtml), kUiHtmlSize).c_str());
    webview_run(g_app.view);
    g_app.shutting_down = true;
    {
        std::thread art;
        {
            std::lock_guard lock(g_art_thread_mutex);
            art = std::move(g_art_thread);
        }
        if (art.joinable()) art.join();
    }
    if (g_app.worker.joinable()) g_app.worker.detach(); // a running game keeps going after the launcher closes
    if (g_wiki_worker.joinable()) g_wiki_worker.detach(); // an extraction under way finishes on its own
    webview_destroy(g_app.view);
    return 0;
}
