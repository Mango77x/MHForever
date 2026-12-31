#include "host/action_menu.hpp"

#include "host/game_actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "host/sdl_host.hpp"
#include "host/touch_buttons.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <utility>

namespace mhf::host {
namespace {

using Page = overlay::ControlsPage;
using Row = Page::Row;
using Control = Row::Control;
using Mode = ActionBinding::Mode;

enum Id { kTab = ActionMenu::kFirstId, kSearch, kOriginal, kKeyboard, kWeapon, kCopyOpen, kCopyTo, kUndo, kFree, kDevice, kPhone, kAction = ActionMenu::kFirstId + 1000 };
// An action's ids, from kAction + its place * kEach.
enum Part { kSameAsAll, kOnScreen, kAddKey, kAddButton, kMode = 16, kRemove = 64, kEach = 128 };
constexpr std::size_t kMost = kRemove - kMode; // bindings with ids

#if defined(__ANDROID__)
constexpr bool kAndroid = true;
#else
constexpr bool kAndroid = false;
#endif

constexpr std::pair<std::string_view, std::string_view> kTabs[] = {{"buttons", "Buttons"}, {"hunt", "Hunting"}, {"weapon", "Weapons"}, {"items", "Items"},
                                                                   {"camera", "Camera"}, {"village", "Village"}, {"menu", "Menus"}};
std::string tab_name(std::string_view id) {
    const auto at = std::ranges::find(kTabs, id, &std::pair<std::string_view, std::string_view>::first);
    return at != std::end(kTabs) ? std::string(at->second) : std::string(id);
}

// By ActionBinding::Mode.
constexpr std::string_view kModeNames[] = {"press", "hold", "double tap", "on and off"};
constexpr std::string_view kModeWorks[] = {"pressing it", "holding it", "a double tap", "turning it on and off"};

constexpr std::string_view kPad = "pad.";
bool on_pad(std::string_view input) { return input.starts_with(kPad); }
bool on_touch(std::string_view input) { return input.starts_with(TouchButtons::kPrefix); }
bool wheel(std::string_view input) { return input == "WheelUp" || input == "WheelDown"; }

std::string input_label(std::string_view input) {
    if (on_pad(input)) return pad_label(input.substr(kPad.size()));
    constexpr std::pair<std::string_view, std::string_view> kWays[] = {
        {"stick_up", "\xE2\x86\x91"}, {"stick_down", "\xE2\x86\x93"}, {"stick_left", "\xE2\x86\x90"}, {"stick_right", "\xE2\x86\x92"}};
    if (const std::size_t dot = input.find('.'); dot != std::string_view::npos) { // "left.stick_up"
        for (const auto &[way, arrow] : kWays) {
            if (input.substr(dot + 1) == way) return (input.starts_with("left") ? "Left stick " : "Right stick ") + std::string(arrow);
        }
    }
    return key_label(input);
}

std::string inputs_label(const std::vector<std::string> &inputs) {
    std::string out;
    for (const std::string &input : inputs) out += (out.empty() ? "" : " + ") + input_label(input);
    return out;
}

bool same_inputs(const std::vector<std::string> &a, const std::vector<std::string> &b) { return std::ranges::is_permutation(a, b); }

std::string lower(std::string_view text) {
    std::string out(text);
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The part an action plays for its weapon: the main attack, the guard.
std::string_view role(const ActionInfo &a) { return !a.base.empty() ? a.base : a.id.substr(a.id.find('.') + 1); }

} // namespace

void ActionMenu::set(std::string_view game, std::vector<ActionBindings> map) {
    game_ = game;
    actions_ = game_actions(game);
    map_ = std::move(map);
    tabs_ = {"buttons"};
    for (const auto &[id, name] : kTabs) {
        if (std::ranges::find(actions_, id, &ActionInfo::tab) != actions_.end()) tabs_.push_back(id);
    }
    if (actions_.empty()) tab_ = "buttons";
}

void ActionMenu::open(const ActionState &state) {
    note_ = {};
    typing_ = copying_ = false;
    search_.clear();
    const std::vector<int> known = weapons();
    if ((state.now & when::kQuest) != 0 && std::ranges::find(known, state.weapon) != known.end()) weapon_ = state.weapon;
    if (std::exchange(visited_, true)) return;
    const std::string_view first = (state.now & when::kDrawn) != 0 ? "weapon" : (state.now & when::kVillage) != 0 ? "village" : "hunt";
    if (std::ranges::find(tabs_, first) != tabs_.end()) tab_ = first;
}

ActionMenu::Device ActionMenu::device_of(const ActionBinding &b) {
    if (std::ranges::all_of(b.inputs, on_pad)) return Device::Pad;
    return on_touch(b.inputs.front()) ? Device::Touch : Device::Keys;
}

std::vector<ActionMenu::Device> ActionMenu::devices() const {
    if (kAndroid) return {phone_pad_ ? Device::Pad : Device::Touch};
    return {Device::Keys, Device::Pad};
}

std::vector<int> ActionMenu::weapons() const {
    std::vector<int> out;
    for (const ActionInfo &a : actions_) {
        if (a.weapon != kAnyWeapon && std::ranges::find(out, a.weapon) == out.end()) out.push_back(a.weapon);
    }
    return out;
}

std::string ActionMenu::weapon_name(int weapon) const {
    const auto a = std::ranges::find(actions_, weapon, &ActionInfo::weapon);
    return weapon == kAnyWeapon || a == actions_.end() ? "All weapons" : std::string(a->group);
}

int ActionMenu::own_count(int weapon) const {
    return static_cast<int>(std::ranges::count_if(actions_, [&](const ActionInfo &a) {
        const auto *list = a.weapon == weapon ? own(a.id) : nullptr;
        return list != nullptr && format_bindings(*list) != a.preset;
    }));
}

const std::vector<ActionBinding> *ActionMenu::own(std::string_view id) const {
    const auto at = std::ranges::find(map_, id, &ActionBindings::id);
    return at != map_.end() ? &at->list : nullptr;
}

ActionMenu::Shown ActionMenu::bindings(const ActionInfo &action) const {
    if (const auto *list = own(action.id)) return {*list, false};
    if (const auto *list = action.base.empty() ? nullptr : own(action.base)) return {*list, true};
    return {};
}

// Another action that the same inputs would ask for at the same moment.
const ActionInfo *ActionMenu::clash(const ActionInfo &action, const ActionBinding &binding) const {
    for (const ActionInfo &other : actions_) {
        if (other.id == action.id || (other.when & action.when) == 0 || other.weapon != action.weapon) continue;
        for (const ActionBinding &b : bindings(other).list) {
            if (b.mode == binding.mode && same_inputs(b.inputs, binding.inputs)) return &other;
        }
    }
    return nullptr;
}

// The buttons a PSP does not have are where they are for good, whatever the player bound.
std::vector<std::string> ActionMenu::simple_inputs(const ActionInfo &action, const Simple &simple, Device device) const {
    struct Fixed {
        std::string_view button, key, source;
    };
    constexpr Fixed kFixed[] = {{"l2", "KeyZ", "left_trigger"}, {"r2", "KeyC", "right_trigger"}, {"l3", "KeyF", "left_stick"},
                                {"r3", "KeyT", "right_stick"}, {"kick", "KeyF", "left_stick"}, {"target", "KeyT", "right_stick"}};
    const bool pad = device == Device::Pad;
    if (action.command == "wishlist") return pad ? std::vector<std::string>{} : std::vector<std::string>{"KeyY"};
    if (action.command == "chat") return pad ? std::vector<std::string>{} : std::vector<std::string>{"KeyT"};
    if (simple.keys == nullptr || simple.pad == nullptr) return {};
    std::vector<std::string> inputs;
    for (const std::string_view button : action_buttons(game_, action)) {
        if (pad && button.starts_with("stick_")) {
            if (simple.pad->stick.empty()) return {};
            inputs.push_back(simple.pad->stick + "." + std::string(button));
            continue;
        }
        if (const auto at = std::ranges::find(kFixed, button, &Fixed::button); at != std::end(kFixed)) {
            inputs.push_back(pad ? std::string(kPad) + std::string(at->source) : std::string(at->key));
            continue;
        }
        const std::string *value = pad ? pad_binding(*simple.pad, button) : key_binding(*simple.keys, button);
        if (value == nullptr || value->empty()) return {};
        inputs.push_back(pad ? std::string(kPad) + value->substr(0, value->find('+')) : *value); // there '+' joins alternatives
    }
    return inputs;
}

// An input that an action of the same moment uses no longer does what its simple button did.
bool ActionMenu::taken(const ActionInfo &action, const std::vector<std::string> &inputs) const {
    if (!action.command.empty() && own(action.id) != nullptr) return true; // the chat's own key goes once it has bindings
    return std::ranges::any_of(actions_, [&](const ActionInfo &other) {
        if ((action.when & other.when) == 0 || other.id == action.base || (other.weapon != kAnyWeapon && other.weapon != action.weapon)) return false;
        return std::ranges::any_of(bindings(other).list, [&](const ActionBinding &b) {
            return std::ranges::any_of(b.inputs, [&](const std::string &i) { return std::ranges::find(inputs, i) != inputs.end(); });
        });
    });
}

void ActionMenu::put(const ActionInfo &action, std::vector<ActionBinding> list) {
    const bool stands_in = !action.base.empty() && own(action.base) != nullptr;
    const auto at = std::ranges::find(map_, action.id, &ActionBindings::id);
    if (list.empty() && !stands_in) { // one emptied that would take its base's again stays, with nothing
        if (at != map_.end()) map_.erase(at);
    } else if (at != map_.end()) {
        at->list = std::move(list);
    } else {
        map_.push_back({std::string(action.id), std::move(list)});
    }
    change_ = changed_ = true;
}

// The keys of every action, from the list. The controller's and the screen's stay.
std::vector<ActionBindings> ActionMenu::keyboard_layout() const {
    std::vector<ActionBindings> out;
    for (const ActionInfo &a : actions_) {
        std::vector<ActionBinding> list = parse_bindings(a.preset);
        if (const auto *mine = own(a.id)) {
            std::ranges::copy_if(*mine, std::back_inserter(list), [](const ActionBinding &b) { return device_of(b) != Device::Keys; });
        }
        if (!list.empty()) out.push_back({std::string(a.id), std::move(list)});
    }
    return out;
}

bool ActionMenu::take_change() { return std::exchange(change_, false); }

// ---------------------------------------------------------------- the page

Page::Cell ActionMenu::cell(std::size_t index, const Simple &simple, Device device) const {
    const ActionInfo &a = actions_[index];
    const int first = kAction + static_cast<int>(index) * kEach;
    const Shown shown = bindings(a);
    Page::Cell out;
    if (device == Device::Touch) {
        out.toggle = first + kOnScreen;
        out.on = std::ranges::any_of(shown.list, [](const ActionBinding &b) { return device_of(b) == Device::Touch; });
        return out;
    }
    if (const std::vector<std::string> inputs = simple_inputs(a, simple, device); !inputs.empty() && !taken(a, inputs)) {
        Page::Bind b;
        b.text = inputs_label(inputs);
        out.binds.push_back(std::move(b));
    }
    for (std::size_t i = 0; i < shown.list.size() && i < kMost; ++i) {
        const ActionBinding &binding = shown.list[i];
        if (device_of(binding) != device) continue;
        const ActionInfo *other = clash(a, binding);
        Page::Bind b;
        b.text = inputs_label(binding.inputs);
        if (binding.mode != Mode::Press) b.mode = kModeNames[static_cast<std::size_t>(binding.mode)];
        b.tip = other != nullptr ? "Also bound to " + std::string(other->label) : shown.inherited ? "From All weapons" : "Change how it works";
        b.id = first + kMode + static_cast<int>(i);
        b.remove = first + kRemove + static_cast<int>(i);
        b.inherited = shown.inherited;
        b.both = other != nullptr;
        out.binds.push_back(std::move(b));
    }
    out.add = first + (device == Device::Pad ? kAddButton : kAddKey);
    if (listen_ == static_cast<int>(index) && listen_device_ == device) out.asking = device == Device::Pad ? "Press a button" : "Press a key or click";
    return out;
}

Row ActionMenu::action_row(std::size_t index, const Simple &simple) const {
    const ActionInfo &a = actions_[index];
    Row row;
    row.kind = Row::Kind::Action;
    row.label = a.label;
    const std::vector<std::string_view> buttons = action_buttons(game_, a);
    // With the PSP's controls on, a PS2 game's own buttons for these are others.
    const auto psp = std::ranges::find(simple.camera, "pspControls", &Camera::setting);
    const bool moved = psp != simple.camera.end() && psp->item.value != 0 &&
                       (a.tab == "weapon" || a.id == "items.map" || a.id == "items.chat" ||
                        std::ranges::any_of(buttons, [](std::string_view b) { return b.starts_with("right_") && b != "right_shoulder"; }));
    if (!moved) {
        for (const std::string_view name : buttons) row.detail += (row.detail.empty() ? "" : " + ") + button_label(game_, name);
    }
    if (!a.base.empty() && own(a.id) != nullptr && own(a.base) != nullptr) {
        row.link = "Same as All weapons";
        row.link_id = kAction + static_cast<int>(index) * kEach + kSameAsAll;
    }
    for (const Device d : devices()) row.cells.push_back(cell(index, simple, d));
    return row;
}

void ActionMenu::add_buttons(Page &page, const Simple &simple) const {
    page.actions = false;
    const bool n3ds = game_ == "mh4u" || game_ == "mh3u", ps2 = game_ == "mhdos", wiiu = game_ == "mh3u_wiiu";
    const auto setting = [&](std::string label, std::string detail, Control control = Control::None, int id = 0) -> Row & {
        Row row;
        row.label = std::move(label);
        row.detail = std::move(detail);
        row.control = control;
        row.id = id;
        page.rows.push_back(std::move(row));
        return page.rows.back();
    };
    // A PS2 game with the PSP's buttons as a choice.
    if (const auto psp = std::ranges::find(simple.camera, "pspControls", &Camera::setting); psp != simple.camera.end()) {
        setting("PSP controls", psp->item.detail, Control::Switch, psp->item.id).value = psp->item.value;
    }
    if (kAndroid && !phone_pad_ && available()) {
        setting("The game's buttons", "Move, resize, separate and lock them with Edit touch controls, in this menu's Game section. The actions you put on the screen are moved there too.");
        return;
    }
    Row &device = setting("Edit the controls of", "Keyboard and controller can be used at the same time.", Control::Segments, kDevice);
    device.options = {"Keyboard", "Controller"};
    device.value = controller_ ? 1 : 0;
    if (n3ds) setting("Quest controls", controller_ ? "Kick: click the left stick. Target camera: click the right stick." : "Kick: F. Target camera: T.");
    if (controller_) {
        setting("Controller", simple.pad_connected ? "Select an action, then press a controller button. Backspace clears it; Esc cancels."
                                                   : "No controller detected. Connect a controller and press any button.",
                Control::Button, simple.restore_pad).options = {"Restore defaults"};
    } else {
        setting("Keyboard", "Select an action, then press a key. Backspace clears it; Esc cancels.", Control::Button, simple.restore_keys).options = {"Restore defaults"};
    }
    struct Button {
        std::string_view id, name, ps2, n3ds;
    };
    struct Group {
        std::string_view title;
        std::vector<Button> buttons;
    };
    static const std::vector<Group> kGroups = {
        {"Face buttons", {{"south", "Cross", "", "B"}, {"east", "Circle", "", "A"}, {"west", "Square", "", "Y"}, {"north", "Triangle", "", "X"}}},
        {"Shoulders", {{"left_shoulder", "L", "L1", ""}, {"right_shoulder", "R", "R1", ""}}},
        {"Menu", {{"start", "Start", "", ""}, {"select", "Select", "", ""}}},
        {"D-pad", {{"up", "Up", "", ""}, {"down", "Down", "", ""}, {"left", "Left", "", ""}, {"right", "Right", "", ""}}},
        {"Analog stick", {{"stick_up", "Forward", "", ""}, {"stick_down", "Back", "", ""}, {"stick_left", "Left", "", ""}, {"stick_right", "Right", "", ""}}},
    };
    for (const Group &group : kGroups) {
        if (controller_ && &group == &kGroups.back()) break; // one choice there, not four buttons
        Row &row = setting(n3ds && &group == &kGroups.back() ? "Circle Pad" : std::string(group.title), "", Control::Caps);
        for (const Button &b : group.buttons) {
            Page::Cap cap;
            cap.name = ps2 && !b.ps2.empty() ? b.ps2 : wiiu && b.id == "start" ? "+" : wiiu && b.id == "select" ? "\xE2\x88\x92" : (n3ds || wiiu) && !b.n3ds.empty() ? b.n3ds : b.name;
            const std::string *value = nullptr;
            if (controller_) {
                cap.id = simple.pad_base + static_cast<int>(std::ranges::find(kPadActions, b.id) - std::begin(kPadActions));
                value = simple.pad != nullptr ? pad_binding(*simple.pad, b.id) : nullptr;
            } else {
                cap.id = simple.key_base + static_cast<int>(std::ranges::find(kKeyActions, b.id) - std::begin(kKeyActions));
                value = simple.keys != nullptr ? key_binding(*simple.keys, b.id) : nullptr;
            }
            const std::string bound = value != nullptr ? *value : std::string();
            cap.asking = simple.asking == cap.id;
            cap.unset = bound.empty();
            cap.key = cap.asking ? (controller_ ? "Press a button\xE2\x80\xA6" : "Press a key or click\xE2\x80\xA6") : controller_ ? pad_label(bound) : key_label(bound);
            row.caps.push_back(std::move(cap));
        }
    }
    if (controller_) {
        Row &stick = setting(n3ds ? "Circle Pad" : "Analog stick", n3ds ? "Stick used as the Circle Pad. The right stick also turns the camera." : "Stick used to move the character.",
                             Control::Segments, simple.stick);
        stick.options = {"Left stick", "Right stick", "None"};
        const std::string now = simple.pad != nullptr ? simple.pad->stick : "left";
        stick.value = now == "left" ? 0 : now == "right" ? 1 : 2;
    }
    if (ps2) {
        setting("Also", kAndroid ? "L2, R2, L3 and R3 are on the screen. Drag on the right half of the screen for the right stick. On a controller, the triggers and stick clicks."
                                 : "Z and C are L2 and R2, F and T are L3 and R3, and the numeric keypad is the right stick. Esc opens the menu. On a controller, the triggers and stick clicks.");
    }
    if (wiiu) {
        setting("Also", "Z and C are ZL and ZR, F and T click the sticks, and the numeric keypad is the right stick. Esc opens the menu. Left click touches the GamePad; hold the right button to turn the camera. On a controller, the triggers and stick clicks.");
    }
    if (n3ds) setting("Also", "F kicks, T works the target camera, P pauses, Esc opens the menu. Left click touches the touch screen; hold the right button to turn the camera.");
}

void ActionMenu::add_camera(Page &page, const Simple &simple) const {
    struct Words {
        std::string_view setting;
        std::string label, detail;
    };
    const Words words[] = {
        {"analogCamera", "Analog camera", "The right stick moves the camera and the aim of ranged weapons in proportion to how far it is pushed."},
        {"analogCameraTurnSpeed", "Analog camera turn speed", "Turn speed at full stick deflection. 100% matches the D-pad."},
        {"analogCameraTiltSpeed", "Analog camera tilt speed", "Tilt speed at full stick deflection."},
        {"analogAimSpeed", "Analog aim speed", "Aiming speed at full stick deflection. 100% matches the D-pad."},
        {"mouseCamera", kAndroid ? "Touch camera" : "Mouse camera",
         kAndroid ? "Drag on the right side of the screen to turn the camera and to aim ranged weapons."
                  : "The mouse controls the camera and the aim of ranged weapons. Press Esc to release the mouse."},
        {"mouseCameraSpeed", kAndroid ? "Touch sensitivity" : "Mouse sensitivity", kAndroid ? "Camera sensitivity to touch." : "Camera sensitivity to mouse movement."},
    };
    bool heading = false;
    for (const Words &w : words) {
        const auto at = std::ranges::find(simple.camera, w.setting, &Camera::setting);
        if (at == simple.camera.end()) continue;
        if (!std::exchange(heading, true)) {
            Row title;
            title.kind = Row::Kind::Heading;
            title.label = kAndroid ? "Right stick and touch" : "Right stick and mouse";
            page.rows.push_back(std::move(title));
        }
        const overlay::MenuItem &item = at->item;
        Row row;
        row.label = w.label;
        row.detail = w.detail;
        row.control = item.kind == overlay::MenuItem::Kind::Slider ? Control::Slider : Control::Switch;
        row.id = item.id;
        row.value = item.value;
        row.min = item.min;
        row.max = item.max;
        row.step = item.step;
        row.enabled = item.enabled;
        page.rows.push_back(std::move(row));
    }
}

std::string ActionMenu::short_name(const std::string &game) {
    constexpr std::string_view kLong = "Monster Hunter ";
    return game.starts_with(kLong) ? "MH: " + game.substr(kLong.size()) : game;
}

// The camera's options have their tab even in a game without actions for it.
std::vector<std::string_view> ActionMenu::shown_tabs(const std::vector<Camera> &camera) const {
    std::vector<std::string_view> tabs = tabs_;
    const auto turns = [](const Camera &c) { return c.setting == "analogCamera" || c.setting == "mouseCameraSpeed"; };
    if (std::ranges::any_of(camera, turns) && std::ranges::find(tabs, "camera") == tabs.end()) {
        tabs.insert(std::ranges::find_if(tabs, [](std::string_view t) { return t == "village" || t == "menu"; }), "camera");
    }
    return tabs;
}

std::shared_ptr<const Page> ActionMenu::page(const Simple &simple) const {
    auto out = std::make_shared<Page>();
    Page &p = *out;
    p.game = short_name(simple.game);
    const std::vector<std::string_view> tabs = shown_tabs(simple.camera);
    const std::string search = lower(search_);
    const std::string_view tab = std::ranges::find(tabs, tab_) != tabs.end() ? tab_ : tabs.front();
    p.tab_id = kTab;
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        p.tabs.push_back(tab_name(tabs[i]));
        if (tabs[i] == tab && search.empty()) p.tab = static_cast<int>(i);
    }
    if (available()) {
        if (kAndroid) {
            p.devices = {"Touch", "Controller"};
            p.device_id = kPhone;
            p.device = phone_pad_ ? 1 : 0;
        }
        p.search_id = kSearch;
        p.search = search_;
        p.typing = typing_;
        std::vector<ActionBindings> preset;
        for (const ActionInfo &a : actions_) {
            if (!a.preset.empty()) preset.push_back({std::string(a.id), parse_bindings(a.preset)});
        }
        const bool original = map_.empty(), keyboard = !original && std::ranges::is_permutation(map_, preset);
        if (!original && !keyboard) p.top_note = "Your own layout";
        p.layouts.push_back({"Original", kOriginal, original});
        if (!kAndroid) p.layouts.push_back({"Keyboard and mouse", kKeyboard, keyboard});
    }

