#include "platform.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>

#if defined(__ANDROID__)
#include <chrono>
#include <dirent.h>
#include <thread>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#else
#include <fcntl.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#elif !defined(MHF_NO_GTK)
#include <gtk/gtk.h>
#endif
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#if !defined(__APPLE__)
extern char **environ;
#endif
#endif

#if !defined(_WIN32)
// The application icon, embedded by launcher/embed.cmake from assets/branding/icon-256.png.
extern const unsigned char kAppIconPng[];
extern const std::size_t kAppIconPngSize;
#endif

namespace mhf::launcher::platform {

namespace fs = std::filesystem;

fs::path from_utf8(const std::string &s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
}

std::string to_utf8(const fs::path &p) {
    const std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char *>(u.data()), u.size());
}

fs::path install_dir_of(const fs::path &program_dir) {
#if defined(_WIN32)
    constexpr const char *kLauncher = "MHForever.exe";
#else
    constexpr const char *kLauncher = "MHForever";
#endif
    std::error_code ec;
    if (program_dir.filename() == kAppDir && fs::is_regular_file(program_dir.parent_path() / kLauncher, ec)) {
        return program_dir.parent_path();
    }
    return program_dir;
}

fs::path install_dir() { return install_dir_of(executable_dir()); }

#if defined(_WIN32)

namespace {

std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// Quotes one argument for CreateProcess (the rules of CommandLineToArgvW).
std::wstring quote(const std::wstring &arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
        } else if (c == L'"') {
            out.append(slashes * 2 + 1, L'\\');
            out.push_back(L'"');
            slashes = 0;
            continue;
        } else {
            slashes = 0;
        }
        out.push_back(c);
    }
    out.append(slashes, L'\\');
    out.push_back(L'"');
    return out;
}

std::wstring filter_string(const std::string &name, const std::vector<std::string> &patterns) {
    std::wstring joined;
    for (const auto &p : patterns) {
        if (!joined.empty()) joined += L";";
        joined += widen(p);
    }
    std::wstring f = widen(name) + L" (" + joined + L")";
    f.push_back(L'\0');
    f += joined;
    f.push_back(L'\0');
    f += L"All files (*.*)";
    f.push_back(L'\0');
    f += L"*.*";
    f.push_back(L'\0');
    f.push_back(L'\0');
    return f;
}

} // namespace

fs::path executable_dir() {
    std::wstring buf(MAX_PATH, L'\0');
    while (true) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    return fs::path(buf).parent_path();
}

std::optional<fs::path> open_file(void *parent, const std::string &title, const std::string &filter_name,
                                  const std::vector<std::string> &patterns) {
    wchar_t file[4096] = {};
    const std::wstring filter = filter_string(filter_name, patterns);
    const std::wstring wtitle = widen(title);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = static_cast<HWND>(parent);
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file));
    ofn.lpstrTitle = wtitle.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return std::nullopt;
    return fs::path(file);
}

std::optional<fs::path> open_folder(void *parent, const std::string &title) {
    // The UI thread already runs COM (the web view needs it); this only makes sure.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileOpenDialog *dialog = nullptr;
    std::optional<fs::path> result;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        const std::wstring wtitle = widen(title);
        dialog->SetTitle(wtitle.c_str());
        if (SUCCEEDED(dialog->Show(static_cast<HWND>(parent)))) {
            IShellItem *item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    result = fs::path(path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dialog->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}

std::optional<fs::path> save_file(void *parent, const std::string &title, const std::string &default_name) {
    wchar_t file[4096] = {};
    const std::wstring name = widen(default_name);
    wcsncpy(file, name.c_str(), std::size(file) - 1);
    const std::wstring wtitle = widen(title);
    const wchar_t filter[] = L"Identity backup (*.json)\0*.json\0\0";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = static_cast<HWND>(parent);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file));
    ofn.lpstrTitle = wtitle.c_str();
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return std::nullopt;
    return fs::path(file);
}

