#pragma once

// Runs a PlayStation 2 game's recompiled code in a window (docs/22-mhdos.md): the runtime is third_party/ps2recomp's, and
// this is its window, controller, sound, in-game menu and RetroAchievements. A game's program gives its name and what
// is its own (games/mhdos/host/main.cpp).

#include "host/actions.hpp"
#include "runtime/ps2_changed_code.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class PS2Runtime;

namespace mhf::ps2 {

// A setting of the game's own, in the in-game menu and on the command line: "--<flag>" for a switch,
// "--<flag> <value>" for a slider. A change goes to the launcher as "option.<setting>=".
struct GameOption {
    std::string setting; // the launcher's name for it: "analogCamera"
    std::string flag;    // "analog-camera"
    std::string label, detail;
    bool slider = false; // a switch (0 or 1), or a slider (min..max by step, in percent)
    int value = 0, min = 0, max = 1, step = 1;
    std::string shown_with; // the setting of a switch that must be on for this row to show
    std::function<void(int)> changed; // called with the value before the game starts, and with each change
};

struct Game {
    std::string name;
    std::vector<GameOption> options;
    std::function<void(PS2Runtime&)> prepare; // before the disc is loaded
    Ps2Code code; // what its recompiled code was made from, for mods that change it (changed_code.hpp)
    // Widescreen: shows the 3D this many times wider than 4:3 (1: as the console does). Without it the setting is not there.
    std::function<void(float)> widen;
    // The advanced controls (host/actions.hpp): its name for the list of actions, what the hunter is doing (any time while
    // the game runs), and what takes the buttons that are for the hunter alone: the high half of an action's `buttons`,
    // where the D-pad stands for the right stick. Without them it has none.
    std::string actions;
    std::function<host::ActionState(PS2Runtime&)> action_state;
    std::function<void(std::uint16_t)> hunter_buttons;
    // Mouse look: whether the game wants the mouse now, and its motion since the window opened, added up (pointer units;
    // right and down positive). Without them it has none. Android has no mouse: a drag there is the right stick.
    std::function<bool()> wants_mouse;
    std::function<void(double x, double y)> mouse_moved;
};

// The program's main(). `game` --iso <image> --saves <folder> [options], see player.cpp.
int play(int argc, char** argv, Game game);

// Tells the player something, on a card in the window's corner. Any thread, while the game runs.
void notify(std::string eyebrow, std::string title, std::string detail);

} // namespace mhf::ps2
