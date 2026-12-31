#pragma once

// Mods (docs/23-mods.md): what the player's mods hold. The 3DS games' are read as their authors publish them for the
// console, whatever the game (Numbering::title, mods_title.cpp); the rest here is the PSP games', which say which files of
// the game's DATA.BIN they take the place of. The game reads those files from the mod's folder (platforms/psp/tools/modded_archive.hpp); its disc
// image never changes. Mods come as their authors publish them, a folder with a mod.ini (the format of P3rd ML Mod
// Manager), or as files named by their number in DATA.BIN.

#include "mod_options.hpp"
#include "title_mods.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::launcher::mods {

// How a game's mods number its files. DATA.BIN differs between releases.
enum class Numbering {
    none,           // the game takes no mods
    portable3,      // hexadecimal
    portable3_hd,   // hexadecimal, moved on from the original's
    unite_japan,    // decimal; Portable 2nd G and FUComplete, which mods are written for
    unite_west,     // decimal, moved on: Freedom Unite in Europe and North America
    plain,          // decimal, as the mod says: Freedom and Freedom 2
    title,          // by their paths: any 3DS game
    disc,           // by their paths on the disc and their numbers in its archives: any PS2 game
};
// A PSP game's.
[[nodiscard]] Numbering numbering_of(std::string_view game, std::string_view disc_id);

// Something of the game's an equipment mod can take the place of.
struct Choice {
    std::string name;
    std::string key;                  // its files, "1537" or "613,238,113,363,488": what the settings keep
    std::vector<std::uint32_t> files; // one for each piece; 0: the set has none
    std::vector<std::uint32_t> sound; // a weapon's sound header and bank, when they are known
};

struct Mod {
    std::string id; // its folder's name
    std::filesystem::path folder;
    std::string name, author, description;
    std::string kind;    // what it is, for the player: "Great Sword", "Armor set", "Files"
    std::string problem; // why it cannot be used; empty when it can
    std::string note;    // what of it is left out ("Its custom animations are not used.")
    std::filesystem::path preview;
    // Files it replaces whatever the player says, by their number in this release's DATA.BIN.
    std::map<std::uint32_t, std::filesystem::path> files;
    // Changes to the game's code (platforms/psp/tools/code_mod.hpp): to its executable, and to code it loads later, by the
    // number of the file that is in. Mods of a lower priority go first, so that the others have the last word.
    std::vector<std::filesystem::path> code;
    std::vector<std::pair<std::uint32_t, std::filesystem::path>> code_of_file;
    int priority = 3; // the format's own
    std::vector<mhfu::ModOption> options; // what the player can change in its code, with the author's values
    // Equipment: the player chooses what it replaces. The type in the mod's format ("GS", "SET"), empty for the rest.
    std::string equipment;
    std::vector<std::filesystem::path> pieces; // in the order of Choice::files; empty: not in the mod
    std::vector<std::filesystem::path> sound;  // header and bank
    // A 3DS game's: its parts, and what only one mod can have, to tell when two do: files of the RomFS by their path, and
    // "*code", the executable.
    ctr::TitleMod title;
    // A PS2 game's: files of the disc by their path (platforms/ps2/tools/modded_disc.hpp), which `replaced` has too.
    std::map<std::string, std::filesystem::path> disc_files;
    std::vector<std::filesystem::path> patches; // and its changes to the game's code (platforms/ps2/tools/pnach.hpp)
    std::vector<std::string> replaced;
};

// Whether a mod's `Version` ("US", "EU;US", "ULUS10391") names this release, as opposed to other ones; std::nullopt when it
// names none. A release with a patch of its own ("ULES00318-FDX") only goes by its whole id.
[[nodiscard]] std::optional<bool> made_for(std::string_view version, std::string_view disc_id);

// Reads a mod's folder. `disc_id` is the copy's: the code of a PSP mod is written for one release.
[[nodiscard]] Mod read_mod(const std::filesystem::path &folder, Numbering numbering, std::string_view disc_id = {});

// What a mod of this type of equipment can replace, in the order of the lists.
[[nodiscard]] std::vector<Choice> choices(Numbering numbering, std::string_view equipment);

// The files a mod replaces with the player's choice (its key), which only equipment needs.
[[nodiscard]] std::map<std::uint32_t, std::filesystem::path> replaced_files(const Mod &mod, Numbering numbering,
                                                                            std::string_view choice);

// Adds the mods in a folder or an archive to `library`, a folder for each. One of the same name is replaced.
struct Import {
    std::vector<std::string> added; // their ids
    std::string error;              // for the player to read; empty when something was added
};
[[nodiscard]] Import import_mods(const std::filesystem::path &from, const std::filesystem::path &library,
                                 Numbering numbering, std::string_view disc_id);

// The same for a 3DS game, by its title id.
[[nodiscard]] Import import_title_mods(const std::filesystem::path &from, const std::filesystem::path &library, std::uint64_t title);

// The same for a PS2 game. `on_disc` says whether the copy has a file, by the path disc_file_name() gives; `program` is what
// patches tell the copy's program by (pnach_crc(); 0: not known).
[[nodiscard]] Import import_disc_mods(const std::filesystem::path &from, const std::filesystem::path &library, std::string_view game,
                                      const std::function<bool(const std::string &)> &on_disc, std::uint32_t program = 0);

// Where a PS2 game keeps most of its files: a mod's file with only a number is one of that archive.
[[nodiscard]] std::string main_archive(std::string_view game);

// Fills in what read_mod() says of a 3DS game's mod from its folder.
void read_title_parts(Mod &mod);

} // namespace mhf::launcher::mods
