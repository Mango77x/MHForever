#pragma once

// The in-game menu (overlay/menu.hpp, docs/07-launcher-ux.md section 3c) over a console that shows its picture itself:
// Esc or a controller's guide button opens it over the paused game. This part is every console's: the keyboard, the
// controllers and the mouse drive it, its Controls section changes the bindings, and it asks before quitting. A
// console's own menu says what its other sections hold and what changes with them (platforms/3ds/runtime/play_menu.hpp,
// platforms/ps2/play_menu.hpp).

#include "host/action_menu.hpp"
#include "host/sdl_host.hpp"
#include "overlay/menu.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::host {

class GameMenu {
public:
    // `font_directory` holds the overlay's fonts (overlay/painter.hpp); `game` names the game under the sidebar's title.
    GameMenu(std::filesystem::path font_directory, std::string game);
    virtual ~GameMenu();

    [[nodiscard]] bool is_open() const { return open_; }
    // The bindings the Controls section shows and changes (the host gets them at once).
    void set_bindings(const KeyBindings& keys, const PadBindings& pad) {
        keys_ = keys;
        pad_bindings_ = pad;
    }
    [[nodiscard]] const KeyBindings& keys() const { return keys_; }
    [[nodiscard]] const PadBindings& pad() const { return pad_bindings_; }
    // Whether the player changed a binding in the Controls section since the game started.
    [[nodiscard]] bool bindings_changed() const { return bindings_changed_; }
    // The advanced controls the Controls section shows too: the game's id in the launcher, and what the player has bound.
    // With a change, take_action_change() is true once and actions() has the bindings.
    void set_actions(std::string_view game, std::vector<ActionBindings> map) { actions_.set(game, std::move(map)); }
    // Before the menu opens: what the hunter is doing, for it to show that first.
    void look_at(const ActionState& state) { actions_.open(state); }
    [[nodiscard]] bool take_action_change() { return actions_.take_change(); }
    [[nodiscard]] const ActionMenu& actions() const { return actions_; }
    // Android: whether the player chose "Edit touch controls", which closes the menu, since the last call.
    [[nodiscard]] bool take_touch_edit() { return std::exchange(touch_edit_, false); }

    enum class Outcome { Open, Closed, Quit };

    // The menu's picture for a window of `window_width` x `window_height` pixels, when it changed since the last call (or
    // the window's size did): its pixels (premultiplied RGBA), size, and place in fractions of the window (x0, y0, x1, y1).
    bool picture(int window_width, int window_height, std::vector<std::uint32_t>& pixels, int& width, int& height, float place[4]);

    // A notice over the game, menu closed: a card with a title and a line under it at the top of the window, in the
    // middle, at the menu's scale. The same values as picture(); false when no font could be loaded.
    bool notice(const std::string& title, const std::string& detail, int window_width, int window_height, std::vector<std::uint32_t>& pixels,
                int& width, int& height, float place[4]);

protected:
    using Item = overlay::MenuItem;
    static constexpr int kFirstOwnId = 100; // the console's rows are numbered from here

    // Puts the menu up. Buttons held now do nothing in it until let go.
    void show();
    // One poll with the menu open: the key events taken from the host this poll, the controllers and the mouse's events.
    Outcome step(SdlHost& host, const std::vector<KeyEvent>& keys);

    // Between "Back to the game" and "Quit the game" in the first section, and the sections after it.
    [[nodiscard]] virtual std::vector<Item> game_rows() const { return {}; }
    [[nodiscard]] virtual std::vector<overlay::MenuTab> sections() const = 0;
    // The player changed a row of the console's.
    virtual void changed(int id, int value) = 0;
    // Keys the console's program keeps for itself: a Controls row does not take them.
    [[nodiscard]] virtual bool reserved_key(const std::string& name) const = 0;
    // What "Restore controller defaults" gives.
    [[nodiscard]] virtual PadBindings default_pad() const { return {}; }

    // The Controls section: `labels` are kKeyActions under the console's names, `also` the notes at its end.
    [[nodiscard]] overlay::MenuTab controls_section(std::span<const std::string_view, 16> labels, const std::string& stick_label,
                                                    const std::string& stick_detail, std::vector<Item> also) const;
    [[nodiscard]] static Item item(Item::Kind kind, int id, std::string label, int value = 0);
    // A note (shown wrapped, never selected): what `label` names, then `detail`.
    [[nodiscard]] static Item info(const std::string& label, const std::string& detail);

private:
    void rebuild();
    void handle(const overlay::Menu::Event& event, Outcome& outcome);
    void handle_capture(SdlHost& host);
    void end_capture(SdlHost& host);

    std::filesystem::path font_directory_;
    std::string game_;
    KeyBindings keys_;
    PadBindings pad_bindings_;
    ActionMenu actions_;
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
    bool touch_edit_ = false;
    bool pad_used_ = false;
    int dragging_ = -1;
    int pointer_row_ = -1;
    // The controllers' buttons as last seen, so that a press acts once; held when the menu opens.
    struct Pad {
        bool up{}, down{}, left{}, right{}, accept{}, back{}, prev{}, next{};
        std::uint64_t repeat_at_ms[4]{};
    } pad_;
};

} // namespace mhf::host
