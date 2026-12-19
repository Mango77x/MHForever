#pragma once

// Item sets and equipment set pages (docs/06-mhfu-module.md, "Item sets and equipment set pages"; --loadouts, an
// enhancement off by default). In the top menu of an item box (home, the Felyne Kitchen, the Gathering Hall) a guide
// line drawn the game's way says "SELECT: Item Sets"; SELECT opens a screen drawn with the game's windows, font and icons:
//  - item sets: up to kItemSets named copies of the pouch; loading one puts the pouch away in the Item Box and takes
//    the set's items out of it, as many as the box has;
//  - equipment sets (L and R): the game has 20 (Change Equipment > Equipment Set, with their stats and skills, equipped
//    with X); here they have names and five pages, the game showing one page at a time.
// The sets are kept in a file per hunter, next to the save (memory stick/MHForever/loadouts): the save itself holds
// only the game's 20 equipment sets of the page shown. The logic is in loadout_logic.hpp.

#include "mhf/psp/runtime.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace mhf::mhfu {

// The game's menu text: its tables of names (items, weapons, armor), read from DATA.BIN when first needed.
using MenuTextLoader = std::function<std::vector<std::vector<std::string>>()>;

// Whether this release maps what the sets need (games/mhfu/regions/<disc>/symbols.toml).
[[nodiscard]] bool loadouts_mapped();

// Registers the hooks. `folder` is where the files go. The hooks stay in while
// the sets are off (the in-game menu turns them on and off while playing).
void attach_loadouts(psp::Runtime &rt, std::filesystem::path folder, MenuTextLoader text, bool on);
void set_loadouts(bool on);

} // namespace mhf::mhfu
