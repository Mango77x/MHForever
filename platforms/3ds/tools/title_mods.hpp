#pragma once

// Mods for the 3DS games, as their authors publish them for the console (Luma's folder for a title) and for the
// emulators: files that take the place of the game's own or join them, another executable, and patches to it. Nothing
// here knows any game: what a mod changes is told by the title's own image. docs/23-mods.md, section 9.

#include "ctr_image.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace mhf::ctr {

// What a mod has for a title; empty when it does not have it.
struct TitleMod {
    std::filesystem::path romfs;    // a folder laid out as the RomFS
    std::filesystem::path code;     // code.bin: a whole executable, decompressed
    std::filesystem::path exheader; // exheader.bin: that executable's header, when it is not the size of the game's
    std::filesystem::path patch;    // code.ips or code.bps
    [[nodiscard]] bool empty() const { return romfs.empty() && code.empty() && patch.empty(); }
};

// Reads the parts of a mod from its folder: romfs, code.ips and the rest, there or in exefs/, whatever their case.
[[nodiscard]] TitleMod find_title_mod(const std::filesystem::path& folder);

// The title an ExHeader is of (the game's own id, also for its update), or 0 when it cannot be read.
[[nodiscard]] std::uint64_t exheader_title(const std::filesystem::path& exheader);

// Why the mod's executable or patch cannot be used with `program`, the image whose executable runs (the game's, or its
// update's), in words for the player. Empty when it can.
[[nodiscard]] std::string title_mod_problem(CtrImage& program, const TitleMod& mod);

// The mods that are on. A later one goes over the earlier ones.
struct TitleMods {
    std::vector<std::filesystem::path> romfs;
    std::filesystem::path code;
    std::filesystem::path exheader;
    std::vector<std::filesystem::path> patches;
};

// The list the launcher gives the runtime: a line for each part, romfs=, code=, exheader= and patch=, with its path.
[[nodiscard]] TitleMods read_title_mods(const std::filesystem::path& list);

// Gives `program` the mods' executable and patches. Throws std::runtime_error with words for the player.
void apply_title_code(CtrImage& program, const TitleMods& mods);

// Applies an IPS (also IPS32) or BPS patch to an executable. `moved`: where an offset of the game's executable is in this
// one, for an IPS patch over a mod's executable. Throws std::runtime_error.
void apply_patch(std::vector<std::uint8_t>& code, const std::vector<std::uint8_t>& patch,
                 const CtrImage::ExHeader& original, const CtrImage::ExHeader& now);

} // namespace mhf::ctr
