#include "action_settings.hpp"

#include "host/game_actions.hpp"
#include "host/padmap.hpp"
#include "host/touch_buttons.hpp"

#include <algorithm>
#include <cctype>
#include <span>
#include <vector>

namespace mhf::launcher {
namespace {

constexpr std::size_t kMostBindings = 8, kMostInputs = 4;

struct ButtonName {
    std::uint32_t bit;
    const char *name;
};

// Each console's buttons as its actions have them (game_actions.cpp), by their names in the simple bindings (keymap.hpp),
// where the player holds L and R before the others. The page knows the rest of the names too, and that nothing in those
// bindings gives them.
constexpr ButtonName kPspButtons[] = {{0x100, "left_shoulder"}, {0x200, "right_shoulder"}, {0x1000, "north"}, {0x2000, "east"},
                                      {0x4000, "south"}, {0x8000, "west"}, {0x1, "select"}, {0x8, "start"},
                                      {0x10, "up"}, {0x40, "down"}, {0x80, "left"}, {0x20, "right"}};
// The high half is what the hunter reads (games/mhdos/host/controls.cpp): the right stick, which attacks, the buttons again,
// and the chat and the map in the places of L1 and L2, which are Triangle and Select in the game.
constexpr ButtonName kPs2Buttons[] = {{0x400, "left_shoulder"}, {0x800, "right_shoulder"}, {0x100, "l2"}, {0x200, "r2"},
                                      {0x8000000, "right_shoulder"}, {0x10000000, "north"}, {0x20000000, "east"},
                                      {0x40000000, "south"}, {0x80000000, "west"}, {0x4000000, "north"}, {0x1000000, "select"},
                                      {0x1000, "north"}, {0x2000, "east"}, {0x4000, "south"}, {0x8000, "west"}, {0x1, "select"},
                                      {0x8, "start"}, {0x2, "l3"}, {0x4, "r3"}, {0x10, "up"}, {0x40, "down"}, {0x80, "left"},
                                      {0x20, "right"}, {0x100000, "right_up"}, {0x400000, "right_down"},
                                      {0x800000, "right_left"}, {0x200000, "right_right"}, {0x40000, "r3"}};
constexpr ButtonName k3dsButtons[] = {{0x200, "left_shoulder"}, {0x100, "right_shoulder"}, {0x400, "north"}, {0x1, "east"},
                                      {0x2, "south"}, {0x800, "west"}, {0x4, "select"}, {0x8, "start"}, {0x40, "up"},
                                      {0x80, "down"}, {0x20, "left"}, {0x10, "right"}, {0x10000, "kick"}, {0x20000, "target"}};

Json::Array simple_buttons(std::string_view game, const host::ActionInfo &a) {
    const std::span<const ButtonName> names = game == "mhdos" ? std::span<const ButtonName>(kPs2Buttons)
                                            : game == "mh4u"  ? std::span<const ButtonName>(k3dsButtons)
                                                              : std::span<const ButtonName>(kPspButtons);
    Json::Array out;
    if (a.stick_y != 0) out.emplace_back(a.stick_y < 0 ? "stick_up" : "stick_down");
    if (a.stick_x != 0) out.emplace_back(a.stick_x < 0 ? "stick_left" : "stick_right");
    for (const ButtonName &n : names) {
        if (((a.with | a.buttons) & n.bit) != 0) out.emplace_back(n.name);
    }
    return out;
}

bool input_exists(const std::string &input) {
    if (input.starts_with("pad.")) {
        return std::ranges::find(host::kPadSources, std::string_view(input).substr(4)) != host::kPadSources.end();
    }
    if (input.starts_with(host::TouchButtons::kPrefix)) { // a button on the touch screen, by its action's name
        return input.size() <= 48 && std::ranges::all_of(input, [](unsigned char c) { return std::isalnum(c) != 0 || c == '_' || c == '.'; });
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
        one["simple"] = Json(simple_buttons(game, a));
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
