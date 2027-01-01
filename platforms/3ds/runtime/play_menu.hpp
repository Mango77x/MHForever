#pragma once

// The 3DS runtime's in-game menu: the PSP games' (core/overlay/menu.hpp, docs/07-launcher-ux.md section 3c) over a 3DS
// game. Esc or a controller's guide button opens it over the paused game; it changes what the launcher's Game settings
// set for the screens while playing, and goes back to the launcher. The keyboard, a controller and the mouse all drive it.

#include "host/game_menu.hpp"
#include "mh4u/analog_camera.hpp"
#include "screen_layout.hpp"

#include <string>
#include <vector>

namespace mhf::ctr {

// The largest drawing size the settings offer, times the 3DS's.
inline constexpr int kMaxRender = 8;

// What the menu changes while playing.
struct PlaySettings {
    ScreenLayout layout = ScreenLayout::TopCorner;
    int corner_size = 100; // percent, 50..150 in steps of 10
    int render = 0;        // what is drawn, times the 3DS's size (1..kMaxRender), 0 as large as the display needs
    bool integer_scale = false; // the screens at whole multiples of the 3DS's size
    bool sharp = false;         // fitted to the window with the nearest pixel, not smoothed
    bool fullscreen = false;
    bool can_widen = false;     // the game is one whose view, quest HUD and frame rate can be changed
    int hud_size = 100;         // the quest HUD, in percent of its own size, 50..100 in steps of 10
    bool widescreen = false;    // the top screen wider than the 3DS's
    int fps = 60;               // pictures a second at most, 30 or 60, where can_widen
    bool has_between = false;   // 3 Ultimate: the game at 30, and fps what is shown, 30..180 in steps of 30
    bool native_rate = false;   // there, the game makes its own 60
    int volume = 100;      // percent of the game's own loudness, 0..100
    mh4u::CameraSettings camera; // the right stick and the mouse, where can_widen
};

class PlayMenu : public host::GameMenu {
public:
    using GameMenu::GameMenu;

    // Puts the menu up showing `settings`. Buttons held now do nothing in it until let go.
    void open(const PlaySettings& settings);
    // One poll with the menu open. Whatever the player changes goes into `settings` at once.
    Outcome step(host::SdlHost& host, const std::vector<host::KeyEvent>& keys, PlaySettings& settings);

private:
    [[nodiscard]] std::vector<overlay::MenuTab> sections() const override;
    [[nodiscard]] std::vector<host::ActionMenu::Camera> camera() const override;
    void set_camera(host::ActionMenu::CameraChoice choice) override;
    void changed(int id, int value) override;
    [[nodiscard]] bool reserved_key(const std::string& name) const override;

    PlaySettings settings_;
};

} // namespace mhf::ctr
