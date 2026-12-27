#pragma once

// What importing a mod is made of, whatever the game (mods.cpp, mods_title.cpp).

#include "mods.hpp"

#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mhf::launcher::mods {

[[nodiscard]] std::string lower(std::string_view text);

// A file the mod names, whatever the case it was written in. Empty when it is not there or leads out of the folder.
[[nodiscard]] std::filesystem::path file_in(const std::filesystem::path &folder, const std::string &name);

// The patches of a PS2 game's mod (.pnach): next to its mod.ini, or in the folders PCSX2 keeps them in.
[[nodiscard]] std::vector<std::filesystem::path> patches_of(const std::filesystem::path &folder);

// A folder or an archive the player adds: where its files are, and the mods it leaves in the library.
class Incoming {
public:
    // Extracts an archive into the library's work folder. result.error says what went wrong.
    Incoming(const std::filesystem::path &from, const std::filesystem::path &library);
    Incoming(const Incoming &) = delete;
    Incoming &operator=(const Incoming &) = delete;

    std::filesystem::path source; // the folder, or the archive's files
    std::string called;           // its name, without an archive's extension
    bool other_release = false;   // a mod in it is for another release of the game
    Import result;

    // Puts a mod in the library: `fill` copies its files into a folder that takes its place once it is whole. One of the
    // same name is replaced.
    void put(const std::string &id, const std::function<void(const std::filesystem::path &, std::error_code &)> &fill);
    // The folder's name for a mod, another one for each mod of the same archive.
    [[nodiscard]] std::string unused(const std::string &name);
    // Clears the work folder and gives the result: no error when something was added.
    [[nodiscard]] Import finish();

private:
    std::filesystem::path library_, work_;
    std::set<std::string> used_;
};

} // namespace mhf::launcher::mods
