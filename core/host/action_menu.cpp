#include "host/action_menu.hpp"

#include "host/game_actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
#include "host/sdl_host.hpp"
#include "host/touch_buttons.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace mhf::host {
namespace {

using Item = overlay::MenuItem;
using Kind = Item::Kind;
using Mode = ActionBinding::Mode;

enum Id { kSection = ActionMenu::kFirstId, kWeapon, kAdd, kSameAsAll, kOnScreen, kLayout, kModes = ActionMenu::kFirstId + 100, kRemove = ActionMenu::kFirstId + 200, kAction = ActionMenu::kFirstId + 1000 };

constexpr std::pair<std::string_view, std::string_view> kTabs[] = {{"hunt", "Hunting"}, {"weapon", "Weapons"}, {"items", "Items"},
                                                                   {"camera", "Camera"}, {"village", "Village"}, {"menu", "Menus"}};
constexpr std::string_view kModeNames[] = {"Press", "Hold", "Double tap", "On and off"}; // by ActionBinding::Mode

constexpr std::string_view kPad = "pad.";
bool on_pad(std::string_view input) { return input.starts_with(kPad); }
bool on_touch(std::string_view input) { return input.starts_with(TouchButtons::kPrefix); }
bool wheel(std::string_view input) { return input == "WheelUp" || input == "WheelDown"; }

Item item(Kind kind, int id, std::string label, int value = 0) {
    Item i;
    i.kind = kind;
    i.id = id;
    i.label = std::move(label);
    i.value = value;
    return i;
}

std::string inputs_label(const std::vector<std::string> &inputs) {
    std::string out;
    for (const std::string &input : inputs) {
        if (!out.empty()) out += " + ";
        out += on_touch(input) ? "On screen" : on_pad(input) ? pad_label(std::string_view(input).substr(kPad.size())) : key_label(input);
    }
    return out;
}

bool same_inputs(const std::vector<std::string> &a, const std::vector<std::string> &b) { return std::ranges::is_permutation(a, b); }

} // namespace

void ActionMenu::set(std::string_view game, std::vector<ActionBindings> map) {
    game_ = game;
    actions_ = game_actions(game);
    map_ = std::move(map);
    tabs_.clear();
    for (const auto &[id, name] : kTabs) {
        if (std::ranges::find(actions_, id, &ActionInfo::tab) != actions_.end()) tabs_.push_back(id);
    }
}

void ActionMenu::open(const ActionState &state) {
    note_.clear();
    const std::vector<int> known = weapons();
    if ((state.now & when::kQuest) != 0 && std::ranges::find(known, state.weapon) != known.end() && weapon_ != state.weapon) {
        weapon_ = state.weapon;
        open_ = -1;
    }
    if (std::exchange(visited_, true)) return;
    const std::string_view first = (state.now & when::kDrawn) != 0 ? "weapon" : (state.now & when::kVillage) != 0 ? "village" : "hunt";
    if (std::ranges::find(tabs_, first) != tabs_.end()) tab_ = first;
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
            std::ranges::copy_if(*mine, std::back_inserter(list), [](const ActionBinding &b) { return on_pad(b.inputs.front()) || on_touch(b.inputs.front()); });
        }
        if (!list.empty()) out.push_back({std::string(a.id), std::move(list)});
    }
    return out;
}

bool ActionMenu::take_mouse_layout() { return std::exchange(mouse_layout_, false); }

bool ActionMenu::take_change() { return std::exchange(change_, false); }

std::string ActionMenu::subtitle() const {
    return "Select an action to change its keys and buttons. They come before the ones in Buttons.";
}

overlay::MenuItem ActionMenu::section() const {
    Item i = item(Kind::Choice, kSection, "Show");
    i.options.emplace_back("Buttons");
    for (std::size_t t = 0; t < tabs_.size(); ++t) {
        i.options.emplace_back(std::ranges::find(kTabs, tabs_[t], &std::pair<std::string_view, std::string_view>::first)->second);
        if (tabs_[t] == tab_) i.value = static_cast<int>(t) + 1;
    }
    return i;
}

