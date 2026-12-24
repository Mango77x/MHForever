#pragma once

// The actions each game offers to the advanced controls (actions.hpp). They live here, away from the games, because the
// launcher shows them and the games play them.

#include "host/actions.hpp"

#include <span>
#include <string_view>

namespace mhf::host {

// By the game's id in the launcher ("mhfu"); empty for a game without advanced controls yet.
[[nodiscard]] std::span<const ActionInfo> game_actions(std::string_view game);

} // namespace mhf::host
