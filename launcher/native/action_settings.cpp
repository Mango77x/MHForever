#include "action_settings.hpp"

#include "host/game_actions.hpp"
#include "host/padmap.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace mhf::launcher {
namespace {

constexpr std::size_t kMostBindings = 8, kMostInputs = 4;

// The buttons that do an action, by their names in the simple bindings (keymap.hpp). The bits are the PSP's (sceCtrl), the
// pad of every game with actions so far.
Json::Array simple_buttons(const host::ActionInfo &a) {
    struct Name {
        std::uint32_t bit;
        const char *name;
    };
    static constexpr Name kNames[] = {{0x100, "left_shoulder"}, {0x200, "right_shoulder"}, {0x1000, "north"}, {0x2000, "east"},
                                      {0x4000, "south"}, {0x8000, "west"}, {0x1, "select"}, {0x8, "start"},
                                      {0x10, "up"}, {0x40, "down"}, {0x80, "left"}, {0x20, "right"}};
    Json::Array out;
    if (a.stick_y != 0) out.emplace_back(a.stick_y < 0 ? "stick_up" : "stick_down");
    if (a.stick_x != 0) out.emplace_back(a.stick_x < 0 ? "stick_left" : "stick_right");
    for (const Name &n : kNames) {
        if (((a.with | a.buttons) & n.bit) != 0) out.emplace_back(n.name);
    }
    return out;
}

bool input_exists(const std::string &input) {
    if (input.starts_with("pad.")) {
        return std::ranges::find(host::kPadSources, std::string_view(input).substr(4)) != host::kPadSources.end();
    }
    if (input == "Escape" || input == "F11") return false; // the in-game menu's and fullscreen's
    return !input.empty() && input.size() <= 24 && std::ranges::all_of(input, [](unsigned char c) { return std::isalnum(c) != 0; });
}

} // namespace

Json game_actions_json(std::string_view game) {
    Json::Array list;
    for (const host::ActionInfo &a : host::game_actions(game)) {
        Json one;
        one["id"] = std::string(a.id);
        one["tab"] = std::string(a.tab);
        one["group"] = std::string(a.group);
        one["label"] = std::string(a.label);
        one["when"] = static_cast<double>(a.when);
        one["weapon"] = static_cast<double>(a.weapon);
        one["simple"] = Json(simple_buttons(a));
        one["command"] = std::string(a.command);
        one["base"] = std::string(a.base);
        one["preset"] = std::string(a.preset);
        list.push_back(one);
    }
    return Json(std::move(list));
}

Json checked_actions(std::string_view game, const Json &actions) {
    Json out(Json::Object{});
    if (!actions.is_object()) return out;
    const auto known = host::game_actions(game);
    for (const auto &[id, value] : actions.as_object()) {
        if (!value.is_string() || value.as_string().size() > 400 || std::ranges::find(known, id, &host::ActionInfo::id) == known.end()) continue;
        std::vector<host::ActionBinding> kept;
        for (host::ActionBinding &b : host::parse_bindings(value.as_string())) {
            if (kept.size() < kMostBindings && b.inputs.size() <= kMostInputs && std::ranges::all_of(b.inputs, input_exists) &&
                std::ranges::find(kept, b) == kept.end()) {
                kept.push_back(std::move(b));
            }
        }
        // Emptied by the player, it stays empty; what holds nothing that exists is left out.
        if (!kept.empty() || value.as_string().empty()) out[id] = host::format_bindings(kept);
    }
    return out;
}

std::string actions_option(std::string_view game, const Json &actions) {
    const Json checked = checked_actions(game, actions);
    std::vector<host::ActionBindings> map;
    for (const auto &[id, value] : checked.as_object()) map.push_back({id, host::parse_bindings(value.as_string())});
    return host::format_action_map(map);
}

} // namespace mhf::launcher
