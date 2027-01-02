#pragma once

// Operating-system services the launcher needs: paths, file dialogs, clipboard, processes, randomness.
// Windows uses Win32; Linux uses GTK 3 for the dialogs and the clipboard (the same toolkit as WebKitGTK).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace mhf::launcher::platform {

std::filesystem::path executable_dir();

// The release folder holds the launcher (MHForever, MHForever.exe) and its README; everything else is in its app/ folder:
// the game programs and what they load, the fonts, the licences, and the launcher's window (Linux) and MHForever-cli
// (Windows). A development build or `cmake --install` keeps all of it in one folder, without app/.
inline constexpr const char *kAppDir = "app";
// The release folder of a program in `program_dir`: the folder above when that is its app/ folder (the launcher is
// there), else `program_dir` itself. install_dir() is this program's.
std::filesystem::path install_dir_of(const std::filesystem::path &program_dir);
std::filesystem::path install_dir();

// Native file dialogs, modal to `parent` (a native window handle, may be null). `filter_name`/`patterns` like
// "Disc images" / {"*.iso"}. Return nothing when cancelled.
std::optional<std::filesystem::path> open_file(void *parent, const std::string &title, const std::string &filter_name,
                                               const std::vector<std::string> &patterns);
std::optional<std::filesystem::path> save_file(void *parent, const std::string &title, const std::string &default_name);
// Call once the file save_file named is written and closed: on Android it was a stand-in, which now goes to the
// document the player chose. False when it could not.
bool finish_save(const std::filesystem::path &written);
// A folder chooser, modal to `parent`. Nothing when cancelled.
std::optional<std::filesystem::path> open_folder(void *parent, const std::string &title);

bool copy_to_clipboard(void *parent, const std::string &utf8);

void random_bytes(std::uint8_t *out, std::size_t size);
// A secret kept in the launcher's file (the RetroAchievements token): sealed for this user on Windows (DPAPI), so a
// copy of the file elsewhere does not carry it. std::nullopt where there is no such store (the file is the user's own,
// in their profile) or when it fails.
std::optional<std::vector<std::uint8_t>> seal_secret(const std::vector<std::uint8_t> &plain);
std::optional<std::vector<std::uint8_t>> unseal_secret(const std::vector<std::uint8_t> &sealed);

// Opens an https:// address in the system's browser (the one already open, or the default). False when it cannot, and
// on Android, where the page opens links itself (MainActivity).
bool open_in_browser(const std::string &url);

// Window chrome: dark title bar and minimum size (Windows), application icon/name where supported.
void style_window(void *window);
void show_error(const std::string &title, const std::string &message);
#if defined(__APPLE__)
// Runs `work` when macOS ends the application itself (Quit in the Dock, logging out): it then calls exit(), and
// webview_run never returns.
void before_quit(std::function<void()> work);
#endif

// Steam's Game Mode on the Steam Deck (gamescope), which shows one window at a time: the launcher hides while the game
// runs (show_window). Never on Windows.
bool game_mode();
void show_window(void *window, bool shown);

#if defined(__ANDROID__)
// Android: what the app does for the launcher, set by android_bridge.cpp. A game program is a library of the app
// (lib<name>.so), which the app starts in a process of its own; `windowless` runs it without the game's window (the
// wiki extraction). Its stdout and stderr go to `log`, its exit code to `status`.
struct AndroidHooks {
    std::function<std::optional<std::filesystem::path>(const std::string &title, const std::vector<std::string> &patterns)> open_file;
    std::function<std::optional<std::filesystem::path>(const std::string &title)> open_folder;
    std::function<std::optional<std::filesystem::path>(const std::string &title, const std::string &name)> save_file;
    std::function<bool(const std::filesystem::path &written)> finish_save;
    // A folder the player chooses, read without its path (the app cannot open it by path): pick_tree gives its address,
    // list_tree the files in it, all the way down, and copy_document copies one of them to a path (empty when it did,
    // else what went wrong). list_tree and copy_document may be called from any thread, several at once.
    struct Document {
        std::string id, path; // path: inside the folder, with '/'
        std::uint64_t size = 0;
    };
    std::function<std::optional<std::string>(const std::string &title)> pick_tree;
    std::function<std::optional<std::vector<Document>>(const std::string &tree)> list_tree;
    std::function<std::string(const std::string &tree, const std::string &id, const std::filesystem::path &to)> copy_document;
    // A file the app carries in its assets: its size (nothing when there is none), and a copy of it at a path (empty when it
    // was made, else what went wrong), told how much is done, 0 to 1.
    std::function<std::optional<std::uint64_t>(const std::string &asset)> asset_size;
    std::function<std::string(const std::string &asset, const std::filesystem::path &to, const std::function<void(double)> &progress)> copy_asset;
    // Copies a folder into one the player chooses, as `name`. Nothing when none was chosen, else what went wrong (empty).
    std::function<std::optional<std::string>(const std::filesystem::path &folder, const std::string &name)> export_folder;
    std::function<bool(const std::string &utf8)> copy_text;
    // Offers a game's log to the player's other apps, since its folder is the app's own. What went wrong, or empty.
    std::function<std::string(const std::filesystem::path &log, const std::string &version)> share_log;
    std::function<bool(const std::filesystem::path &library, const std::vector<std::string> &args,
                       const std::vector<std::pair<std::string, std::string>> &env, const std::filesystem::path &cwd,
                       const std::filesystem::path &log, const std::filesystem::path &status, bool windowless,
                       std::string &error)>
        start_library;
};
AndroidHooks &android_hooks();
#endif

class Process {
public:
    // Starts `program` with `args` in `cwd`; stdout and stderr go to `log_file`. No console window on Windows.
    // On Android a game program (a library of the app) is started by the app (android_hooks()). `env` is added to the
    // program's environment (a secret that must not be on its command line, which other users can read).

    static std::optional<Process> start(const std::filesystem::path &program, const std::vector<std::string> &args,
                                        const std::filesystem::path &cwd, const std::filesystem::path &log_file,
                                        std::string &error, const std::vector<std::pair<std::string, std::string>> &env = {});
    Process(Process &&other) noexcept;
    Process &operator=(Process &&other) noexcept;
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;
    ~Process();

    // Blocks until the process ends; returns its exit code.
    int wait();
    // Exit code if it has already ended.
    std::optional<int> poll();
    // Stops a running child process (used to abort background curl requests on shutdown).
    void terminate();

private:
    Process() = default;
#if defined(_WIN32)
    void *handle_{};
#else
    int pid_{-1};
#endif
#if defined(__ANDROID__)
    // A library the app started: its exit code arrives in `status_`, and its process is the app's `process_`.
    std::filesystem::path status_;
    std::string process_;
    std::int64_t started_ms_ = 0;
    bool seen_ = false;
    std::optional<int> android_poll();
    int android_pid() const;
#endif
};

std::filesystem::path from_utf8(const std::string &s);
std::string to_utf8(const std::filesystem::path &p);

} // namespace mhf::launcher::platform