    std::string last;
    const auto show = [&](auto &&wanted, bool headings) {
        p.columns = {"Action"};
        for (const Device d : devices()) p.columns.emplace_back(d == Device::Keys ? "Keyboard and mouse" : d == Device::Pad ? "Controller" : "On the screen");
        bool any = false;
        for (std::size_t i = 0; i < actions_.size(); ++i) {
            const ActionInfo &a = actions_[i];
            if (!wanted(a)) continue;
            any = true;
            std::string heading(a.group);
            if (!search.empty()) heading = tab_name(a.tab) + (a.tab == "weapon" ? " \xC2\xB7 " + std::string(a.group) : "");
            if (headings && heading != last) {
                Row row;
                row.kind = Row::Kind::Heading;
                row.label = heading;
                p.rows.push_back(std::move(row));
            }
            last = heading;
            p.rows.push_back(action_row(i, simple));
        }
        if (any) return;
        Row row;
        row.kind = Row::Kind::Empty;
        row.label = "No action has that name.";
        p.rows.push_back(std::move(row));
    };
    if (!search.empty()) {
        show([&](const ActionInfo &a) { return lower(std::string(a.label) + " " + std::string(a.group)).find(search) != std::string::npos; }, true);
    } else if (tab == "buttons") {
        add_buttons(p, simple);
    } else if (tab == "weapon") {
        const std::vector<int> known = weapons();
        p.weapon_id = kWeapon;
        p.weapons.push_back({weapon_name(kAnyWeapon), 0});
        for (const int w : known) {
            if (w == weapon_) p.weapon = static_cast<int>(p.weapons.size());
            p.weapons.push_back({weapon_name(w), own_count(w)});
        }
        p.bar = weapon_name(weapon_);
        p.bar_detail = weapon_ == kAnyWeapon ? "What every weapon starts from." : "In use whenever the hunter carries it.";
        if (weapon_ != kAnyWeapon) {
            p.bar_button = "Copy to\xE2\x80\xA6";
            p.bar_id = kCopyOpen;
            if (copying_) {
                p.copy_id = kCopyTo;
                p.copies.emplace_back("Every weapon");
                for (const int w : known) {
                    if (w != weapon_) p.copies.push_back(weapon_name(w));
                }
            }
        }
        show([&](const ActionInfo &a) { return a.tab == "weapon" && a.weapon == weapon_; }, false);
    } else {
        if (available()) show([&](const ActionInfo &a) { return a.tab == tab; }, true);
        if (tab == "camera") add_camera(p, simple);
    }

