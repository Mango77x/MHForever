#pragma once

// A section of the in-game menu as the launcher shows it, drawn with the same measures, letters and colors as its style
// sheet: its Controls page (launcher/ui/src/ControlsPage.tsx), filled in by host/action_menu.hpp, and the sections of its
// game settings (launcher/ui/src/SettingsPage.tsx), which settings_page() of menu.hpp makes from a list of rows. What the
// player presses comes back as Menu::Event, with the ids given here.

#include <string>
#include <vector>

namespace mhf::overlay {

class Painter;
struct MenuLayout;
struct MenuView;

struct ControlsPage {
    // Whatever has an id is Activated by it, or Changed to a new value where a value is said.
    struct Bind { // a key or a button bound to an action
        std::string text, mode; // "hold", none for an ordinary press
        std::string tip;        // said under the page while it is pointed at
        int id = 0, remove = 0; // the next mode, and the cross; 0 both: one of the simple buttons, only shown
        bool inherited = false, both = false; // from All weapons; bound to another action of the same moment too
    };
    struct Cell { // an action in one device's column
        std::vector<Bind> binds;
        int add = 0;
        std::string asking; // it waits for the new one
        int toggle = 0;     // a switch instead (a button on the touch screen), Changed
        bool on = false;
    };
    struct Cap { // a button of the pad and the key it has
        int id = 0;
        std::string name, key;
        bool unset = false, asking = false;
    };
    struct Row {
        // Fold: a title that folds the rows after it away, up to the next Fold or Heading (the menu keeps which are open);
        // `detail` is what it says while it is closed.
        enum class Kind { Heading, Action, Setting, Empty, Fold } kind = Kind::Setting;
        std::string label, detail;
        std::string link; // Action: after the detail
        int link_id = 0;
        std::vector<Cell> cells; // Action: by column
        enum class Control { None, Segments, Caps, Button, Switch, Slider } control = Control::None;
        int id = 0, value = 0, min = 0, max = 100, step = 5; // Setting: Segments, Switch and Slider are Changed
        std::string unit = "%";                              // Slider: after the number
        int decimals = 0;                                    // Slider: how many of the number's digits go after its point
        bool danger = false;                                 // Button: red
        std::vector<std::string> options;                    // Segments; a Button's label
        std::vector<Cap> caps;
        bool enabled = true;
    };
    struct Choice {
        std::string label;
        int id = 0;
        bool on = false;
    };
    struct Weapon {
        std::string name;
        int changed = 0; // actions with bindings of their own
    };

    std::string title = "Controls";
    std::string game; // after the title
    int search_id = 0; // 0: no search field
    std::string search;
    bool typing = false;
    std::string top_note; // before the layouts: "Your own layout"
    std::vector<Choice> layouts;
    std::vector<std::string> devices; // Android: Touch or Controller, Changed
    int device_id = 0, device = 0;
    std::vector<std::string> tabs; // Changed
    int tab_id = 0, tab = -1;      // -1 while searching
    std::vector<Weapon> weapons;   // Changed; empty in the other tabs
    int weapon_id = 0, weapon = 0;
    std::string bar, bar_detail, bar_button; // over a weapon's actions
    int bar_id = 0;
    std::vector<std::string> copies; // the weapons to copy to, Changed; empty while they are not shown
    int copy_id = 0;
    std::vector<std::string> columns; // over the actions
    std::vector<Row> rows;
    bool actions = true; // a list of actions; false: the simple buttons, which have larger rows
    std::string note;
    bool warn = false;
    std::vector<Choice> links; // after the note

    // Which list this is: another one starts from its top.
    [[nodiscard]] std::string list() const { return title + std::to_string(tab) + search; }
};

// Places the page inside the menu's panel (logical units) and, with `draw`, draws it.
void place_controls_page(Painter &painter, const MenuView &view, const ControlsPage &page, float x, float y, float w, float h, MenuLayout &layout, bool draw);

} // namespace mhf::overlay
