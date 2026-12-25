#pragma once

// The actions each game offers to the advanced controls (actions.hpp). They live here, away from the games, because the
// launcher shows them and the games play them.

#include "host/actions.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::host {

// By the game's id in the launcher ("mhfu"); empty for a game without advanced controls yet.
[[nodiscard]] std::span<const ActionInfo> game_actions(std::string_view game);

// The buttons that do an action in the game, by their names in the simple bindings ("left_shoulder", "west"), those held
// first at the front; and what a button is called on the game's console ("L", "Square").
[[nodiscard]] std::vector<std::string_view> action_buttons(std::string_view game, const ActionInfo &action);
[[nodiscard]] std::string button_label(std::string_view game, std::string_view button);

} // namespace mhf::host
