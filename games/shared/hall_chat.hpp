#pragma once

// The Gathering Hall's chat (docs/08-multiplayer.md section 4.4b), as every PSP game offers it. The chat itself is the
// frontend's (platforms/psp/frontend/hall_chat.cpp); a game only says where it keeps the hunter's name.

#include "mhf/psp/runtime.hpp"

#include <cstdint>
#include <string>

namespace mhf::psp {
class Frontend;
}

namespace mhf::shared {

// The hunter's name in UTF-8, from the game's 8 UTF-16 characters at `offset` in the structure `game_sys` points to.
// "" while no hunter is loaded, or when what is there is not a name.
[[nodiscard]] std::string hunter_name(psp::Runtime &rt, std::uint32_t game_sys, std::uint32_t offset);

// The "Hall chat" switch of the in-game menu, in a game that is online.
void offer_hall_chat(psp::Frontend &frontend, bool on);

} // namespace mhf::shared
