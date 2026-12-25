#pragma once

// The Controls section of the in-game menu: the launcher's Controls page (launcher/ui/src/ControlsPage.tsx) with the same
// tabs, words and rules, over overlay/controls_page.hpp. Every console's menu has one: it shows page(), gives it the
// events of its ids (owns()) and, when take_change() says so, the bindings to the game's ActionPlayer. The simple buttons
// and the camera's options stay the menu's own: the page shows them under the ids the menu gives.

#include "host/actions.hpp"
#include "overlay/menu.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::host {

class SdlHost;
struct KeyBindings;
struct KeyEvent;
struct PadBindings;

class ActionMenu {
public:
    static constexpr int kFirstId = 100000; // its ids are numbered from here
    static constexpr std::size_t kMostInputs = 4; // held together

    // `game`: its id in the launcher (game_actions.hpp). A game without actions shows its simple buttons only.
    void set(std::string_view game, std::vector<ActionBindings> map);
    [[nodiscard]] bool available() const { return !actions_.empty(); }
    [[nodiscard]] const std::vector<ActionBindings> &map() const { return map_; }
    // The menu opens: the weapon at hand is the one shown first, and the first time so is the situation.
    void open(const ActionState &state);

    // What the menu itself has on the page.
    struct Camera {
        std::string setting;    // its name in the launcher's settings: "analogCamera"
        overlay::MenuItem item; // a Toggle or a Slider with the menu's id
    };
    struct Simple {
        std::string game; // its name, next to the title
        const KeyBindings *keys = nullptr;
        const PadBindings *pad = nullptr;
        // The menu's ids: a key's or a button's is the base plus its place in kKeyActions or kPadActions.
        int key_base = 0, pad_base = 0, restore_keys = 0, restore_pad = 0, stick = 0;
        int asking = 0; // the one that waits for a key or a button
        bool pad_connected = false;
        std::vector<Camera> camera; // those shown now
    };
    [[nodiscard]] std::shared_ptr<const overlay::ControlsPage> page(const Simple &simple) const;

    // A game's name as the launcher has it: "MH: Freedom Unite".
    [[nodiscard]] static std::string short_name(const std::string &game);
    [[nodiscard]] static bool owns(int id) { return id >= kFirstId; }
    // The player used something of its own: the menu is shown again after it. `camera`: the options as they are now.
    void handle(const overlay::Menu::Event &event, const std::vector<Camera> &camera);
    // Whether the bindings changed since the last call, and since the game started.
    [[nodiscard]] bool take_change();
    [[nodiscard]] bool changed() const { return changed_; }
    // Once after the player chose the "Keyboard and mouse" layout, which has the camera under the mouse, or undid it.
    struct CameraChoice {
        bool analog{}, mouse{};
    };
    [[nodiscard]] std::optional<CameraChoice> take_camera() { return std::exchange(camera_, std::nullopt); }

    // The search field has the keyboard: the text goes to type(), which says whether the page changed.
    [[nodiscard]] bool typing() const { return typing_; }
    bool type(const KeyEvent &event);

    // Waiting for the keys or buttons of a new binding: everything held together counts, and letting go of any of it ends
    // it. While capturing(), capture() once per poll in place of everything else the menu does; it takes the mouse too.
    // True when the page has changed: it has ended, or says why not.
    [[nodiscard]] bool capturing() const { return listen_ >= 0; }
    bool capture(SdlHost &host);
    void cancel(SdlHost &host);

private:
    enum class Device { Keys, Pad, Touch };
    struct Shown { // the bindings of an action
        std::vector<ActionBinding> list;
        bool inherited{}; // those of the action it stands in for
    };
    struct Note {
        std::string text;
        bool warn{}, undo{};
        int free{-1}; // the action that can give up `inputs`
        std::vector<std::string> inputs;
    };
    [[nodiscard]] static Device device_of(const ActionBinding &binding);
    [[nodiscard]] Shown bindings(const ActionInfo &action) const;
    [[nodiscard]] const std::vector<ActionBinding> *own(std::string_view id) const;
    [[nodiscard]] const ActionInfo *clash(const ActionInfo &action, const ActionBinding &binding) const;
    // What the simple buttons give an action, and whether they still do.
    [[nodiscard]] std::vector<std::string> simple_inputs(const ActionInfo &action, const Simple &simple, Device device) const;
    [[nodiscard]] bool taken(const ActionInfo &action, const std::vector<std::string> &inputs) const;
    [[nodiscard]] std::vector<int> weapons() const; // those with actions of their own
    [[nodiscard]] std::string weapon_name(int weapon) const;
    [[nodiscard]] int own_count(int weapon) const;
    [[nodiscard]] overlay::ControlsPage::Row action_row(std::size_t index, const Simple &simple) const;
    [[nodiscard]] overlay::ControlsPage::Cell cell(std::size_t index, const Simple &simple, Device device) const;
    [[nodiscard]] std::vector<std::string_view> shown_tabs(const std::vector<Camera> &camera) const;
    void add_buttons(overlay::ControlsPage &page, const Simple &simple) const;
    void add_camera(overlay::ControlsPage &page, const Simple &simple) const;
    [[nodiscard]] std::vector<Device> devices() const;
    [[nodiscard]] std::vector<ActionBindings> keyboard_layout() const;
    void put(const ActionInfo &action, std::vector<ActionBinding> list);
    void replace_all(std::vector<ActionBindings> map, std::string text, const std::vector<Camera> &camera);
    void copy_to(const std::vector<int> &weapons);
    void add(std::vector<std::string> inputs);
    void finish(SdlHost &host);

    std::string game_;
    std::span<const ActionInfo> actions_;
    std::vector<ActionBindings> map_;
    std::vector<std::string_view> tabs_{"buttons"}; // those the game has, in order
    std::string_view tab_{"buttons"};
    int weapon_{kAnyWeapon};
    std::string search_;
    bool typing_{}, copying_{};
    bool controller_{}; // the Buttons tab shows the controller's
    bool phone_pad_{};  // Android: the page is about the controller, not the screen
    Note note_;
    std::vector<ActionBindings> undo_map_;
    CameraChoice undo_camera_;
    std::optional<CameraChoice> camera_;
    bool visited_{}, change_{}, changed_{};
    int listen_{-1}; // the action that waits for a new binding, by its place in actions_
    Device listen_device_{Device::Keys};
    bool started_{};
    std::vector<std::string> held_;
};

} // namespace mhf::host
