#pragma once

// The smithy's weapon tree (docs/06-mhfu-module.md, "Weapon tree"; --weapon-tree, an enhancement off by default). Create
// Weapon and Improve Weapon, under the village smithy's Weaponcraft, open a tree of a class's weapons in place of the
// game's lists (Improve Weapon only the line of one weapon of the box): each weapon under the one it improves from, with what making it takes. X makes it through the smithy's own "make this?".
// Everything is drawn with the game's own windows, icons and text.
//
// Ported from Whetstone's weapon tree by vallode (https://github.com/vallode/mhfu-blacksmith, GPL-3.0-or-later: see
// THIRD_PARTY.md). The logic is in weapon_tree_logic.hpp.

#include "mhf/psp/runtime.hpp"

#include <filesystem>
#include <functional>

namespace mhf::mhfu {

// Whether this release maps what the tree needs (games/mhfu/regions/<disc>/symbols.toml).
[[nodiscard]] bool weapon_tree_mapped();

// What the tree shows: nothing (the game's own lists), the weapons the hunter has discovered, or every weapon. The
// launcher and the in-game menu keep it as this number.
enum class WeaponTreeMode { off = 0, discovered = 1, all = 2 };

// Registers the hooks. `folder` is where the weapons each hunter has seen are kept (a file per hunter); `true_values`
// says whether the menus show element values as they are stored. The hooks stay in while the tree is off: the in-game
// menu changes the mode while playing.
void attach_weapon_tree(psp::Runtime &rt, std::filesystem::path folder, std::function<bool()> true_values, WeaponTreeMode mode);
void set_weapon_tree(WeaponTreeMode mode);

} // namespace mhf::mhfu
