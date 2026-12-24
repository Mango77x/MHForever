#pragma once

// The advanced controls in the launcher (core/host/actions.hpp): what the Controls page shows for a game and what the
// settings keep, `actions`: {"hunt.gather": "KeyE|Mouse4"}, by action.

#include "json.hpp"

#include <string>
#include <string_view>

namespace mhf::launcher {

// The actions of a game, for the page: id, tab, group, label, when, weapon, simple (the buttons that do it in the game, by
// the names the simple bindings have: ["left_shoulder", "west"]), base, preset. Empty for a game without them.
[[nodiscard]] Json game_actions_json(std::string_view game);

// Of what the page (or an old launcher.json) gives, what can be kept: actions the game has, with inputs that exist.
[[nodiscard]] Json checked_actions(std::string_view game, const Json &actions);

// The same as the game's --actions option; empty when nothing is bound.
[[nodiscard]] std::string actions_option(std::string_view game, const Json &actions);

} // namespace mhf::launcher