void ActionMenu::add_action(std::vector<Item> &rows, std::size_t index) const {
    const ActionInfo &a = actions_[index];
    const Shown shown = bindings(a);
    Item row = item(Kind::Binding, kAction + static_cast<int>(index), std::string(a.label));
    std::string buttons;
    for (const std::string_view name : action_buttons(game_, a)) buttons += (buttons.empty() ? "" : " + ") + button_label(game_, name);
    if (!buttons.empty()) row.detail = "In the game: " + buttons;
    constexpr std::size_t kNamed = 2;
    for (std::size_t i = 0; i < shown.list.size() && i < kNamed; ++i) row.text += (i != 0 ? "  or  " : "") + inputs_label(shown.list[i].inputs);
    if (shown.list.size() > kNamed) row.text += "  and " + std::to_string(shown.list.size() - kNamed) + " more";
    if (shown.list.empty()) row.text = "Add";
    const bool first = capturing_ && open_ == static_cast<int>(index) && shown.list.empty(); // its first one: the row itself waits
    if (first) row.value = 1;
    rows.push_back(std::move(row));
    if (open_ != static_cast<int>(index)) return;

    if (shown.inherited) rows.push_back(item(Kind::Info, 0, "These are the ones of All weapons. A change here is for the " + std::string(a.group) + " only."));
    for (std::size_t i = 0; i < shown.list.size(); ++i) {
        const ActionBinding &b = shown.list[i];
        if (on_touch(b.inputs.front())) continue;
        const std::string name = inputs_label(b.inputs);
        Item mode = item(Kind::Choice, kModes + static_cast<int>(i), name, static_cast<int>(b.mode));
        mode.options.assign(std::begin(kModeNames), std::end(kModeNames));
        if (const ActionInfo *other = clash(a, b)) mode.detail = "Also bound to " + std::string(other->label) + ".";
        rows.push_back(std::move(mode));
        Item remove = item(Kind::Button, kRemove + static_cast<int>(i), "Remove " + name);
        remove.danger = true;
        rows.push_back(std::move(remove));
    }
#if defined(__ANDROID__)
    Item touch = item(Kind::Toggle, kOnScreen, "Button on the screen", std::ranges::any_of(shown.list, [](const ActionBinding &b) { return on_touch(b.inputs.front()); }) ? 1 : 0);
    touch.detail = "Shown only while the action can be used. Edit touch controls moves it.";
    rows.push_back(std::move(touch));
#endif
    if (shown.list.size() < kMostBindings) {
        Item add = item(Kind::Binding, kAdd, "New key or button", capturing_ && !first ? 1 : 0);
        add.detail = "Hold several and let go to bind them together.";
        add.text = "Add";
        rows.push_back(std::move(add));
    }
    if (!a.base.empty() && own(a.id) != nullptr) rows.push_back(item(Kind::Button, kSameAsAll, "Same as All weapons"));
    if (!note_.empty()) rows.push_back(item(Kind::Info, 0, note_));
}

std::vector<overlay::MenuItem> ActionMenu::rows() const {
    std::vector<Item> out;
    const bool by_weapon = tab_ == "weapon";
    if (by_weapon) {
        Item choice = item(Kind::Choice, kWeapon, "Weapon");
        choice.options.push_back(weapon_name(kAnyWeapon));
        for (const int w : weapons()) {
            if (w == weapon_) choice.value = static_cast<int>(choice.options.size());
            choice.options.push_back(weapon_name(w));
        }
        out.push_back(std::move(choice));
    }
    std::string_view group;
    for (std::size_t i = 0; i < actions_.size(); ++i) {
        const ActionInfo &a = actions_[i];
        if (a.tab != tab_ || (by_weapon && a.weapon != weapon_)) continue;
        if (a.group != group) out.push_back(item(Kind::Heading, 0, std::string(a.group)));
        group = a.group;
        add_action(out, i);
    }
#if !defined(__ANDROID__) // a phone has no keyboard to lay out
    out.push_back(item(Kind::Heading, 0, "Every action"));
    Item layout = item(Kind::Choice, kLayout, "Layout");
    layout.detail = "Original leaves the actions empty.";
    layout.options = {"Original", "Keyboard and mouse"};
    const std::string now = format_action_map(map_);
    const bool own = !map_.empty() && now != format_action_map(keyboard_layout());
    layout.value = own ? 2 : map_.empty() ? 0 : 1;
    if (own || !own_layout_.empty()) layout.options.emplace_back("Yours");
    out.push_back(std::move(layout));
#endif
    return out;
}

