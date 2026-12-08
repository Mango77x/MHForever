#pragma once

// Operating-system services the launcher needs: paths, file dialogs, clipboard, processes, randomness.
// Windows uses Win32; Linux uses GTK 3 for the dialogs and the clipboard (the same toolkit as WebKitGTK).

#include <cstdint>
#include <filesystem>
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
// A folder chooser, modal to `parent`. Nothing when cancelled.
std::optional<std::filesystem::path> open_folder(void *parent, const std::string &title);

bool copy_to_clipboard(void *parent, const std::string &utf8);

void random_bytes(std::uint8_t *out, std::size_t size);

// Window chrome: dark title bar and minimum size (Windows), application icon/name where supported.
void style_window(void *window);
void show_error(const std::string &title, const std::string &message);

// Steam's Game Mode on the Steam Deck (gamescope), which shows one window at a time: the launcher hides while the game
// runs (show_window). Never on Windows.
bool game_mode();
void show_window(void *window, bool shown);

class Process {
public:
    // Starts `program` with `args` in `cwd`; stdout and stderr go to `log_file`. No console window on Windows.
    static std::optional<Process> start(const std::filesystem::path &program, const std::vector<std::string> &args,
                                        const std::filesystem::path &cwd, const std::filesystem::path &log_file,
                                        std::string &error);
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
};

std::filesystem::path from_utf8(const std::string &s);
std::string to_utf8(const std::filesystem::path &p);

} // namespace mhf::launcher::platform
