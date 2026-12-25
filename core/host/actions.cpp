#include "host/actions.hpp"

#include <algorithm>
#include <utility>

namespace mhf::host {
namespace {

constexpr std::pair<std::string_view, ActionBinding::Mode> kModes[] = {
    {"hold", ActionBinding::Mode::Hold}, {"double", ActionBinding::Mode::Double}, {"toggle", ActionBinding::Mode::Toggle}};

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

template <typename F> void split(std::string_view text, char at, F &&part) {
    while (true) {
        const std::size_t end = text.find(at);
        part(trimmed(text.substr(0, end)));
        if (end == std::string_view::npos) return;
        text.remove_prefix(end + 1);
    }
}

bool wheel_input(std::string_view name) { return name == "WheelUp" || name == "WheelDown"; }

// Every input of `a` is in `b`, which has more.
bool part_of(const std::vector<std::uint32_t> &a, const std::vector<std::uint32_t> &b) {
    return a.size() < b.size() && std::ranges::all_of(a, [&](std::uint32_t i) { return std::ranges::find(b, i) != b.end(); });
}

} // namespace

std::vector<ActionBinding> parse_bindings(std::string_view text) {
    std::vector<ActionBinding> out;
    split(text, '|', [&](std::string_view one) {
        ActionBinding b;
        if (const std::size_t at = one.find('@'); at != std::string_view::npos) {
            for (const auto &[name, mode] : kModes) {
                if (trimmed(one.substr(at + 1)) == name) b.mode = mode;
            }
            one = one.substr(0, at);
        }
        split(one, '+', [&](std::string_view input) {
            if (!input.empty() && std::ranges::find(b.inputs, input) == b.inputs.end()) b.inputs.emplace_back(input);
        });
        if (!b.inputs.empty() && std::ranges::find(out, b) == out.end()) out.push_back(std::move(b));
    });
    return out;
}

std::string format_bindings(const std::vector<ActionBinding> &list) {
    std::string out;
    for (const ActionBinding &b : list) {
        if (b.inputs.empty()) continue;
        if (!out.empty()) out += '|';
        for (std::size_t i = 0; i < b.inputs.size(); ++i) out += (i != 0 ? "+" : "") + b.inputs[i];
        for (const auto &[name, mode] : kModes) {
            if (b.mode == mode) out.append("@").append(name);
        }
    }
    return out;
}

std::vector<ActionBindings> parse_action_map(std::string_view text) {
    std::vector<ActionBindings> out;
    split(text, ',', [&](std::string_view one) {
        const std::size_t equals = one.find('=');
        const std::string_view id = trimmed(one.substr(0, equals));
        if (id.empty() || equals == std::string_view::npos) return;
        std::vector<ActionBinding> list = parse_bindings(one.substr(equals + 1));
        const auto known = std::ranges::find(out, id, &ActionBindings::id);
        if (known != out.end()) known->list = std::move(list);
        else out.push_back({std::string(id), std::move(list)});
    });
    return out;
}

std::string format_action_map(const std::vector<ActionBindings> &map) {
    std::string out;
    for (const ActionBindings &a : map) {
        if (!out.empty()) out += ',';
        out += a.id + "=" + format_bindings(a.list);
    }
    return out;
}

void ActionMapper::set(std::span<const ActionInfo> actions, const std::vector<ActionBindings> &map) {
    actions_.assign(actions.begin(), actions.end());
    bindings_.clear();
    inputs_.clear();
    commands_.clear();
    for (std::uint32_t i = 0; i < actions_.size(); ++i) {
        auto own = std::ranges::find(map, actions_[i].id, &ActionBindings::id);
        if (own == map.end() && !actions_[i].base.empty()) own = std::ranges::find(map, actions_[i].base, &ActionBindings::id);
        if (own == map.end() || actions_[i].when == 0) continue;
        if (!actions_[i].command.empty()) commands_.push_back(actions_[i].command);
        for (const ActionBinding &given : own->list) {
            Binding b;
            b.action = i;
            b.mode = given.mode;
            for (const std::string &name : given.inputs) {
                auto at = std::ranges::find(inputs_, name);
                if (at == inputs_.end()) at = inputs_.insert(inputs_.end(), name);
                b.inputs.push_back(static_cast<std::uint32_t>(at - inputs_.begin()));
                b.wheel |= wheel_input(name);
            }
            bindings_.push_back(std::move(b));
        }
    }
    // A weapon's own action comes before one of every weapon: when it stands in for it, and when both use the same inputs.
    for (Binding &general : bindings_) {
        if (actions_[general.action].weapon != kAnyWeapon) continue;
        for (const ActionInfo &a : actions_) {
            if (a.weapon != kAnyWeapon && a.base == actions_[general.action].id) general.not_for.emplace_back(a.weapon, a.when);
        }
        for (const Binding &own : bindings_) {
            const ActionInfo &a = actions_[own.action];
            if (a.weapon != kAnyWeapon && (a.when & actions_[general.action].when) != 0 && std::ranges::is_permutation(own.inputs, general.inputs)) {
                general.not_for.emplace_back(a.weapon, a.when);
            }
        }
    }
    input_state_.assign(inputs_.size(), {});
    last_side_ = 0;
}

void ActionMapper::release() {
    down_since_ = {};
    for (Binding &b : bindings_) {
        b.active = b.toggled = b.doubled = false;
        b.steps = 0;
        b.pressed_until = b.last_press = 0;
        // What is still held stays held, so it starts nothing before it is let go.
    }
}

bool ActionMapper::exists(const Binding &b, const ActionState &state) const {
    const ActionInfo &a = actions_[b.action];
    if ((a.when & state.now) == 0) return false;
    // A weapon's own action takes the place of a general one only where it exists itself.
    if (a.weapon == kAnyWeapon) {
        return std::ranges::none_of(b.not_for, [&](const auto &own) { return own.first == state.weapon && (own.second & state.now) != 0; });
    }
    return a.weapon == state.weapon;
}

bool ActionMapper::uses(std::string_view input, const ActionState &state) const {
    return std::ranges::any_of(bindings_, [&](const Binding &b) {
        return exists(b, state) && std::ranges::any_of(b.inputs, [&](std::uint32_t i) { return inputs_[i] == input; });
    });
}

const ActionInfo *ActionMapper::action_of(std::string_view input, const ActionState &state) const {
    for (const Binding &b : bindings_) {
        if (b.inputs.size() == 1 && inputs_[b.inputs[0]] == input && exists(b, state)) return &actions_[b.action];
    }
    return nullptr;
}

bool ActionMapper::commands(std::string_view command) const { return std::ranges::find(commands_, command) != commands_.end(); }

ActionOutput ActionMapper::update(std::span<const int> down, const ActionState &state, std::uint64_t now) {
    // From a menu to the hunt, or the other way round, everything ends: the click that closed the menu is no attack.
    // Drawing or sheathing the weapon ends nothing, so a press that draws it can go on into the charge.
    const std::uint32_t side = (state.now & when::kQuest) != 0 ? when::kQuest : state.now;
    if (side != last_side_) release();
    last_side_ = side;

    const auto is_down = [&](std::uint32_t i) { return i < down.size() && down[i] > 0; };
    // An input belongs to the actions from the moment it goes down while a binding of its own exists, until it is let go.
    for (std::uint32_t i = 0; i < input_state_.size(); ++i) {
        Input &in = input_state_[i];
        const bool held = is_down(i);
        if (!held) in.claimed = false;
        else if (!in.down) {
            in.claimed = std::ranges::any_of(bindings_, [&](const Binding &b) {
                if (!exists(b, state) || std::ranges::find(b.inputs, i) == b.inputs.end()) return false;
                return std::ranges::all_of(b.inputs, [&](std::uint32_t k) { return k == i || is_down(k); });
            });
        }
        in.down = held;
    }

    // Which bindings are held whole; one that is a part of a longer one gives way to it (Shift + F is not F).
    std::vector<bool> whole(bindings_.size());
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        whole[i] = exists(bindings_[i], state) && std::ranges::all_of(bindings_[i].inputs, is_down);
    }
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        Binding &b = bindings_[i];
        const ActionInfo &action = actions_[b.action];
        bool held = std::ranges::all_of(b.inputs, is_down);
        bool hidden = false;
        for (std::size_t k = 0; held && k < bindings_.size(); ++k) hidden |= whole[k] && part_of(b.inputs, bindings_[k].inputs);
        if (hidden) held = false;
        const bool here = exists(b, state);

