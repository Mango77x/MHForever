#pragma once

// Advanced controls: keys, mouse buttons and controller buttons bound to what the hunter does ("Reload" of the Gunlance)
// instead of to a button of the emulated pad. A game lists its actions (ActionInfo), says in which situations each one
// exists, and which buttons of its own pad do it; the player binds as many inputs as they like to each. The result is
// always buttons of the pad, pressed as a player would, so the game's own rules decide what happens.
//
// They sit on top of the simple bindings (keymap.hpp, padmap.hpp): an input bound to an action that exists right now
// does that and nothing else, and every other input keeps its simple meaning. With no binding at all nothing changes.
//
// An input is a UI Events code ("KeyK"), a mouse button ("Mouse1".."Mouse5"), the wheel ("WheelUp", "WheelDown") or a
// button of a controller by its name in padmap.hpp after "pad." ("pad.south"). This part knows nothing of SDL, nor of any
// console: `buttons` are whatever bits the game's own pad has.

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::host {

// The situations an action exists in (ActionInfo::when, ActionState::now).
namespace when {
inline constexpr std::uint32_t kSheathed = 1u << 0; // in a quest with the weapon away
inline constexpr std::uint32_t kDrawn = 1u << 1;    // in a quest with the weapon out
inline constexpr std::uint32_t kVillage = 1u << 2;  // walking in the village or the hall
inline constexpr std::uint32_t kMenu = 1u << 3;     // the game's menus and every other screen
inline constexpr std::uint32_t kQuest = kSheathed | kDrawn;
} // namespace when

inline constexpr int kAnyWeapon = -1;

struct ActionInfo {
    std::string_view id;    // "gunlance.reload": what the settings store, never shown
    std::string_view tab;   // the launcher's tab: "hunt", "weapon", "items", "camera", "village", "menu"
    std::string_view group; // a heading in the tab; for a weapon's actions, the weapon's name
    std::string_view label;
    std::uint32_t when{};
    int weapon{kAnyWeapon};     // the game's weapon class it belongs to
    std::uint32_t buttons{};    // the pad buttons it presses
    std::uint32_t with{};       // those that must already be held when `buttons` go down (L before Square)
    std::uint16_t with_ms{100}; // and for how long: a hunter who is still raising the shield takes no other order
    std::int8_t stick_x{}, stick_y{}; // -1, 0, 1: it pushes the stick
    bool held{};                // it goes on for as long as the input is held (run, guard): an input already down when
                                // the situation begins counts
    std::string_view base{};    // a weapon's action stands in for this one, and uses its bindings while it has none of
                                // its own
    std::string_view preset{};  // the "Keyboard and mouse" layout's bindings
    std::string_view command{}; // it presses nothing: it asks this of MHForever itself ("chat")
};

struct ActionBinding {
    enum class Mode : std::uint8_t { Press, Hold, Double, Toggle };
    std::vector<std::string> inputs; // all of them together
    Mode mode{Mode::Press};
    friend bool operator==(const ActionBinding &, const ActionBinding &) = default;
};

// The player's bindings of one action. An action that is not listed has none (or its base's).
struct ActionBindings {
    std::string id;
    std::vector<ActionBinding> list;
    friend bool operator==(const ActionBindings &, const ActionBindings &) = default;
};

// "ShiftLeft+KeyF@hold|pad.west": bindings joined with '|', inputs with '+', then the mode ("press" is left out).
[[nodiscard]] std::vector<ActionBinding> parse_bindings(std::string_view text);
[[nodiscard]] std::string format_bindings(const std::vector<ActionBinding> &list);
// "hunt.gather=KeyE|Mouse4,hunt.run=ShiftLeft": every action's. An action with an empty value has none of its own and
// does not take its base's either. Unknown modes and empty inputs are left out.
[[nodiscard]] std::vector<ActionBindings> parse_action_map(std::string_view text);
[[nodiscard]] std::string format_action_map(const std::vector<ActionBindings> &map);

struct ActionState {
    std::uint32_t now{when::kMenu}; // one of `when`
    int weapon{kAnyWeapon};
    friend bool operator==(const ActionState &, const ActionState &) = default;
};

struct ActionCommand {
    std::string_view name; // ActionInfo::command
    bool pad{};            // asked for with a controller
};

struct ActionOutput {
    std::uint32_t buttons{};
    int stick_x{}, stick_y{};
    float right_x{}, right_y{}; // the right stick, by a debugging script only (action_player.hpp)
    std::vector<ActionCommand> commands; // those that begin now
};

// Turns what is held into pad buttons, once per poll of the host.
class ActionMapper {
public:
    // How long a button stays down at least and up between two presses: two pictures of a game at 30 a second.
    static constexpr std::uint64_t kShortestPressUs = 70'000;
    static constexpr std::uint64_t kWheelGoesOnUs = 250'000; // from one step of the wheel to one of the same turn
    static constexpr std::uint64_t kHoldUs = 250'000;   // Mode::Hold
    static constexpr std::uint64_t kDoubleUs = 300'000; // Mode::Double: from one press to the next

    void set(std::span<const ActionInfo> actions, const std::vector<ActionBindings> &map);
    [[nodiscard]] bool empty() const { return bindings_.empty(); }

    // Every input some binding uses, in a fixed order: the host answers for each in update().
    [[nodiscard]] const std::vector<std::string> &inputs() const { return inputs_; }

    // What this input does now, or null: a button on the touch screen says so (touch_buttons.hpp).
    [[nodiscard]] const ActionInfo *action_of(std::string_view input, const ActionState &state) const;

    // `down`: whether each of inputs() is held; for the wheel, how many steps it turned since the last call.
    [[nodiscard]] ActionOutput update(std::span<const int> down, const ActionState &state, std::uint64_t now_us);

    // Whether this input belongs to an action until it is let go: its simple binding must not see it.
    [[nodiscard]] bool claimed(std::size_t input) const { return input_state_[input].claimed; }

    // Whether an action that exists in this situation uses the input ("KeyT").
    [[nodiscard]] bool uses(std::string_view input, const ActionState &state) const;
    // Whether the player's bindings say how to ask for this command; false when it keeps its usual key.
    [[nodiscard]] bool commands(std::string_view command) const;

    // Lets everything go (the in-game menu opens, the window loses the player).
    void release();

private:
    struct Binding {
        std::uint32_t action{};
        std::vector<std::uint32_t> inputs;
        ActionBinding::Mode mode{};
        bool wheel{};
        std::vector<std::pair<int, std::uint32_t>> not_for; // an action of every weapon: those that have their own instead, and when
        // While playing.
        bool together{}, active{}, toggled{}, doubled{};
        int steps{};                   // wheel steps still to press
        std::uint64_t since{};         // when its inputs came together
        std::uint64_t last_press{};    // and the time before
        std::uint64_t pressed_until{}; // its buttons stay down until then
        std::uint64_t buttons_from{};  // and start here, after the ones held with them
        std::uint64_t again_from{};    // the wheel's next step
        std::uint64_t with_until{};    // the buttons its next step goes with stay down until then
    };
    struct Input {
        bool down{}, claimed{};
    };
    [[nodiscard]] bool exists(const Binding &b, const ActionState &state) const;

    std::vector<ActionInfo> actions_;
    std::vector<Binding> bindings_;
    std::vector<std::string> inputs_;
    std::vector<Input> input_state_;
    std::vector<std::string_view> commands_; // the listed ones, also with no binding left
    std::array<std::uint64_t, 32> down_since_{}; // for each button of the pad, when it went down; 0 while it is up
    std::uint32_t last_side_{};
};

} // namespace mhf::host
