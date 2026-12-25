#pragma once

// The advanced controls (actions.hpp) of a game that runs in an SdlHost's window: reads the inputs bound to actions, asks
// the game what the hunter is doing and says what the actions press now. Every platform's player has one.
//
// Debugging: MHF_INPUT_SCRIPT="<seconds>:<input>/<held for>;..." holds inputs by their names ("12.5:KeyE/0.2"; for the
// wheel, one step), in place of the real ones; "@<file>" holds those the file names now, with "#4000" for buttons of the
// pad themselves, "~0.5,-1" for its right stick and "%120,-40" for how far the held mouse has moved in all.
// MHF_ACTION_LOG=1 prints what they do.

#include "host/actions.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace mhf::host {

class SdlHost;

class ActionPlayer {
public:
    // `state` reads the game: what the hunter is doing and the weapon at hand.
    void set(SdlHost &host, std::span<const ActionInfo> actions, const std::vector<ActionBindings> &bindings,
             std::function<ActionState()> state);
    // The player changed the bindings while playing.
    void bind(SdlHost &host, const std::vector<ActionBindings> &bindings);
    // What the hunter is doing, asked of the game now.
    [[nodiscard]] ActionState look() const { return read_ ? read_() : ActionState{}; }

    // Once per poll, before the host's input(): the host leaves out of it the inputs that belong to an action now.
    // `screen`: something of MHForever's own takes the place of the game's screens, and counts as a menu; `blocked`: the
    // in-game menu or the chat has the input, and no action takes any of it.
    [[nodiscard]] ActionOutput update(SdlHost &host, std::uint64_t now_us, bool screen, bool blocked);

    [[nodiscard]] const ActionMapper &mapper() const { return mapper_; }
    [[nodiscard]] const ActionState &state() const { return acted_; } // at the last update

private:
    struct Scripted {
        double at{}, held{};
        std::string name;
        bool turned{};
    };
    void read_script(SdlHost &host, std::vector<int> &down, ActionOutput &pad, std::uint64_t now_us);

    // What the touch screen's buttons do now; nothing while they do nothing at all.
    void show_touch(bool blocked);

    std::span<const ActionInfo> actions_;
    ActionMapper mapper_;
    std::vector<std::size_t> touch_; // its buttons, among the mapper's inputs
    std::function<ActionState()> read_;
    ActionState acted_;
    ActionState seen_, settled_; // what the game says, and what it has said for a while
    std::uint64_t seen_since_{};
    std::vector<Scripted> script_;
    std::string script_file_;
    bool log_{};
    ActionState logged_;
    std::uint32_t logged_buttons_{};
    int logged_x_{}, logged_y_{};
};

} // namespace mhf::host