bool copy_to_clipboard(void *parent, const std::string &utf8) {
    const std::wstring w = widen(utf8);
    if (!OpenClipboard(static_cast<HWND>(parent))) return false;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (mem != nullptr) {
        auto *dst = static_cast<wchar_t *>(GlobalLock(mem));
        std::memcpy(dst, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
        if (!ok) GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
}

void random_bytes(std::uint8_t *out, std::size_t size) {
    BCryptGenRandom(nullptr, out, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
}

namespace {
std::optional<std::vector<std::uint8_t>> dpapi(const std::vector<std::uint8_t> &in, bool seal) {
    DATA_BLOB from{static_cast<DWORD>(in.size()), const_cast<BYTE *>(in.data())}, to{};
    const BOOL ok = seal ? CryptProtectData(&from, L"MHForever", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &to)
                         : CryptUnprotectData(&from, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &to);
    if (!ok) return std::nullopt;
    std::vector<std::uint8_t> out(to.pbData, to.pbData + to.cbData);
    SecureZeroMemory(to.pbData, to.cbData);
    LocalFree(to.pbData);
    return out;
}
} // namespace

std::optional<std::vector<std::uint8_t>> seal_secret(const std::vector<std::uint8_t> &plain) { return dpapi(plain, true); }
std::optional<std::vector<std::uint8_t>> unseal_secret(const std::vector<std::uint8_t> &sealed) { return dpapi(sealed, false); }

bool open_in_browser(const std::string &url) {
    if (url.rfind("https://", 0) != 0) return false;
    const HINSTANCE r = ShellExecuteW(nullptr, L"open", widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32; // ShellExecute's own success test
}

bool game_mode() { return false; }
void show_window(void *, bool) {}

void style_window(void *window) {
    HWND hwnd = static_cast<HWND>(window);
    if (hwnd == nullptr) return;
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    const COLORREF caption = RGB(0x0b, 0x0c, 0x10);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR (Windows 11) */, &caption, sizeof caption);
    HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    if (icon != nullptr) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
    }
}

void show_error(const std::string &title, const std::string &message) {
    MessageBoxW(nullptr, widen(message).c_str(), widen(title).c_str(), MB_OK | MB_ICONERROR);
}

std::optional<Process> Process::start(const fs::path &program, const std::vector<std::string> &args, const fs::path &cwd,
                                      const fs::path &log_file, std::string &error,
                                      const std::vector<std::pair<std::string, std::string>> &env) {
    // With `env`: this process's environment with those names set (an environment block: NAME=VALUE\0...\0\0).
    std::wstring block;
    if (!env.empty()) {
        std::vector<std::wstring> names;
        for (const auto &[name, value] : env) names.push_back(widen(name) + L"=");
        if (wchar_t *all = GetEnvironmentStringsW()) {
            for (const wchar_t *e = all; *e != L'\0'; e += wcslen(e) + 1) {
                const std::wstring entry = e;
                const bool replaced = std::any_of(names.begin(), names.end(), [&](const std::wstring &n) {
                    return entry.size() >= n.size() && _wcsnicmp(entry.c_str(), n.c_str(), n.size()) == 0;
                });
                if (!replaced) block += entry + L'\0';
            }
            FreeEnvironmentStringsW(all);
        }
        for (const auto &[name, value] : env) block += widen(name) + L"=" + widen(value) + L'\0';
        block += L'\0';
    }
    std::wstring cmd = quote(program.wstring());
    for (const auto &a : args) cmd += L" " + quote(widen(a));
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE log = CreateFileW(log_file.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    if (log != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = log;
        si.hStdError = log;
    }
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, log != INVALID_HANDLE_VALUE,
                                   CREATE_NO_WINDOW | (block.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT),
                                   block.empty() ? nullptr : block.data(), cwd.wstring().c_str(), &si, &pi);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) {
        error = "Windows could not start " + to_utf8(program.filename()) + " (error " + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }
    CloseHandle(pi.hThread);
    Process p;
    p.handle_ = pi.hProcess;
    return p;
}

Process::Process(Process &&other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
Process &Process::operator=(Process &&other) noexcept {
    std::swap(handle_, other.handle_);
    return *this;
}
Process::~Process() {
    if (handle_ != nullptr) CloseHandle(static_cast<HANDLE>(handle_));
}

int Process::wait() {
    WaitForSingleObject(static_cast<HANDLE>(handle_), INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(static_cast<HANDLE>(handle_), &code);
    return static_cast<int>(code);
}

std::optional<int> Process::poll() {
    if (handle_ == nullptr) return -1;
    if (WaitForSingleObject(static_cast<HANDLE>(handle_), 0) != WAIT_OBJECT_0) return std::nullopt;
    DWORD code = 0;
    GetExitCodeProcess(static_cast<HANDLE>(handle_), &code);
    return static_cast<int>(code);
}

void Process::terminate() {
    if (handle_ == nullptr) return;
    TerminateProcess(static_cast<HANDLE>(handle_), 1);
    WaitForSingleObject(static_cast<HANDLE>(handle_), 2000);
}

bool finish_save(const fs::path &) { return true; } // the file was written where the player chose

#else // POSIX

fs::path executable_dir() {
    std::error_code ec;
#if defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return fs::current_path();
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return fs::current_path();
    const fs::path self(path.c_str());
    const fs::path resolved = fs::canonical(self, ec);
    return (ec ? self : resolved).parent_path();
#else
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : self.parent_path();
#endif
}

#if defined(__ANDROID__)
AndroidHooks &android_hooks() {
    static AndroidHooks hooks;
    return hooks;
}

// The app's pickers: what the player picks is a copy, since the app cannot open the original by path (a file in the
// data folder's incoming/, a folder in the app's cache), and a file to save is written first to a stand-in.
std::optional<fs::path> open_file(void *, const std::string &title, const std::string &, const std::vector<std::string> &patterns) {
    return android_hooks().open_file ? android_hooks().open_file(title, patterns) : std::nullopt;
}
std::optional<fs::path> open_folder(void *, const std::string &title) {
    return android_hooks().open_folder ? android_hooks().open_folder(title) : std::nullopt;
}
std::optional<fs::path> save_file(void *, const std::string &title, const std::string &default_name) {
    return android_hooks().save_file ? android_hooks().save_file(title, default_name) : std::nullopt;
}
bool finish_save(const fs::path &written) { return android_hooks().finish_save && android_hooks().finish_save(written); }
bool copy_to_clipboard(void *, const std::string &utf8) {
    return android_hooks().copy_text && android_hooks().copy_text(utf8);
}
#elif defined(__APPLE__) && !defined(MHF_NO_GTK)
// The launcher links the file dialogs and clipboard from platform_mac.mm.
#elif !defined(MHF_NO_GTK)
std::optional<fs::path> open_file(void *parent, const std::string &title, const std::string &filter_name,
                                  const std::vector<std::string> &patterns) {
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new(title.c_str(), parent ? GTK_WINDOW(parent) : nullptr,
                                                               GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", "_Cancel");
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, filter_name.c_str());
    for (const auto &p : patterns) {
        gtk_file_filter_add_pattern(filter, p.c_str());
        std::string upper = p;
        for (auto &c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        gtk_file_filter_add_pattern(filter, upper.c_str());
    }
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);
    std::optional<fs::path> result;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *name = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (name != nullptr) {
            result = fs::path(name);
            g_free(name);
        }
    }
    g_object_unref(dialog);
    return result;
}

std::optional<fs::path> open_folder(void *parent, const std::string &title) {
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new(title.c_str(), parent ? GTK_WINDOW(parent) : nullptr,
                                                               GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Choose", "_Cancel");
    std::optional<fs::path> result;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *name = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (name != nullptr) {
            result = fs::path(name);
            g_free(name);
        }
    }
    g_object_unref(dialog);
    return result;
}

std::optional<fs::path> save_file(void *parent, const std::string &title, const std::string &default_name) {
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new(title.c_str(), parent ? GTK_WINDOW(parent) : nullptr,
                                                               GTK_FILE_CHOOSER_ACTION_SAVE, "_Save", "_Cancel");
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), default_name.c_str());
    std::optional<fs::path> result;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *name = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (name != nullptr) {
            result = fs::path(name);
            g_free(name);
        }
    }
    g_object_unref(dialog);
    return result;
}

