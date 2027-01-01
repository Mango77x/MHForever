#pragma once

// The Wii U runtime's in-game menu: every console's (core/host/game_menu.hpp) over a Wii U game. It changes what the
// launcher's Game settings set for the picture, the sound and the controls while playing.

#include <string>
#include <vector>

#include "graphics.hpp"
#include "host/game_menu.hpp"

namespace mhf::wiiu {

// What the menu changes while playing.
struct PlaySettings {
    Layout layout = Layout::Corner;
    int corner_size = 100;  // percent, 50..150 in steps of 10
    int hud_size = 100;     // percent, 50..100 in steps of 10
    int fps = 60;           // pictures a second on the screen, 30..180 in steps of 30
    bool native_rate = false;  // the game makes its own 60, and not 30
    int volume = 100;       // percent of the game's own loudness, 0..100
    int mouse_speed = 100;  // the camera's, with the mouse: percent, 25..300 in steps of 25
    bool fullscreen = false;
    bool operator==(const PlaySettings&) const = default;
};

class PlayMenu : public host::GameMenu {
public:
    using GameMenu::GameMenu;
    using GameMenu::notice;

    // Puts the menu up showing `settings`. Buttons held now do nothing in it until let go.
    void open(const PlaySettings& settings) { settings_ = settings, show(); }
    // One poll with the menu open. Whatever the player changes goes into `settings` at once.
    Outcome step(host::SdlHost& host, const std::vector<host::KeyEvent>& keys, PlaySettings& settings) {
        settings_ = settings;
        const Outcome outcome = GameMenu::step(host, keys);
        settings = settings_;
        return outcome;
    }

private:
    [[nodiscard]] std::vector<overlay::MenuTab> sections() const override;
    [[nodiscard]] std::vector<host::ActionMenu::Camera> camera() const override;
    void changed(int id, int value) override;
    [[nodiscard]] bool reserved_key(const std::string& name) const override { return name == "F9" || name == "F10" || name == "F11"; }
    [[nodiscard]] host::PadBindings default_pad() const override { return host::with_own_triggers({}); }

    PlaySettings settings_;
};

}  // namespace mhf::wiiu
