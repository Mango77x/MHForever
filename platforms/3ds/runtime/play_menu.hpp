#pragma once

// The 3DS runtime's in-game menu: the PSP games' (core/overlay/menu.hpp, docs/07-launcher-ux.md section 3c) over a 3DS
// game. Esc or a controller's guide button opens it over the paused game; it changes what the launcher's Game settings
// set for the screens while playing, and goes back to the launcher. The keyboard, a controller and the mouse all drive it.

#include "host/sdl_host.hpp"
#include "overlay/menu.hpp"
#include "screen_layout.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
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
    int volume = 100;      // percent of the game's own loudness, 0..100
};

class PlayMenu {
public:
    // `font_directory` holds the overlay's fonts (overlay/painter.hpp); `game` names the game under the sidebar's title.
    PlayMenu(std::filesystem::path font_directory, std::string game);
    ~PlayMenu();

    [[nodiscard]] bool is_open() const { return open_; }
    // The bindings the Controls section shows and changes (the host gets them at once).
    void set_bindings(const host::KeyBindings& keys, const host::PadBindings& pad) {
        keys_ = keys;
        pad_bindings_ = pad;
    }
    [[nodiscard]] const host::KeyBindings& keys() const { return keys_; }
    [[nodiscard]] const host::PadBindings& pad() const { return pad_bindings_; }
    // Whether the player changed a binding in the Controls section since the game started.
    [[nodiscard]] bool bindings_changed() const { return bindings_changed_; }
    // Puts the menu up showing `settings`. Buttons held now do nothing in it until let go.
    void open(const PlaySettings& settings);

    enum class Outcome { Open, Closed, Quit };
    // One poll with the menu open: the key events taken from the host this poll, the controllers and the mouse's events.
    // Whatever the player changes goes into `settings` at once.
    Outcome step(host::SdlHost& host, const std::vector<host::KeyEvent>& keys, PlaySettings& settings);

    // The menu's picture for a window of `window_width` x `window_height` pixels, when it changed since the last call (or
    // the window's size did): its pixels (premultiplied RGBA), size, and place in fractions of the window (x0, y0, x1, y1).
    bool picture(int window_width, int window_height, std::vector<std::uint32_t>& pixels, int& width, int& height, float place[4]);

    // A notice over the game, menu closed: a card with a title and a line under it at the top of the window, in the
    // middle (the corners have the quest's map and target camera), at the menu's scale. The same values as picture(); false when no font could be loaded.
    bool notice(const std::string& title, const std::string& detail, int window_width, int window_height, std::vector<std::uint32_t>& pixels,
                int& width, int& height, float place[4]);

private:
    void rebuild(const PlaySettings& settings);
    void handle(const overlay::Menu::Event& event, PlaySettings& settings, Outcome& outcome);
    void handle_capture(host::SdlHost& host, const PlaySettings& settings);
    void end_capture(host::SdlHost& host, const PlaySettings& settings);

    std::filesystem::path font_directory_;
    std::string game_;
    host::KeyBindings keys_;
    host::PadBindings pad_bindings_;
    overlay::Menu menu_;
    std::unique_ptr<overlay::MenuRenderer> renderer_;
    overlay::MenuLayout layout_;
    std::uint64_t layout_version_ = ~0ull;
    std::uint64_t shown_version_ = ~0ull;
    int shown_width_ = 0, shown_height_ = 0;
    float place_[4] = {0, 0, 1, 1};
    bool open_ = false;
    int capture_id_ = 0;          // a Controls row waiting for a key or a button, 0 none
    bool start_capture_ = false;  // step() turns the host's capture on
    bool bindings_changed_ = false;
    bool confirming_quit_ = false;
    bool pad_used_ = false;
    int dragging_ = -1;
    int pointer_row_ = -1;
    // The controllers' buttons as last seen, so that a press acts once; held when the menu opens.
    struct Pad {
        bool up{}, down{}, left{}, right{}, accept{}, back{}, prev{}, next{};
        std::uint64_t repeat_at_ms[4]{};
    } pad_;
    std::uint64_t opened_ms_ = 0;
};

} // namespace mhf::ctr