bool copy_to_clipboard(void *, const std::string &utf8) {
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(clipboard, utf8.c_str(), static_cast<gint>(utf8.size()));
    gtk_clipboard_store(clipboard);
    return true;
}
#else // MHForever-cli has no window: no dialogs, and the callers already handle "nothing chosen"
std::optional<fs::path> open_file(void *, const std::string &, const std::string &, const std::vector<std::string> &) {
    return std::nullopt;
}
std::optional<fs::path> open_folder(void *, const std::string &) { return std::nullopt; }
std::optional<fs::path> save_file(void *, const std::string &, const std::string &) { return std::nullopt; }
bool copy_to_clipboard(void *, const std::string &) { return false; }
#endif
#if !defined(__ANDROID__)
bool finish_save(const fs::path &) { return true; } // the file was written where the player chose
#endif

std::optional<std::vector<std::uint8_t>> seal_secret(const std::vector<std::uint8_t> &) { return std::nullopt; }
std::optional<std::vector<std::uint8_t>> unseal_secret(const std::vector<std::uint8_t> &) { return std::nullopt; }

namespace {
// The environment of a program the launcher starts: the window's, with what the launcher's first program
// (starter_linux.cpp) changed put back as it came (MHF_RESTORE_ENV lists the names changed, MHF_SYSTEM_<name> holds each
// one's value; absent: it was not set), then `extra`. Built before fork(), because the child of a program with threads
// may not allocate.
std::vector<std::string> child_environment(const std::vector<std::pair<std::string, std::string>> &extra) {
    std::vector<std::string> env_store;
    std::vector<std::string> changed;
    if (const char *list = std::getenv("MHF_RESTORE_ENV")) {
        const std::string names = list;
        for (std::size_t start = 0; start < names.size();) {
            const auto end = std::min(names.find(':', start), names.size());
            if (end > start) changed.push_back(names.substr(start, end - start));
            start = end + 1;
        }
    }
#if defined(__APPLE__)
    char **environment = *_NSGetEnviron();
#else
    char **environment = environ;
#endif
    for (char **e = environment; e != nullptr && *e != nullptr; ++e) {
        const std::string entry = *e;
        const std::string name = entry.substr(0, entry.find('='));
        if (name == "MHF_RESTORE_ENV" || std::find(changed.begin(), changed.end(), name) != changed.end()) continue;
        if (std::any_of(extra.begin(), extra.end(), [&](const auto &v) { return v.first == name; })) continue; // set below
        const std::string saved = "MHF_SYSTEM_";
        if (name.rfind(saved, 0) == 0 &&
            std::find(changed.begin(), changed.end(), name.substr(saved.size())) != changed.end()) {
            env_store.push_back(entry.substr(saved.size()));
        } else {
            env_store.push_back(entry);
        }
    }
    for (const auto &[name, value] : extra) env_store.push_back(name + "=" + value);
    return env_store;
}
} // namespace

