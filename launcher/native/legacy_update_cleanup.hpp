#pragma once

#include "platform.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace mhf::launcher::update::detail {

namespace fs = std::filesystem;
inline constexpr char kReleaseFiles[] = ".mhforever-release-files";
inline constexpr char kLegacyComplete[] = ".mhforever-legacy-cleanup-complete";

inline bool read_status(const fs::path &path, fs::file_status &status) {
    std::error_code ec;
    status = fs::symlink_status(path, ec);
    return !ec || status.type() == fs::file_type::not_found;
}

// Only a packaged relative filename is accepted, never a path that escapes the installation.
inline bool release_path(const std::string &name, fs::path &relative) {
    if (name.empty() || name.front() == '/' || name.back() == '/' || name.find("//") != std::string::npos ||
        name.find_first_of("\\:<>\"|?*") != std::string::npos) return false;
    for (const unsigned char c : name) if (c < 32u || c == 127u) return false;
    try {
        relative = fs::path(std::u8string(name.begin(), name.end()));
    } catch (const std::exception &) {
        return false;
    }
    if (relative.has_root_path()) return false;
    for (const auto &part : relative) {
        const auto text = part.u8string();
        if (text.empty() || text == u8"." || text == u8".." || text.back() == u8'.' || text.back() == u8' ') return false;
    }
    return true;
}

// A release's file list (package_release.py writes it): the files it shipped, relative to the release folder. False,
// and nothing in `files`, when it is missing, unreadable or holds a name that is not a plain relative path.
inline bool read_manifest(const fs::path &manifest, std::vector<fs::path> &files) {
    files.clear();
    fs::file_status status;
    if (!read_status(manifest, status) || !fs::is_regular_file(status)) return false;
    std::ifstream in(manifest, std::ios::binary);
    std::string name;
    if (!std::getline(in, name) || name != "MHForever release files v1") return false;
    while (std::getline(in, name)) {
        fs::path relative;
        if (!release_path(name, relative)) { // validate the entire list before anything is removed
            files.clear();
            return false;
        }
        files.push_back(relative);
    }
    if (!in.eof() || files.empty()) {
        files.clear();
        return false;
    }
    return true;
}

// The folder holding the release's file list: app/ since the programs moved there, the release folder before.
inline fs::path manifest_dir(const fs::path &install) {
    fs::file_status status;
    const fs::path app = install / platform::kAppDir;
    if (read_status(app / kReleaseFiles, status) && fs::is_regular_file(status)) return app;
    return install;
}

// True when every folder between `install` and `relative`'s file is a real folder (never a linked one), so removing
// that file cannot reach outside the release. `complete` turns false when a folder cannot be checked.
inline bool plain_parents(const fs::path &install, const fs::path &relative, bool &complete) {
    fs::path parent = install;
    fs::file_status status;
    for (const auto &part : relative.parent_path()) {
        parent /= part;
        if (!read_status(parent, status)) {
            complete = false;
            return false;
        }
        if (!fs::is_directory(status)) return false;
    }
    return true;
}

// Old launchers kept replaced files next to their originals. Migrate once using the packaged file list,
// rather than scanning user files. Missing manifests (e.g. development builds) disable migration.
inline void remove_legacy_backups(const fs::path &install) {
    fs::file_status status;
    if (!read_status(install, status) || !fs::is_directory(status)) return;
    const fs::path list_dir = manifest_dir(install);
    const fs::path marker = list_dir / kLegacyComplete;
    if (!read_status(marker, status) || status.type() != fs::file_type::not_found) return;
    std::vector<fs::path> files;
    if (!read_manifest(list_dir / kReleaseFiles, files)) return;

    bool complete = true;
    for (const auto &relative : files) {
        if (!plain_parents(install, relative, complete)) continue;
        const fs::path target = install / relative;
        if (!read_status(target, status)) { complete = false; continue; }
        if (!fs::is_regular_file(status)) continue;
        const fs::path old = fs::path(target.native() + fs::path(".old").native());
        if (!read_status(old, status)) { complete = false; continue; }
        if (!fs::is_regular_file(status)) continue; // includes symlinks, missing files and directories
        std::error_code ec;
        fs::remove(old, ec);
        if (ec) complete = false; // a locked Windows file can be retried on the next launch
    }
    if (complete) {
        std::error_code ec;
        fs::create_directory(marker, ec);
    }
}

