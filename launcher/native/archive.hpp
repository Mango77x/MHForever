#pragma once

// Reads the archives mods come in. Only what a mod needs: every file of the archive, into a folder.

#include <filesystem>
#include <string>

namespace mhf::launcher::archive {

// Whether the file is an archive by its first bytes, whichever its name.
enum class Kind { none, zip, rar, seven_zip };
[[nodiscard]] Kind kind_of(const std::filesystem::path &file);

// Writes the archive's files under `folder`, which exists and is empty. Returns what went wrong, for the player to read;
// empty when everything was written. Files that would land outside the folder are refused.
[[nodiscard]] std::string extract(const std::filesystem::path &file, const std::filesystem::path &folder);

} // namespace mhf::launcher::archive