void ActionMenu::handle(const overlay::Menu::Event &e) {
    using EventKind = overlay::Menu::Event::Kind;
    if (e.kind != EventKind::Activated && e.kind != EventKind::Changed) return;
    note_.clear();
    if (e.id == kSection) {
        const auto at = static_cast<std::size_t>(std::max(e.value, 0));
        tab_ = at == 0 || at > tabs_.size() ? std::string_view{} : tabs_[at - 1];
        open_ = -1;
        return;
    }
    if (e.id == kWeapon) {
        const std::vector<int> known = weapons();
        const auto at = static_cast<std::size_t>(std::max(e.value, 0));
        weapon_ = at == 0 || at > known.size() ? kAnyWeapon : known[at - 1];
        open_ = -1;
        return;
    }
    if (e.id >= kAction) {
        const int index = e.id - kAction;
        open_ = index == open_ || index >= static_cast<int>(actions_.size()) ? -1 : index;
#if !defined(__ANDROID__) // where there may be no key to press
        if (open_ >= 0 && bindings(actions_[static_cast<std::size_t>(open_)]).list.empty()) {
            capturing_ = true;
            started_ = false;
        }
#endif
        return;
    }
    if (e.id == kLayout) {
        const std::vector<ActionBindings> keyboard = keyboard_layout();
        if (!map_.empty() && format_action_map(map_) != format_action_map(keyboard)) own_layout_ = map_;
        if (e.value == 2 && own_layout_.empty()) return;
        map_ = e.value == 0 ? std::vector<ActionBindings>{} : e.value == 1 ? keyboard : own_layout_;
        mouse_layout_ = e.value == 1;
        open_ = -1;
        change_ = changed_ = true;
        return;
    }
    if (open_ < 0) return;
    const ActionInfo &a = actions_[static_cast<std::size_t>(open_)];
    std::vector<ActionBinding> list = bindings(a).list;
    next_row_ = kAction + open_;
    if (e.id == kAdd) {
        capturing_ = true;
        started_ = false;
    } else if (e.id == kSameAsAll) {
        std::erase_if(map_, [&](const ActionBindings &b) { return b.id == a.id; });
        change_ = changed_ = true;
    } else if (e.id == kOnScreen) {
        std::erase_if(list, [](const ActionBinding &b) { return on_touch(b.inputs.front()); });
        if (e.value != 0) list.push_back({{std::string(TouchButtons::kPrefix) + std::string(a.id)}, Mode::Press});
        put(a, std::move(list));
    } else if (e.id >= kRemove && e.id < kRemove + static_cast<int>(list.size())) {
        list.erase(list.begin() + (e.id - kRemove));
        put(a, std::move(list));
    } else if (e.id >= kModes && e.id < kModes + static_cast<int>(list.size())) {
        list[static_cast<std::size_t>(e.id - kModes)].mode = static_cast<Mode>(std::clamp(e.value, 0, static_cast<int>(std::size(kModeNames)) - 1));
        put(a, std::move(list));
    }
}

void ActionMenu::add(std::vector<std::string> inputs) {
    if (open_ < 0 || inputs.empty()) return;
    const ActionInfo &a = actions_[static_cast<std::size_t>(open_)];
    std::vector<ActionBinding> list = bindings(a).list;
    const std::string name = inputs_label(inputs);
    if (std::ranges::any_of(list, [&](const ActionBinding &b) { return same_inputs(b.inputs, inputs); })) {
        note_ = name + " is already there.";
        return;
    }
    const ActionBinding binding{std::move(inputs), Mode::Press};
    if (const ActionInfo *other = clash(a, binding)) note_ = name + " is also bound to " + std::string(other->label) + ". It does both.";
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
    for (const CapturedInput &c : host.take_captured()) {
        if (!c.pad && c.name == "Escape") {
            cancel(host);
            return true;
        }
        if (!c.pad && c.name == "F11") continue; // fullscreen's
        std::string name = c.pad ? std::string(kPad) + c.name : c.name;
        // The first one says whether they are a controller's or the keyboard's and the mouse's.
        if (!held_.empty() && on_pad(held_.front()) != c.pad) continue;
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
    return false;
}

void ActionMenu::finish(SdlHost &host) {
    add(std::move(held_));
    cancel(host);
}

void ActionMenu::cancel(SdlHost &host) {
    if (!capturing_) return;
    capturing_ = started_ = false;
    held_.clear();
    host.set_capture(false);
}

} // namespace mhf::host