// The release folder used to hold every program beside the launcher; now they are in app/ and only the launcher, its
// README and (Linux) MHForever-cli stay there. An update copies the new files but deletes none, so after an update from
// an older release the moved files would stay behind. This removes a file of the release folder that
//   - this release ships in app/ (same path under it) but not where the file is: it moved; or
//   - an earlier release shipped and this one does not: the file list an older release left beside the launcher, and
//     `previous` (the list of the release an update just replaced, which the updater kept), name those.
// Only files a release listed are removed, never anything else (saves, launcher.json, a disc image, what the player
// put there), and no file reached through a linked folder. Folders left empty go too. The old game.log moves into app/.
// A file that cannot go now (a game still running on Windows) is tried again at the next start: the earlier list beside
// the launcher stays until everything it names is gone. Without app/'s list (a development build) nothing happens.
inline void tidy_layout(const fs::path &install, const std::vector<fs::path> &previous = {}) {
    std::vector<fs::path> current;
    if (!read_manifest(install / platform::kAppDir / kReleaseFiles, current)) return;
    const std::set<fs::path> shipped(current.begin(), current.end());
    std::set<fs::path> candidates(previous.begin(), previous.end());
    const fs::path old_list = install / kReleaseFiles;
    std::vector<fs::path> listed;
    if (read_manifest(old_list, listed)) candidates.insert(listed.begin(), listed.end());
    for (const auto &relative : current) {
        auto part = relative.begin();
        if (part == relative.end() || *part != platform::kAppDir) continue;
        fs::path moved;
        for (++part; part != relative.end(); ++part) moved /= *part;
        if (!moved.empty()) candidates.insert(moved);
    }

    bool complete = true;
    std::set<fs::path> folders;
    fs::file_status status;
    for (const auto &relative : candidates) {
        if (shipped.count(relative) != 0) continue;
        if (!plain_parents(install, relative, complete)) continue;
        const fs::path target = install / relative;
        if (!read_status(target, status)) { complete = false; continue; }
        if (status.type() == fs::file_type::not_found || !fs::is_regular_file(status)) continue;
        std::error_code ec;
        fs::remove(target, ec);
        if (ec) {
            complete = false;
            continue;
        }
        for (fs::path folder = relative.parent_path(); !folder.empty(); folder = folder.parent_path()) folders.insert(folder);
    }
    // Deepest first, so a folder's emptied subfolders go before it. A folder that still holds something stays.
    std::vector<fs::path> by_depth(folders.begin(), folders.end());
    const auto depth = [](const fs::path &p) { return std::distance(p.begin(), p.end()); };
    std::sort(by_depth.begin(), by_depth.end(), [&](const fs::path &a, const fs::path &b) { return depth(a) > depth(b); });
    for (const auto &folder : by_depth) {
        std::error_code ec;
        const fs::path path = install / folder;
        if (fs::is_directory(fs::symlink_status(path, ec)) && fs::is_empty(path, ec) && !ec) fs::remove(path, ec);
    }

    std::error_code ec;
    const fs::path log = install / "game.log", moved_log = install / platform::kAppDir / "game.log";
    if (read_status(log, status) && fs::is_regular_file(status)) {
        if (fs::exists(fs::symlink_status(moved_log, ec))) fs::remove(log, ec);
        else fs::rename(log, moved_log, ec);
    }
    if (!complete) return;
    fs::remove(old_list, ec);
    const fs::path old_marker = install / kLegacyComplete;
    if (fs::is_directory(fs::symlink_status(old_marker, ec)) && fs::is_empty(old_marker, ec) && !ec) fs::remove(old_marker, ec);
}

} // namespace mhf::launcher::update::detail