    p.note = note_.text;
    p.warn = note_.warn;
    if (p.note.empty()) {
        p.note = kAndroid && !phone_pad_ ? "An action on the screen has a button of its own, there only while you can use it. Edit touch controls moves it."
                                         : "Dashed ones come from Buttons or All weapons. Click one of yours to change it to hold, double tap or on and off. Hold several and let go to bind them together.";
    }
    if (note_.undo) p.links.push_back({"Undo", kUndo, false});
    if (note_.free >= 0) p.links.push_back({"Remove it from " + std::string(actions_[static_cast<std::size_t>(note_.free)].label), kFree, false});
    return out;
}

// ---------------------------------------------------------------- the player

void ActionMenu::replace_all(std::vector<ActionBindings> map, std::string text, const std::vector<Camera> &camera) {
    const auto on = [&](std::string_view setting) {
        const auto at = std::ranges::find(camera, setting, &Camera::setting);
        return at != camera.end() && at->item.value != 0;
    };
    undo_map_ = std::exchange(map_, std::move(map));
    undo_camera_ = {on("analogCamera"), on("mouseCamera")};
    change_ = changed_ = true;
    note_ = {};
    note_.text = std::move(text);
    note_.undo = true;
}

// One weapon's bindings for others: by the part they play, as each has its own moves.
void ActionMenu::copy_to(const std::vector<int> &to) {
    const std::vector<ActionBindings> from = map_;
    for (const ActionInfo &source : actions_) {
        if (source.weapon != weapon_) continue;
        const auto mine = std::ranges::find(from, source.id, &ActionBindings::id);
        for (const ActionInfo &target : actions_) {
            if (std::ranges::find(to, target.weapon) == to.end() || role(target) != role(source)) continue;
            std::erase_if(map_, [&](const ActionBindings &b) { return b.id == target.id; });
            if (mine != from.end()) map_.push_back({std::string(target.id), mine->list});
        }
    }
}

void ActionMenu::handle(const overlay::Menu::Event &e, const std::vector<Camera> &camera) {
    using EventKind = overlay::Menu::Event::Kind;
    if (e.kind != EventKind::Activated && e.kind != EventKind::Changed) return;
    if (e.id == kSearch) {
        typing_ = !typing_;
        return;
    }
    typing_ = false;
    if (e.id == kCopyOpen) {
        copying_ = !copying_;
        return;
    }
    const Note note = std::exchange(note_, {});
    const auto at = static_cast<std::size_t>(std::max(e.value, 0));
    switch (e.id) {
    case kTab: {
        const std::vector<std::string_view> tabs = shown_tabs(camera);
        if (at < tabs.size()) tab_ = tabs[at];
        search_.clear();
        copying_ = false;
        return;
    }
    case kWeapon: {
        const std::vector<int> known = weapons();
        weapon_ = at == 0 || at > known.size() ? kAnyWeapon : known[at - 1];
        copying_ = false;
        return;
    }
    case kDevice: controller_ = e.value == 1; return;
    case kPhone: phone_pad_ = e.value == 1; return;
    case kOriginal: replace_all({}, "Only the simple buttons are in use.", camera); return;
    case kKeyboard:
        replace_all(keyboard_layout(), "Keyboard and mouse layout in use. The mouse turns the camera.", camera);
        camera_ = CameraChoice{undo_camera_.analog, true}; // the controller's stays as it is
        return;
    case kCopyTo: {
        std::vector<int> to;
        for (const int w : weapons()) {
            if (w != weapon_) to.push_back(w);
        }
        copying_ = false;
        if (at > to.size()) return;
        if (at > 0) to = {to[at - 1]};
        const std::vector<ActionBindings> before = map_;
        copy_to(to);
        std::vector<ActionBindings> after = std::exchange(map_, before);
        replace_all(std::move(after), weapon_name(weapon_) + " copied to " + (at == 0 ? "every weapon" : weapon_name(to.front())) + ", for the actions they share.", camera);
        return;
    }
    case kUndo:
        if (!note.undo) return;
        map_ = std::move(undo_map_);
        camera_ = undo_camera_;
        change_ = changed_ = true;
        return;
    case kFree: {
        if (note.free < 0) return;
        const ActionInfo &a = actions_[static_cast<std::size_t>(note.free)];
        std::vector<ActionBinding> list = bindings(a).list;
        std::erase_if(list, [&](const ActionBinding &b) { return same_inputs(b.inputs, note.inputs); });
        put(a, std::move(list));
        return;
    }
    default: break;
    }
    const int index = (e.id - kAction) / kEach, part = (e.id - kAction) % kEach;
    if (e.id < kAction || index >= static_cast<int>(actions_.size())) return;
    const ActionInfo &a = actions_[static_cast<std::size_t>(index)];
    std::vector<ActionBinding> list = bindings(a).list;
    if (part == kSameAsAll) {
        std::erase_if(map_, [&](const ActionBindings &b) { return b.id == a.id; });
        change_ = changed_ = true;
    } else if (part == kOnScreen) {
        std::erase_if(list, [](const ActionBinding &b) { return device_of(b) == Device::Touch; });
        if (e.value != 0) list.push_back({{std::string(TouchButtons::kPrefix) + std::string(a.id)}, Mode::Press});
        put(a, std::move(list));
    } else if (part == kAddKey || part == kAddButton) {
        listen_ = index;
        listen_device_ = part == kAddButton ? Device::Pad : Device::Keys;
        started_ = false;
    } else if (part >= kRemove) {
        if (part - kRemove >= static_cast<int>(list.size())) return;
        list.erase(list.begin() + (part - kRemove));
        put(a, std::move(list));
    } else if (part >= kMode) {
        if (part - kMode >= static_cast<int>(list.size())) return;
        ActionBinding &b = list[static_cast<std::size_t>(part - kMode)];
        const std::size_t next = (static_cast<std::size_t>(b.mode) + 1) % std::size(kModeNames);
        b.mode = static_cast<Mode>(next);
        note_.text = inputs_label(b.inputs) + " works by " + std::string(kModeWorks[next]) + ": " + std::string(a.label) + ".";
        put(a, std::move(list));
    }
}

bool ActionMenu::type(const KeyEvent &event) {
    using K = KeyEvent::Kind;
    switch (event.kind) {
    case K::Text:
        if (search_.size() + event.text.size() > 40) return false;
        search_ += event.text;
        if (search_ == " ") search_.clear();
        return true;
    case K::Backspace:
        if (search_.empty()) return false;
        while (search_.size() > 1 && (static_cast<unsigned char>(search_.back()) & 0xC0) == 0x80) search_.pop_back();
        search_.pop_back();
        return true;
    case K::Escape: search_.clear(); [[fallthrough]];
    case K::Enter:
    case K::Up:
    case K::Down: typing_ = false; return true;
    default: return false;
    }
}

void ActionMenu::add(std::vector<std::string> inputs) {
    if (listen_ < 0 || inputs.empty()) return;
    const ActionInfo &a = actions_[static_cast<std::size_t>(listen_)];
    std::vector<ActionBinding> list = bindings(a).list;
    const std::string name = inputs_label(inputs);
    note_ = {};
    if (std::ranges::any_of(list, [&](const ActionBinding &b) { return same_inputs(b.inputs, inputs); })) {
        note_.text = name + " is already there.";
        return;
    }
    const ActionBinding binding{std::move(inputs), Mode::Press};
    if (const ActionInfo *other = clash(a, binding)) {
        note_.text = name + " is also bound to " + std::string(other->label) + ". It does both.";
        note_.warn = true;
        note_.free = static_cast<int>(other - actions_.data());
        note_.inputs = binding.inputs;
    } else {
        note_.text = name + " added to " + std::string(a.label) + ".";
    }
    list.push_back(binding);
    put(a, std::move(list));
}

bool ActionMenu::capture(SdlHost &host) {
    const auto mouse = host.take_mouse_events();
    if (!std::exchange(started_, true)) {
        held_.clear();
        host.set_capture(true, true);
        return false;
    }
    const bool pad = listen_device_ == Device::Pad;
    bool said = false;
    for (const CapturedInput &c : host.take_captured()) {
        if (!c.pad && c.name == "Escape") {
            note_ = {};
            cancel(host);
            return true;
        }
        if (c.pad && c.name == "guide") continue; // it opens this menu
        if (c.pad != pad) {
            if (pad && c.name.starts_with("Mouse")) { // a click elsewhere gives up
                cancel(host);
                return true;
            }
            continue;
        }
        if (c.name == "F11") {
            note_ = {};
            note_.text = "F11 is kept by the game: it switches fullscreen.";
            note_.warn = said = true;
            continue;
        }
        std::string name = pad ? std::string(kPad) + c.name : c.name;
        const bool turned = wheel(name);
        if (held_.size() < kMostInputs && std::ranges::find(held_, name) == held_.end()) held_.push_back(std::move(name));
        if (turned) { // there is no letting go of the wheel
            finish(host);
            return true;
        }
    }
    if (!held_.empty() && !std::ranges::all_of(held_, [&](const std::string &name) { return host.holds(name); })) {
        finish(host);
        return true;
    }
    // Android: a tap gives up.
    if (std::ranges::any_of(mouse, [](const MouseEvent &m) { return m.touch && m.kind == MouseEvent::Kind::Down; })) {
        cancel(host);
        return true;
    }
    return said;
}

void ActionMenu::finish(SdlHost &host) {
    add(std::exchange(held_, {}));
    cancel(host);
}

void ActionMenu::cancel(SdlHost &host) {
    if (!capturing()) return;
    listen_ = -1;
    started_ = false;
    held_.clear();
    host.set_capture(false);
}

} // namespace mhf::host
