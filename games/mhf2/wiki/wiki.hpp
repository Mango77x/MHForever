#pragma once

// Freedom 2's wiki data (docs/28-wiki-mhf2.md): read from the player's own executable and DATA.BIN when the launcher asks
// (mhf2 --extract-wiki), written as the JSON file docs/17-wiki.md describes. Freedom Unite is this game's expansion, so
// its reader (games/mhfu/wiki) reads both: this module gives it Freedom 2's record sizes and text indices. Where the
// tables are comes from the region map ([data] mh_wiki_*). Nothing from the game is in the repository.

#include "../../mhfu/wiki/wiki_extract.hpp"

#include <filesystem>
#include <string>

namespace mhf::mhf2::wiki {

// Bumped whenever the file's layout changes: the launcher extracts again when the file it has is older.
inline constexpr int kSchemaVersion = 3; // 2: monster weaknesses; 3: the key quests

using mhfu::wiki::Input;
using mhfu::wiki::Layout;

// How Freedom 2 lays its tables out.
mhfu::wiki::Format format();

// Reads a disc image and its prepared executable and writes the wiki to `out`, all or nothing. Returns the process's exit
// code.
int extract_file(const std::filesystem::path &iso, const std::filesystem::path &executable, const std::filesystem::path &out,
                 const Layout &layout, const std::string &disc_id, decltype(Input::encode_png) encode_png);

} // namespace mhf::mhf2::wiki