#if defined(__ANDROID__)
bool open_in_browser(const std::string &) { return false; } // the page opens links itself (MainActivity)
#else
bool open_in_browser(const std::string &url) {
    if (url.rfind("https://", 0) != 0) return false;
#if defined(__APPLE__)
    std::string opener = "/usr/bin/open";
#else
    // xdg-open (the desktop's default browser) from PATH, with the system's environment: the bundled WebKitGTK's
    // libraries must not reach the browser.
    std::string opener;
    if (const char *path = std::getenv("PATH")) {
        const std::string dirs = path;
        for (std::size_t start = 0; start <= dirs.size() && opener.empty();) {
            const auto end = std::min(dirs.find(':', start), dirs.size());
            const fs::path candidate = fs::path(dirs.substr(start, end - start)) / "xdg-open";
            if (end > start && access(candidate.c_str(), X_OK) == 0) opener = candidate.string();
            start = end + 1;
        }
    }
#endif
    if (opener.empty()) return false;
    std::vector<std::string> env_store = child_environment({});
    std::vector<char *> envp;
    for (auto &e : env_store) envp.push_back(e.data());
    envp.push_back(nullptr);
    std::string arg = url;
    char *argv[] = {opener.data(), arg.data(), nullptr};
    // Two forks: the opener is the grandchild, so it is never left a zombie of the launcher's.
    const pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            execve(argv[0], argv, envp.data());
            _exit(127);
        }
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

void random_bytes(std::uint8_t *out, std::size_t size) {
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (urandom) urandom.read(reinterpret_cast<char *>(out), static_cast<std::streamsize>(size));
    if (urandom && urandom.gcount() == static_cast<std::streamsize>(size)) return;
    std::random_device fallback; // no /dev/urandom (an unusual container): the standard device still works
    for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint8_t>(fallback());
}

bool game_mode() {
    // gamescope gives the programs it runs its Wayland display; its session names itself as the desktop.
    const char *desktop = std::getenv("XDG_CURRENT_DESKTOP");
    return std::getenv("GAMESCOPE_WAYLAND_DISPLAY") != nullptr ||
           (desktop != nullptr && std::strstr(desktop, "gamescope") != nullptr);
}

