#pragma once

// The advanced controls (actions.hpp) in the in-game menu: the rows of its Controls section that show what the hunter can
// do, by situation and by weapon, and change what is bound to it, as the launcher's Controls page does. Every console's
// menu has one: it puts rows() after section(), gives it the events of its rows (owns()) and, when take_change() says so,
// the bindings to the game's ActionPlayer.

#include "host/actions.hpp"
#include "overlay/menu.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::host {

class SdlHost;

class ActionMenu {
public:
    static constexpr int kFirstId = 100000; // its rows are numbered from here
    static constexpr std::size_t kMostBindings = 8, kMostInputs = 4; // of an action, and held together

    // `game`: its id in the launcher (game_actions.hpp). A game without actions leaves the menu as it was.
    void set(std::string_view game, std::vector<ActionBindings> map);
    [[nodiscard]] bool available() const { return !actions_.empty(); }
    [[nodiscard]] const std::vector<ActionBindings> &map() const { return map_; }
    // The menu opens: the weapon at hand is the one shown first, and the first time so is the situation.
    void open(const ActionState &state);

    [[nodiscard]] static bool owns(int id) { return id >= kFirstId; }
    // The row that chooses what the section shows: the pad's buttons (the menu's own rows) or the actions of a situation.
    [[nodiscard]] overlay::MenuItem section() const;
    [[nodiscard]] bool shows_buttons() const { return tab_.empty(); }
    [[nodiscard]] std::vector<overlay::MenuItem> rows() const;
    [[nodiscard]] std::string subtitle() const;
    // The row to select when the selected one has gone.
    [[nodiscard]] int next_row() const { return next_row_; }

    // The player used one of its rows: the menu is shown again after it.
    void handle(const overlay::Menu::Event &event);
    // Whether the bindings changed since the last call, and since the game started.
    [[nodiscard]] bool take_change();
    [[nodiscard]] bool changed() const { return changed_; }
    // True once after the player chose the "Keyboard and mouse" layout, which has the camera under the mouse.
    [[nodiscard]] bool take_mouse_layout();

    // Waiting for the keys or buttons of a new binding: everything held together counts, and letting go of any of it ends
    // it, as in the launcher. While capturing(), capture() once per poll in place of everything else the menu does; it
    // takes the mouse too. True when it has ended.
    [[nodiscard]] bool capturing() const { return capturing_; }
    bool capture(SdlHost &host);
    void cancel(SdlHost &host);

private:
    struct Shown { // the bindings of an action
        std::vector<ActionBinding> list;
        bool inherited{}; // those of the action it stands in for
    };
    [[nodiscard]] Shown bindings(const ActionInfo &action) const;
    [[nodiscard]] const std::vector<ActionBinding> *own(std::string_view id) const;
    [[nodiscard]] const ActionInfo *clash(const ActionInfo &action, const ActionBinding &binding) const;
    [[nodiscard]] std::vector<int> weapons() const; // those with actions of their own
    [[nodiscard]] std::string weapon_name(int weapon) const;
    void add_action(std::vector<overlay::MenuItem> &rows, std::size_t index) const;
    [[nodiscard]] std::vector<ActionBindings> keyboard_layout() const;
    void put(const ActionInfo &action, std::vector<ActionBinding> list);
    void add(std::vector<std::string> inputs);
    void finish(SdlHost &host);

    std::string game_;
    std::span<const ActionInfo> actions_;
    std::vector<ActionBindings> map_, own_layout_; // the player's, while one of the two layouts is in use
    std::vector<std::string_view> tabs_; // those the game has, in order
    std::string_view tab_;               // empty: the buttons
    int weapon_{kAnyWeapon};
    int open_{-1};     // the action whose bindings are open, by its place in actions_
    std::string note_; // under them: what the last change means
    int next_row_{};
    bool visited_{}, change_{}, changed_{}, mouse_layout_{};
    bool capturing_{}, started_{};
    std::vector<std::string> held_;
};

} // namespace mhf::host
