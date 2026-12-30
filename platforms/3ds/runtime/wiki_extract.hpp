#pragma once

#include <filesystem>

namespace mhf::ctr {

// The game wiki (docs/17-wiki.md): reads a title's tables from the player's own cartridge image into the launcher's JSON
// file. Needs neither the title's recompiled code nor a window. The program's exit code: 0 done, 1 failed, 3 no wiki for
// this title or release; what happened goes to stderr. `out` is complete or not there: it is written beside itself first.
int extract_wiki(const std::filesystem::path& image, const std::filesystem::path& out);

} // namespace mhf::ctr