#if defined(__APPLE__) && !defined(MHF_NO_GTK)
// The launcher's window services are defined in platform_mac.mm.
#elif !defined(MHF_NO_GTK)
void show_window(void *window, bool shown) {
    if (window == nullptr) return;
    if (shown) {
        gtk_widget_show(GTK_WIDGET(window));
        gtk_window_present(GTK_WINDOW(window));
    } else {
        gtk_widget_hide(GTK_WIDGET(window));
    }
}

void style_window(void *window) {
    // The name and icon the desktop shows for the window (WM_CLASS, the task bar, alt-tab).
    g_set_prgname("MHForever");
    g_set_application_name("MHForever");
    if (window == nullptr) return;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
    if (gdk_pixbuf_loader_write(loader, kAppIconPng, static_cast<gsize>(kAppIconPngSize), nullptr)) {
        gdk_pixbuf_loader_close(loader, nullptr);
        if (GdkPixbuf *icon = gdk_pixbuf_loader_get_pixbuf(loader)) gtk_window_set_icon(GTK_WINDOW(window), icon);
    }
    g_object_unref(loader);
}

void show_error(const std::string &title, const std::string &message) {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), message.c_str());
    if (gtk_init_check(nullptr, nullptr)) {
        GtkWidget *d = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s",
                                              message.c_str());
        gtk_window_set_title(GTK_WINDOW(d), title.c_str());
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
    }
}
#else
void style_window(void *) {}
void show_window(void *, bool) {}

void show_error(const std::string &title, const std::string &message) {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), message.c_str());
}
#endif

