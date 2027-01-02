#pragma once

// The player's side of the runtime: the window and its events, the bindings, the menu over the paused game and the card
// of the console's keyboard. It is every console's host (core/host/sdl_host.hpp); the drawing is the runtime's own.

#include <string>
#include <vector>

#include "host/actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "play_menu.hpp"

struct SDL_Window;

namespace mhf::wiiu {

struct PlayOptions {
    PlaySettings settings;
    host::KeyBindings keys;
    host::PadBindings pad = host::with_own_triggers({});
    std::vector<host::ActionBindings> actions;  // the advanced controls
    std::string controls_file;  // where what the menu changed goes at the end, for the launcher
};
extern PlayOptions play;

SDL_Window* host_open();  // throws when there can be no window
// Between two pictures: the window's events, and the menu for as long as it is open. False when the player leaves.
bool host_frame();
void host_close();  // writes the controls file
// A key as the menu takes them ("up", "enter", "escape"...), from the orders of a test.
void host_key(const std::string& name);

// The buttons of the GamePad, as VPADRead gives them.
struct Pad {
    uint32_t held = 0;
    float left[2]{}, right[2]{};
    bool touched = false;
    float touch[2]{};
};
Pad host_pad();

}  // namespace mhf::wiiu
