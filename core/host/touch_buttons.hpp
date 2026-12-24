#pragma once

// The buttons on the touch screen that do an action (actions.hpp): an input named "touch.<name>" for each. ActionPlayer
// says which there are and what each one does now; the screen's side draws them and says which are held
// (platforms/android/touch_pad.cpp). The two run on threads of their own.

#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::host {

class TouchButtons {
public:
    static constexpr std::string_view kPrefix = "touch.";
    static TouchButtons &shared(); // the game's

    // The game's side. `names` without the prefix, in the order of the screen's; none until this is called.
    void set(std::vector<std::string> names);
    // What each one does now, by its action's name; empty: nothing, so it is not shown.
    void label(const std::vector<std::string> &labels);
    // Whether it is held. A tap shorter than the time between two calls counts for one of them.
    [[nodiscard]] bool take(std::string_view name);

    // The screen's side.
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] std::vector<std::string> labels() const;
    void hold(std::size_t button, bool down);

private:
    struct Button {
        std::string name, label;
        bool down{}, tapped{};
    };
    mutable std::mutex mutex_;
    std::vector<Button> buttons_;
};

} // namespace mhf::host
