#include "host/touch_buttons.hpp"

#include <algorithm>
#include <utility>

namespace mhf::host {

TouchButtons &TouchButtons::shared() {
    static TouchButtons buttons;
    return buttons;
}

void TouchButtons::set(std::vector<std::string> names) {
    std::lock_guard lock(mutex_);
    buttons_.clear();
    for (std::string &name : names) buttons_.push_back({std::move(name), {}, false, false});
}

void TouchButtons::label(const std::vector<std::string> &labels) {
    std::lock_guard lock(mutex_);
    for (std::size_t i = 0; i < buttons_.size() && i < labels.size(); ++i) {
        if (buttons_[i].label != labels[i]) buttons_[i].label = labels[i];
    }
}

bool TouchButtons::take(std::string_view name) {
    std::lock_guard lock(mutex_);
    const auto b = std::ranges::find(buttons_, name, &Button::name);
    return b != buttons_.end() && (std::exchange(b->tapped, false) || b->down);
}

std::vector<std::string> TouchButtons::names() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (const Button &b : buttons_) out.push_back(b.name);
    return out;
}

std::vector<std::string> TouchButtons::labels() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (const Button &b : buttons_) out.push_back(b.label);
    return out;
}

void TouchButtons::hold(std::size_t button, bool down) {
    std::lock_guard lock(mutex_);
    if (button >= buttons_.size()) return;
    buttons_[button].tapped |= down;
    buttons_[button].down = down;
}

} // namespace mhf::host