        if (b.wheel) {
            if (held && here) {
                int steps = 1 << 10;
                for (const std::uint32_t k : b.inputs) {
                    if (wheel_input(inputs_[k])) steps = std::min(steps, down[k]);
                }
                b.steps = std::min(b.steps + steps, 4); // a fast turn does not go on by itself for long
            }
            if (!here) b.steps = 0;
            if (b.steps > 0 && now >= b.again_from) {
                --b.steps;
                b.pressed_until = 0;
                b.since = now;
                b.active = true;
            } else {
                b.active = false;
            }
        } else {
            const bool pressed = held && !b.together;
            if (pressed && here) {
                b.doubled = b.last_press != 0 && now - b.last_press <= kDoubleUs;
                b.last_press = b.doubled ? 0 : now;
                b.since = now;
            }
            // Held since before this situation: only an action that lasts takes it up.
            const bool late = held && here && !pressed && !b.active && action.held;
            if (late && b.mode == ActionBinding::Mode::Press) b.since = now;
            b.together = held;
            switch (b.mode) {
            case ActionBinding::Mode::Press: b.active = held && (b.active || (here && (pressed || late))); break;
            case ActionBinding::Mode::Hold: b.active = held && (b.active || (here && b.since != 0 && now - b.since >= kHoldUs)); break;
            case ActionBinding::Mode::Double: b.active = held && (b.active || (here && pressed && b.doubled)); break;
            case ActionBinding::Mode::Toggle:
                if (pressed && here) b.toggled = !b.toggled;
                if (!here) b.toggled = false;
                b.active = b.toggled;
                break;
            }
            if (!held) b.since = 0;
        }
    }

    // What they press. Buttons that go with others wait for those to be down; none is let go at once.
    ActionOutput out;
    const bool pressing = std::ranges::any_of(bindings_, [](const Binding &b) { return b.active && !b.wheel; });
    for (Binding &b : bindings_) {
        const ActionInfo &action = actions_[b.action];
        if (b.active && b.pressed_until == 0) { // it begins
            b.buttons_from = now;
            for (std::size_t bit = 0; bit < down_since_.size(); ++bit) {
                if ((action.with >> bit & 1u) == 0) continue;
                const std::uint64_t since = down_since_[bit] != 0 ? down_since_[bit] : now;
                b.buttons_from = std::max(b.buttons_from, since + action.with_ms * std::uint64_t{1000});
            }
            // A move that has to wait for the shield is slow to be taken as well: it is pressed for half as long again. One
            // step of the wheel is one step in the game too, whatever it waited for.
            b.pressed_until = b.buttons_from + (b.wheel ? kShortestPressUs : std::max(kShortestPressUs, (b.buttons_from - now) / 2));
            b.again_from = b.pressed_until + kShortestPressUs;
            if (!action.command.empty()) {
                out.commands.push_back({action.command, std::ranges::any_of(b.inputs, [&](std::uint32_t k) { return inputs_[k].starts_with("pad."); })});
            }
        }
        if (!b.active && now >= b.pressed_until) {
            // The wheel may go on: what its buttons go with stays down for a moment, so that the next step need not wait.
            if (b.wheel && b.pressed_until != 0) b.with_until = now + kWheelGoesOnUs;
            b.pressed_until = 0;
            if (b.steps > 0 || (now < b.with_until && !pressing)) out.buttons |= action.with;
            continue;
        }
        out.buttons |= action.with;
        if (now >= b.buttons_from) out.buttons |= action.buttons;
        out.stick_x += action.stick_x;
        out.stick_y += action.stick_y;
    }
    for (std::size_t bit = 0; bit < down_since_.size(); ++bit) {
        if ((out.buttons >> bit & 1u) == 0) down_since_[bit] = 0;
        else if (down_since_[bit] == 0) down_since_[bit] = now;
    }
    out.stick_x = std::clamp(out.stick_x, -1, 1);
    out.stick_y = std::clamp(out.stick_y, -1, 1);
    return out;
}

} // namespace mhf::host
