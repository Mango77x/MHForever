#include "updater.hpp"

#include "hash.hpp"
#include "legacy_update_cleanup.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <cerrno>
#include <cstdio>
#endif

namespace mhf::launcher::update {

namespace fs = std::filesystem;

namespace {

constexpr char kBackupDir[] = ".mhforever-update-backup";
constexpr char kComplete[] = "complete";

// "v0.6.3-beta" -> {0, 6, 3}
std::vector<int> parts(std::string_view version) {
    if (!version.empty() && (version.front() == 'v' || version.front() == 'V')) version.remove_prefix(1);
    version = version.substr(0, version.find_first_of("-+ "));
    std::vector<int> out;
    int value = 0;
    bool digits = false;
    for (const char c : version) {
        if (c >= '0' && c <= '9') {
            value = value * 10 + (c - '0');
            digits = true;
        } else if (c == '.') {
            out.push_back(digits ? value : 0);
            value = 0;
            digits = false;
        } else {
            break;
        }
    }
    out.push_back(digits ? value : 0);
    return out;
}

bool ends_with(std::string_view text, std::string_view end) {
    return text.size() >= end.size() && text.substr(text.size() - end.size()) == end;
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The system's curl or tar: both ship with Windows 10 and 11 (System32) and with every Linux desktop.
std::optional<fs::path> tool(const char *name) {
    std::error_code ec;
#if defined(_WIN32)
    const char *root = std::getenv("SystemRoot");
    const fs::path candidate = fs::path(root != nullptr ? root : "C:\\Windows") / "System32" / (std::string(name) + ".exe");
    if (fs::is_regular_file(candidate, ec)) return candidate;
#else
    for (const char *dir : {"/usr/bin", "/bin", "/usr/local/bin"}) {
        const fs::path candidate = fs::path(dir) / name;
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
#endif
    return std::nullopt;
}

std::string read_text(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}

// Runs a tool to its end. Returns an error message (with what the tool said), empty on success.
std::string run(const fs::path &program, const std::vector<std::string> &args, const fs::path &work,
                const std::function<void()> &while_running, int *exit_code = nullptr) {
    std::error_code ec;
    fs::create_directories(work, ec);
    const fs::path log = work / (platform::to_utf8(program.stem()) + ".log");
    std::string error;
#if defined(_WIN32)
    const std::vector<std::pair<std::string, std::string>> env;
#else
    // Steam preloads its overlay into everything started under it. curl and tar cannot load it, and say so in their log.
    const std::vector<std::pair<std::string, std::string>> env = {{"LD_PRELOAD", ""}};
#endif
    auto process = platform::Process::start(program, args, work, log, error, env);
    if (!process) return error;
    std::optional<int> code;
    while (!(code = process->poll())) {
        if (while_running) while_running();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    if (exit_code != nullptr) *exit_code = *code;
    if (*code == 0) return {};
    const std::string said = read_text(log);
    return platform::to_utf8(program.stem()) + " failed (" + std::to_string(*code) + ")" + (said.empty() ? "" : ": " + said);
}

} // namespace

std::string archive_suffix() {
#if defined(_WIN32)
    return "windows-x64.zip";
#elif defined(__APPLE__)
    return "macos-arm64.zip";
#else
    return "linux-x64.tar.gz";
#endif
}

bool newer(std::string_view candidate, std::string_view current) {
    std::vector<int> a = parts(candidate), b = parts(current);
    const std::size_t n = std::max(a.size(), b.size());
    a.resize(n, 0);
    b.resize(n, 0);
    return a > b;
}

std::optional<Release> pick(const Json &release, std::string_view suffix) {
    Release r;
    r.version = release["tag_name"].as_string();
    if (!r.version.empty() && (r.version.front() == 'v' || r.version.front() == 'V')) r.version.erase(0, 1);
    r.page = release["html_url"].as_string();
    if (r.version.empty() || !release["assets"].is_array()) return std::nullopt;
    for (const Json &asset : release["assets"].as_array()) {
        const std::string name = asset["name"].as_string();
        if (!ends_with(name, suffix)) continue;
        const std::string digest = lower(asset["digest"].as_string());
        if (digest.rfind("sha256:", 0) != 0 || digest.size() != 7 + 64) return std::nullopt;
        r.archive = name;
        r.archive_url = asset["browser_download_url"].as_string();
        r.archive_size = static_cast<std::uint64_t>(asset["size"].as_number());
        r.sha256 = digest.substr(7);
        const bool local = std::getenv("MHF_UPDATE_URL") != nullptr &&
                           (r.archive_url.rfind("file://", 0) == 0 || r.archive_url.rfind("http://127.0.0.1:", 0) == 0); // tests
        if (r.archive_url.rfind("https://", 0) != 0 && !local) return std::nullopt;
        return r;
    }
    return std::nullopt;
}

std::string sha256_of(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    Sha256 sha;
    std::vector<char> buffer(1 << 20);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (in.gcount() > 0) sha.update(buffer.data(), static_cast<std::size_t>(in.gcount()));
    }
    const auto digest = sha.finish();
    return to_hex(digest.data(), digest.size());
}

std::string install(const fs::path &unpacked, const fs::path &install) {
    std::error_code ec;
    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(unpacked, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto status = it->symlink_status(ec);
        if (ec) break;
        if (fs::is_directory(status)) continue;
        const fs::path relative = it->path().lexically_relative(unpacked);
        if (!fs::is_regular_file(status)) return "Unsupported update entry: " + platform::to_utf8(relative);
        files.push_back(relative);
    }
    if (ec) return "Cannot read the unpacked update: " + ec.message();
    if (files.empty()) return "The update archive is empty.";
    // Reserve a directory on the same volume so a running Windows executable can be renamed.
    // An unmarked directory may contain the only copy of files from an interrupted update.
    const fs::path backup = install / kBackupDir;
    for (const fs::path &relative : files) {
        if (lower(platform::to_utf8(*relative.begin())) == kBackupDir) {
            return "The update archive contains the reserved backup directory.";
        }
    }
    fs::create_directories(install, ec);
    if (ec) return "Cannot open the installation directory: " + ec.message();
    if (!fs::create_directory(backup, ec)) {
        return "Cannot reserve the update backup directory " + platform::to_utf8(backup) +
               (ec ? ": " + ec.message() : ". A previous or active update still has backups there.");
    }

    struct Done {
        fs::path relative;
        bool had_old;
    };
    std::vector<Done> done;
    std::vector<fs::path> created_dirs;
    const auto undo = [&](std::string error) {
        bool restored = true;
        for (auto it = done.rbegin(); it != done.rend(); ++it) {
            const fs::path target = install / it->relative;
            std::error_code e;
            fs::remove(target, e);
            if (!e && it->had_old) fs::rename(backup / "files" / it->relative, target, e);
            if (e) restored = false;
        }
        for (auto it = created_dirs.rbegin(); it != created_dirs.rend(); ++it) {
            std::error_code e;
            fs::remove(*it, e); // removes only an empty directory
            if (e) restored = false;
        }
        if (restored) {
            std::error_code e;
            fs::remove_all(backup, e);
            if (!e) return error;
        }
        return error + " Automatic rollback or cleanup was incomplete. Check " + platform::to_utf8(backup) + ".";
    };

    std::sort(files.begin(), files.end());
    for (const fs::path &relative : files) {
        const fs::path target = install / relative;
        const fs::path old = backup / "files" / relative;
        fs::path parent = install;
        for (const auto &part : relative.parent_path()) {
            parent /= part;
            if (fs::create_directory(parent, ec)) {
                created_dirs.push_back(parent);
            } else if (!ec && !fs::is_directory(fs::symlink_status(parent, ec))) {
                return undo("Update destination is not a directory: " + platform::to_utf8(parent));
            }
            if (ec) return undo("Cannot write in " + platform::to_utf8(parent) + ": " + ec.message());
        }
        const fs::file_status status = fs::symlink_status(target, ec);
        if (ec && status.type() != fs::file_type::not_found) {
            return undo("Cannot check " + platform::to_utf8(relative) + ": " + ec.message());
        }
        const bool exists = fs::exists(status);
        if (exists) {
            if (!fs::is_regular_file(status)) {
                return undo("Cannot replace " + platform::to_utf8(relative) + ": not a regular file.");
            }
            fs::create_directories(old.parent_path(), ec);
            if (!ec) fs::rename(target, old, ec);
            if (ec) return undo("Cannot replace " + platform::to_utf8(relative) + ": " + ec.message());
        }
        done.push_back({relative, exists});
        fs::copy_file(unpacked / relative, target, fs::copy_options::none, ec);
        if (ec) return undo("Cannot write " + platform::to_utf8(relative) + ": " + ec.message());
    }
    fs::create_directory(backup / kComplete, ec);
    if (ec) return undo("Cannot mark the update backup as complete: " + ec.message());
    return {};
}

void remove_old(const fs::path &install) {
    if (const auto bundle = app_bundle(install)) {
        std::error_code e;
        const fs::path replaced = replaced_bundle(*bundle);
        if (fs::is_directory(fs::symlink_status(replaced, e))) fs::remove_all(replaced, e);
        fs::remove_all(bundle->parent_path() / ".MHForever-update", e); // an update that stopped half way
    }
    const fs::path backup = install / kBackupDir;
    const fs::path complete = backup / kComplete;
    std::error_code ec;
    const auto status = fs::symlink_status(backup, ec);
    if (status.type() == fs::file_type::not_found) {
        detail::remove_legacy_backups(install);
        detail::tidy_layout(install);
        return;
    }
    if (ec || !fs::is_directory(status) ||
        !fs::is_directory(fs::symlink_status(complete, ec))) return;
    // Claim cleanup by removing the marker. A concurrent launcher must leave the directory alone.
    if (!fs::remove(complete, ec)) return;
    // The replaced release's file list, kept with its files: what it shipped and this one no longer does goes too.
    std::vector<fs::path> previous;
    detail::read_manifest(backup / "files" / platform::kAppDir / detail::kReleaseFiles, previous);
    fs::remove_all(backup / "files", ec);
    if (!ec && fs::remove(backup, ec)) {
        detail::remove_legacy_backups(install);
        detail::tidy_layout(install, previous);
        return;
    }
    // For example, a previous launcher may still have one of the Windows files open.
    fs::create_directory(complete, ec);
}

using Progress = std::function<void(double)>;

// Downloads a small file in one go: the release's description.
static std::string download(const std::string &url, const fs::path &to, const char *timeout_seconds, const fs::path &work) {
    const auto curl = tool("curl");
    if (!curl) return "curl was not found on this system.";
    std::error_code ec;
    fs::remove(to, ec);
    // -q must be first. A user's curl configuration must not change the launcher's download or retry behavior.
    const std::vector<std::string> args = {"-q", "--fail", "--location", "--silent", "--show-error", "--retry", "2",
                                           "--retry-max-time", "60", "--connect-timeout", "10",
                                           "--max-time", timeout_seconds, "--speed-limit", "1", "--speed-time", "30",
                                           "--user-agent", "MHForever-launcher", "--output", platform::to_utf8(to), "--", url};
    std::string error = run(*curl, args, work, {});
    // The curl of macOS ends with 0 after an HTTP error such as 404 when --retry is given: no file is an error too.
    if (error.empty() && !fs::exists(to, ec)) {
        const std::string said = read_text(work / (platform::to_utf8(curl->stem()) + ".log"));
        error = "curl failed" + (said.empty() ? std::string(".") : ": " + said);
    }
    if (!error.empty()) fs::remove(to, ec);
    return error;
}

// curl's exit codes for a connection that failed, broke or stalled (28), and for an HTTP error (22): another attempt may
// do better. Not among them: a full disk (23), say.
static bool worth_another_try(int curl_code) {
    for (const int code : {5, 6, 7, 16, 18, 22, 28, 35, 52, 55, 56, 92}) {
        if (curl_code == code) return true;
    }
    return false;
}

// Downloads the release's archive, hundreds of megabytes: a connection that breaks or stalls is made again and goes on
// from where the last one stopped, however often that happens. Only several in a row that bring nothing end it, and what
// is there then stays for the next "Retry update".
static std::string download_archive(const std::string &url, const fs::path &to, std::uint64_t expected_size,
                                    const Progress &progress, const fs::path &work) {
    constexpr int kFruitlessAttempts = 5;
    const auto curl = tool("curl");
    if (!curl) return "curl was not found on this system.";
    const auto have = [&]() -> std::uint64_t {
        std::error_code e;
        const auto size = fs::file_size(to, e);
        return e ? 0 : size;
    };
    std::error_code ec;
    if (have() > expected_size) fs::remove(to, ec);
    std::string error;
    for (int fruitless = 0; have() != expected_size;) {
        const std::uint64_t before = have();
        // No total time limit: a slow download that goes on is fine.
        const std::vector<std::string> args = {"-q", "--fail", "--location", "--silent", "--show-error", "--connect-timeout", "10",
                                               "--speed-limit", "1024", "--speed-time", "15", "--continue-at", std::to_string(before),
                                               "--user-agent", "MHForever-launcher", "--output", platform::to_utf8(to), "--", url};
        int code = 0;
        error = run(*curl, args, work, [&] {
            if (progress) progress(std::min(1.0, static_cast<double>(have()) / static_cast<double>(expected_size)));
        }, &code);
        const std::uint64_t now = have();
        if (now == expected_size) break;
        if (error.empty() || now > expected_size) {
            fs::remove(to, ec);
            return "The downloaded file size does not match the release.";
        }
        if (code == 33) { // the server cannot go on in the middle of a file
            fs::remove(to, ec);
        } else if (!worth_another_try(code)) {
            return error;
        }
        fruitless = now > before ? 0 : fruitless + 1;
        if (fruitless >= kFruitlessAttempts) {
            return "The connection was lost. Try again: the download goes on from where it stopped. (" + error + ")";
        }
        std::this_thread::sleep_for(std::chrono::seconds(fruitless + 1));
    }
    return {};
}

std::optional<fs::path> app_bundle(const fs::path &install) {
    const fs::path dir = install.filename().empty() ? install.parent_path() : install; // "…/MacOS/" too
    const fs::path contents = dir.parent_path(), bundle = contents.parent_path();
    if (dir.filename() != "MacOS" || contents.filename() != "Contents" || bundle.extension() != ".app") return std::nullopt;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(bundle, ec))) return std::nullopt;
    return bundle;
}

fs::path replaced_bundle(const fs::path &bundle) {
    return bundle.parent_path() / ("." + platform::to_utf8(bundle.stem()) + "-old.app");
}

std::string replace_bundle(const fs::path &incoming, const fs::path &bundle) {
    std::error_code ec;
    const fs::path replaced = replaced_bundle(bundle);
    fs::remove_all(replaced, ec); // an earlier update's, already cleaned at a start normally
    if (ec) return "Cannot remove " + platform::to_utf8(replaced) + ": " + ec.message();
#if defined(__APPLE__)
    // APFS swaps both names at once: no moment without an MHForever.app, even if the launcher stops half way.
    if (renamex_np(incoming.c_str(), bundle.c_str(), RENAME_SWAP) == 0) {
        fs::rename(incoming, replaced, ec); // now the old bundle
        return {};                          // a failed rename only leaves the old bundle under the update's name
    }
    if (errno != ENOTSUP && errno != EINVAL && errno != EXDEV) {
        return std::string("Cannot replace ") + platform::to_utf8(bundle) + ": " + std::strerror(errno);
    }
#endif
    fs::rename(bundle, replaced, ec);
    if (ec) return "Cannot move " + platform::to_utf8(bundle) + " aside: " + ec.message();
    fs::rename(incoming, bundle, ec);
    if (ec) {
        std::error_code back;
        fs::rename(replaced, bundle, back);
        return "Cannot put the new version in place: " + ec.message() +
               (back ? " The previous version is at " + platform::to_utf8(replaced) + "." : "");
    }
    return {};
}

// Where the new bundle is unpacked: beside the running one, so on the same volume.
static fs::path bundle_staging(const fs::path &bundle) { return bundle.parent_path() / ".MHForever-update"; }

std::string bundle_place_error(const fs::path &bundle) {
    const fs::path staging = bundle_staging(bundle);
    std::error_code ec, ignored;
    fs::remove_all(staging, ignored); // an update that stopped half way
    fs::create_directory(staging, ec);
    if (!ec) {
        fs::remove(staging, ignored);
        return {};
    }
    if (ec == std::errc::read_only_file_system) {
        return "MHForever is running from a place that cannot be changed, such as a disk image or the temporary one macOS "
               "uses for an application opened from Downloads. Quit MHForever, move it to the Applications folder in "
               "Finder and open it from there to update.";
    }
    return "Cannot write in " + platform::to_utf8(bundle.parent_path()) + ": " + ec.message() + ".";
}

#if defined(__APPLE__)
namespace {

// The update as a whole MHForever.app: unpacked beside the running one (same volume, so the swap is one rename), its
// launcher and signature checked, then swapped in. Nothing is changed unless all of that works.
std::string apply_bundle(const fs::path &archive, const fs::path &bundle, const fs::path &work) {
    const auto ditto = tool("ditto");
    const auto codesign = tool("codesign");
    if (!ditto || !codesign) return "ditto or codesign was not found on this system.";
    std::error_code ec;
    const fs::path staging = bundle_staging(bundle);
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    if (ec) return "Cannot write in " + platform::to_utf8(bundle.parent_path()) + ": " + ec.message() + ".";
    const auto give_up = [&](std::string error) {
        std::error_code e;
        fs::remove_all(staging, e);
        return error;
    };
    // ditto keeps what a bundle needs (permissions, links, extended attributes and so its signature).
    if (std::string error = run(*ditto, {"-x", "-k", platform::to_utf8(archive), platform::to_utf8(staging)}, work, {});
        !error.empty()) {
        return give_up("The update could not be unpacked. " + error);
    }
    // MHForever.app at the top of the archive, or inside its one folder (MHForever-<version>/).
    std::vector<fs::path> apps;
    const auto look = [&](const fs::path &dir) {
        for (const auto &entry : fs::directory_iterator(dir, ec)) {
            if (entry.path().extension() == ".app" && fs::is_directory(entry.symlink_status(ec))) apps.push_back(entry.path());
        }
    };
    look(staging);
    if (apps.empty()) {
        std::vector<fs::path> dirs;
        for (const auto &entry : fs::directory_iterator(staging, ec)) {
            if (fs::is_directory(entry.symlink_status(ec))) dirs.push_back(entry.path());
        }
        if (dirs.size() == 1) look(dirs.front());
    }
    if (apps.size() != 1) return give_up("The update archive does not hold one application.");
    const fs::path incoming = apps.front();
    if (!fs::is_regular_file(incoming / "Contents" / "MacOS" / "MHForever", ec) ||
        !fs::is_regular_file(incoming / "Contents" / "Info.plist", ec)) {
        return give_up("The update archive does not hold MHForever.");
    }
    if (std::string error = run(*codesign, {"--verify", "--deep", "--strict", platform::to_utf8(incoming)}, work, {});
        !error.empty()) {
        return give_up("The new version's signature is not valid. " + error);
    }
    if (std::string error = replace_bundle(incoming, bundle); !error.empty()) return give_up(error);
    fs::remove_all(staging, ec);
    return {};
}

} // namespace
#endif

std::string unpack(const fs::path &archive, const fs::path &into, const fs::path &work) {
    const auto tar = tool("tar");
    if (!tar) return "tar was not found on this system.";
    std::error_code ec;
    fs::remove_all(into, ec);
    fs::create_directories(into, ec);
    if (ec) return "Cannot create " + platform::to_utf8(into) + ": " + ec.message();
    return run(*tar, {"-xf", platform::to_utf8(archive), "-C", platform::to_utf8(into)}, work, {});
}

std::string latest_release_url() {
    const char *test = std::getenv("MHF_UPDATE_URL");
    return test != nullptr && *test != '\0' ? std::string(test) : std::string(kLatestRelease);
}

std::optional<Release> check(const fs::path &work, std::string_view current, std::string &error) {
    const fs::path json = work / "latest.json";
    error = download(latest_release_url(), json, "20", work);
    if (!error.empty()) return std::nullopt;
    const auto parsed = Json::parse(read_text(json));
    if (!parsed) {
        error = "GitHub's answer could not be read.";
        return std::nullopt;
    }
    auto release = pick(*parsed, archive_suffix());
    if (!release || !newer(release->version, current)) return std::nullopt;
    return release;
}

std::string apply(const Release &release, const fs::path &work, const fs::path &install, const Phase &phase) {
    const fs::path archive = work / release.archive, unpacked = work / "unpacked";
    std::error_code ec;
#if defined(__APPLE__)
    if (const auto bundle = app_bundle(install)) {
        if (std::string error = bundle_place_error(*bundle); !error.empty()) return error + " Nothing was changed.";
    }
#endif
    phase("downloading", 0.0);
    // What an unfinished download of another version left.
    std::vector<fs::path> stale;
    for (const auto &entry : fs::directory_iterator(work, ec)) {
        if (entry.path() != archive && ends_with(platform::to_utf8(entry.path().filename()), archive_suffix())) stale.push_back(entry.path());
    }
    for (const fs::path &file : stale) fs::remove(file, ec);
    if (std::string error = download_archive(release.archive_url, archive, release.archive_size,
                                             [&](double f) { phase("downloading", f); }, work);
        !error.empty()) {
        return "The download failed. " + error;
    }
    phase("verifying", 1.0);
    if (sha256_of(archive) != release.sha256) {
        fs::remove(archive, ec);
        return "The download does not match the release (its SHA-256 differs). Nothing was changed.";
    }
    phase("installing", 1.0);
#if defined(__APPLE__)
    if (const auto bundle = app_bundle(install)) {
        std::string error = apply_bundle(archive, *bundle, work);
        fs::remove(archive, ec);
        return error.empty() ? error : error + " Nothing was changed. The new version can be downloaded from its release page.";
    }
    // Outside an application (a folder of loose programs): its files are replaced, as on Linux.
#endif
    if (std::string error = unpack(archive, unpacked, work); !error.empty()) {
        return "The update could not be unpacked. Nothing was changed. " + error;
    }
    // The archive holds one folder, MHForever-<version>.
    fs::path top = unpacked;
    std::vector<fs::path> entries;
    for (const auto &entry : fs::directory_iterator(unpacked, ec)) entries.push_back(entry.path());
    if (entries.size() == 1 && fs::is_directory(entries.front(), ec)) top = entries.front();
    if (std::string error = update::install(top, install); !error.empty()) {
        return error + " The new version can be downloaded from its release page.";
    }
    fs::remove(archive, ec);
    fs::remove_all(unpacked, ec);
    return {};
}

} // namespace mhf::launcher::update