#if defined(__ANDROID__)
namespace {

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string read_file(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The process of the app named `name` (this app's process name and ":game"), or -1.
int find_process(const std::string &name) {
    DIR *proc = opendir("/proc");
    if (proc == nullptr) return -1;
    int found = -1;
    while (const dirent *e = readdir(proc)) {
        const int pid = std::atoi(e->d_name);
        if (pid <= 0) continue;
        std::string cmdline = read_file(fs::path("/proc") / e->d_name / "cmdline");
        cmdline = cmdline.substr(0, cmdline.find('\0'));
        if (cmdline == name) {
            found = pid;
            break;
        }
    }
    closedir(proc);
    return found;
}

} // namespace

int Process::android_pid() const { return process_.empty() ? -1 : find_process(process_); }

std::optional<int> Process::android_poll() {
    const auto exit_code = [this]() -> std::optional<int> {
        std::error_code ec;
        if (!fs::is_regular_file(status_, ec)) return std::nullopt;
        const std::string text = read_file(status_);
        if (text.empty()) return std::nullopt; // being written
        fs::remove(status_, ec);
        process_.clear();
        return std::atoi(text.c_str());
    };
    if (process_.empty()) return -1;
    if (auto code = exit_code()) return code;
    if (android_pid() > 0) {
        seen_ = true;
        return std::nullopt;
    }
    if (auto code = exit_code()) return code; // it ended between the two looks
    // Gone without an exit code: it crashed, or the system stopped it. One that never appeared did not start.
    if (seen_ || now_ms() - started_ms_ > 20000) {
        process_.clear();
        return 128 + 6;
    }
    return std::nullopt;
}
#endif

std::optional<Process> Process::start(const fs::path &program, const std::vector<std::string> &args, const fs::path &cwd,
                                      const fs::path &log_file, std::string &error,
                                      const std::vector<std::pair<std::string, std::string>> &env) {
#if defined(__ANDROID__)
    if (program.extension() == ".so") {
        if (!android_hooks().start_library) {
            error = "The game cannot be started from here.";
            return std::nullopt;
        }
        // The wiki is read without the game's window.
        const bool windowless = std::find(args.begin(), args.end(), "--extract-wiki") != args.end();
        Process p;
        p.status_ = fs::path(log_file).concat(".status");
        std::error_code ec;
        fs::remove(p.status_, ec);
        std::string self = read_file("/proc/self/cmdline");
        self = self.substr(0, self.find('\0'));
        p.process_ = self + (windowless ? ":tool" : ":game");
        // The one that read the last wiki gives its exit code a moment before it ends (ToolService).
        for (int i = 0; windowless && i < 50 && find_process(p.process_) > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (find_process(p.process_) > 0) {
            error = windowless ? "The wiki is being read already." : "The game is running already.";
            return std::nullopt;
        }
        p.started_ms_ = now_ms();
        if (!android_hooks().start_library(program, args, env, cwd, log_file, p.status_, windowless, error)) return std::nullopt;
        return p;
    }
#endif
    // The child changes to `cwd` before it starts the program, so a relative program must be resolved here.
    std::error_code ec;
    const fs::path absolute = fs::absolute(program, ec);
    std::vector<std::string> argv_store;
    argv_store.push_back((ec ? program : absolute).string());
    argv_store.insert(argv_store.end(), args.begin(), args.end());
    std::vector<char *> argv;
    for (auto &a : argv_store) argv.push_back(a.data());
    argv.push_back(nullptr);

    // The launcher's first program (starter_linux.cpp) may have changed the window's environment (the bundled WebKitGTK's
    // libraries first in LD_LIBRARY_PATH, Steam's runtime out of it): the programs started from here get it back as it
    // came (child_environment).
    std::vector<std::string> env_store = child_environment(env);
    std::vector<char *> envp;
    for (auto &e : env_store) envp.push_back(e.data());
    envp.push_back(nullptr);

    // A pipe tells us why exec failed: the child can only report it through its exit code otherwise.
    int report[2] = {-1, -1};
    if (pipe(report) != 0) {
        error = "Could not start the game process (" + std::string(std::strerror(errno)) + ").";
        return std::nullopt;
    }
    if (fcntl(report[1], F_SETFD, FD_CLOEXEC) != 0) {
        close(report[0]);
        close(report[1]);
        error = "Could not start the game process (" + std::string(std::strerror(errno)) + ").";
        return std::nullopt;
    }
    const pid_t pid = fork();
    if (pid < 0) {
        const int failed = errno;
        close(report[0]);
        close(report[1]);
        error = "Could not start the game process (" + std::string(std::strerror(failed)) + ").";
        return std::nullopt;
    }
    if (pid == 0) {
        close(report[0]);
        const auto report_failure = [&](int code) {
            const ssize_t ignored = write(report[1], &code, sizeof code);
            (void)ignored;
        };
        if (chdir(cwd.c_str()) != 0) {
            report_failure(errno);
            _exit(126);
        }
        const int fd = open(log_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        execve(argv[0], argv.data(), envp.data());
        report_failure(errno);
        _exit(127);
    }
    close(report[1]);
    int child_error = 0;
    ssize_t read_bytes = 0;
    do {
        read_bytes = read(report[0], &child_error, sizeof child_error);
    } while (read_bytes < 0 && errno == EINTR);
    close(report[0]);
    if (read_bytes == static_cast<ssize_t>(sizeof child_error)) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        error = "Could not start " + to_utf8(program.filename()) + " (" + std::string(std::strerror(child_error)) + ").";
        return std::nullopt;
    }
    Process p;
    p.pid_ = pid;
    return p;
}

Process::Process(Process &&other) noexcept : pid_(other.pid_) {
    other.pid_ = -1;
#if defined(__ANDROID__)
    status_ = std::move(other.status_);
    process_ = std::move(other.process_);
    other.process_.clear();
    started_ms_ = other.started_ms_;
    seen_ = other.seen_;
#endif
}
Process &Process::operator=(Process &&other) noexcept {
    std::swap(pid_, other.pid_);
#if defined(__ANDROID__)
    std::swap(status_, other.status_);
    std::swap(process_, other.process_);
    std::swap(started_ms_, other.started_ms_);
    std::swap(seen_, other.seen_);
#endif
    return *this;
}
Process::~Process() = default;

int Process::wait() {
#if defined(__ANDROID__)
    if (!process_.empty()) {
        while (true) {
            if (const auto code = android_poll()) return *code;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
#endif
    int status = 0;
    while (waitpid(pid_, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

std::optional<int> Process::poll() {
#if defined(__ANDROID__)
    if (!process_.empty()) return android_poll();
#endif
    if (pid_ <= 0) return -1;
    int status = 0;
    const pid_t r = waitpid(pid_, &status, WNOHANG);
    if (r == 0) return std::nullopt;
    pid_ = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

void Process::terminate() {
#if defined(__ANDROID__)
    if (!process_.empty()) {
        if (const int pid = android_pid(); pid > 0) kill(pid, SIGKILL);
        process_.clear();
        return;
    }
#endif
    if (pid_ <= 0) return;
    kill(pid_, SIGTERM);
    wait();
    pid_ = -1;
}

#endif

} // namespace mhf::launcher::platform
