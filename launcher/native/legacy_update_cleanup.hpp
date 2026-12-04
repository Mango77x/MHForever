#pragma once

#include <exception>
#include <filesystem>
#include <fstream>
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

// Old launchers kept replaced files next to their originals. Migrate once using the packaged file list,
// rather than scanning user files. Missing manifests (e.g. development builds) disable migration.
inline void remove_legacy_backups(const fs::path &install) {
    fs::file_status status;
    if (!read_status(install, status) || !fs::is_directory(status)) return;
    const fs::path marker = install / kLegacyComplete;
    if (!read_status(marker, status) || status.type() != fs::file_type::not_found) return;
    const fs::path manifest = install / kReleaseFiles;
    if (!read_status(manifest, status) || !fs::is_regular_file(status)) return;
    std::ifstream in(manifest, std::ios::binary);
    std::string name;
    if (!std::getline(in, name) || name != "MHForever release files v1") return;
    std::vector<fs::path> files;
    while (std::getline(in, name)) {
        fs::path relative;
        if (!release_path(name, relative)) return; // validate the entire manifest before removing anything
        files.push_back(relative);
    }
    if (!in.eof() || files.empty()) return;

    bool complete = true;
    for (const auto &relative : files) {
        fs::path parent = install;
        bool usable = true;
        for (const auto &part : relative.parent_path()) {
            parent /= part;
            if (!read_status(parent, status)) { complete = false; usable = false; break; }
            if (!fs::is_directory(status)) { usable = false; break; } // never follow a linked directory
        }
        if (!usable) continue;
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

} // namespace mhf::launcher::update::detail
