#include "host/action_player.hpp"

#include "host/sdl_host.hpp"
#include "host/touch_buttons.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

namespace mhf::host {

void ActionPlayer::set(SdlHost &host, std::span<const ActionInfo> actions, const std::vector<ActionBindings> &bindings,
                       std::function<ActionState()> state) {
    actions_ = actions;
    read_ = std::move(state);
    bind(host, bindings);

    log_ = std::getenv("MHF_ACTION_LOG") != nullptr;
    const char *text = std::getenv("MHF_INPUT_SCRIPT");
    if (text != nullptr && text[0] == '@') {
        script_file_ = text + 1;
        return;
    }
    std::istringstream in(text != nullptr ? text : "");
    for (std::string one; std::getline(in, one, ';');) {
        const std::size_t colon = one.find(':'), slash = one.rfind('/');
        if (colon == std::string::npos || slash == std::string::npos || slash < colon) continue;
        script_.push_back({std::strtod(one.c_str(), nullptr), std::strtod(one.c_str() + slash + 1, nullptr),
                           one.substr(colon + 1, slash - colon - 1), false});
    }
}

void ActionPlayer::bind(SdlHost &host, const std::vector<ActionBindings> &bindings) {
    mapper_.set(actions_, bindings);
    host.set_action_inputs(mapper_.inputs());
    touch_.clear();
    std::vector<std::string> names;
    for (std::size_t i = 0; i < mapper_.inputs().size(); ++i) {
        const std::string &input = mapper_.inputs()[i];
        if (!input.starts_with(TouchButtons::kPrefix)) continue;
        touch_.push_back(i);
        names.push_back(input.substr(TouchButtons::kPrefix.size()));
    }
    TouchButtons::shared().set(std::move(names));
}

void ActionPlayer::read_script(SdlHost &host, std::vector<int> &down, ActionOutput &pad, std::uint64_t now_us) {
    if (script_file_.empty() && script_.empty()) return;
    std::ranges::fill(down, 0);
    const std::vector<std::string> &inputs = mapper_.inputs();
    if (!script_file_.empty()) {
        std::ifstream in(script_file_);
        for (std::string name; in >> name;) {
            if (name[0] == '#') pad.buttons |= static_cast<std::uint32_t>(std::strtoul(name.c_str() + 1, nullptr, 16));
            if (name[0] == '~') std::sscanf(name.c_str() + 1, "%f,%f", &pad.right_x, &pad.right_y);
            if (double x = 0.0, y = 0.0; name[0] == '%' && std::sscanf(name.c_str() + 1, "%lf,%lf", &x, &y) == 2) host.script_mouse_motion(x, y);
            for (std::size_t i = 0; i < down.size(); ++i) {
                if (inputs[i] == name) down[i] = 1;
            }
        }
        return;
    }
    const double t = static_cast<double>(now_us) / 1e6;
    for (std::size_t i = 0; i < down.size(); ++i) {
        for (Scripted &s : script_) {
            if (s.name != inputs[i] || t < s.at || t >= s.at + s.held || s.turned) continue;
            down[i] = 1;
            s.turned = s.name.starts_with("Wheel");
        }
    }
}

void ActionPlayer::show_touch(bool blocked) {
    if (touch_.empty()) return;
    std::vector<std::string> labels;
    for (const std::size_t i : touch_) {
        const ActionInfo *action = blocked ? nullptr : mapper_.action_of(mapper_.inputs()[i], acted_);
        labels.emplace_back(action != nullptr ? action->label : std::string_view{});
    }
    TouchButtons::shared().label(labels);
}

ActionOutput ActionPlayer::update(SdlHost &host, std::uint64_t now, bool screen, bool blocked) {
    if (mapper_.empty() || !read_) return {};
    std::vector<int> down = host.take_action_inputs();
    for (const std::size_t i : touch_) down[i] = TouchButtons::shared().take(std::string_view(mapper_.inputs()[i]).substr(TouchButtons::kPrefix.size()));
    ActionOutput script;
    read_script(host, down, script, now);

    // The game changes several values over a frame, and a poll may fall between them: a situation counts once it lasts.
    constexpr std::uint64_t kSettledUs = 25'000;
    const ActionState seen = read_();
    if (seen != seen_) seen_since_ = now;
    seen_ = seen;
    if (now - seen_since_ >= kSettledUs) settled_ = seen;
    acted_ = settled_;
    if (screen) acted_.now = when::kMenu;
    show_touch(blocked);

    ActionOutput out;
    std::vector<bool> claimed(down.size(), false);
    if (blocked) {
        mapper_.release();
    } else {
        out = mapper_.update(down, acted_, now);
        for (std::size_t i = 0; i < claimed.size(); ++i) claimed[i] = mapper_.claimed(i);
    }
    out.buttons |= script.buttons;
    out.right_x = script.right_x;
    out.right_y = script.right_y;
    host.claim_action_inputs(std::move(claimed));

    if (log_ && (acted_ != logged_ || out.buttons != logged_buttons_ || out.stick_x != logged_x_ || out.stick_y != logged_y_)) {
        std::fprintf(stderr, "[actions] %.2f s: situation %u, weapon %d, buttons %04x, stick %d %d\n", static_cast<double>(now) / 1e6,
                     acted_.now, acted_.weapon, out.buttons, out.stick_x, out.stick_y);
        logged_ = acted_;
        logged_buttons_ = out.buttons;
        logged_x_ = out.stick_x;
        logged_y_ = out.stick_y;
    }
    return out;
}

} // namespace mhf::host
