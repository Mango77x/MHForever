#pragma once

// The Gathering Hall's chat as the player sees it: the messages that came, for how long they show, and the text being
// written. No network, no window and no drawing: the frontend gives it keys and messages, sends what it hands out and
// draws view(). docs/08-multiplayer.md.

#include "mhf/psp/dialog.hpp"
#include "mhf/psp/host.hpp"
#include "mhf/psp/key_pad.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace mhf::psp {

// UTF-8 text as it may be shown: without control characters, broken sequences and the marks that turn the writing
// direction around, without spaces around it, and cut between characters to at most `max_bytes`.
std::string clean_chat_text(std::string_view text, std::size_t max_bytes);

class HallChat {
public:
    static constexpr std::size_t kMaxBytes = 63;      // the servers' message field, without its terminator
    static constexpr std::size_t kMaxName = 32, kKept = 50, kShown = 4;
    static constexpr std::uint64_t kShowUs = 8'000'000; // how long a message stays in the corner

    // Times are in microseconds, from any clock that never goes back.
    void received(std::string_view name, std::string_view text, std::uint64_t now);
    // A line from MHForever itself.
    void notice(std::string_view text, std::uint64_t now);

    // Writing. `key_grid`: with the on-screen keyboard (a controller, a touch screen); without it, only the text field.
    void open(bool key_grid, std::uint64_t now);
    // Stops writing; the text stays for the next time (sending or cancelling clears it).
    void close();
    [[nodiscard]] bool writing() const noexcept { return writing_; }
    void type(const std::string &utf8, std::uint64_t now);
    void key(DialogKey key, std::uint64_t now);
    void pick(int choice, std::uint64_t now); // DialogOverlay::Target::choice
    // The controller's buttons and left stick, at every poll while writing: the first press brings the key grid up.
    void pad(const ControllerState &state, std::uint64_t now);
    // The message the player confirmed, once. It is in the conversation already.
    std::optional<std::string> take_outgoing();

    // What to draw: `system` is the game's own dialog (current_dialog), which goes before the chat; a toast of its own
    // goes above the messages. The version changes whenever the picture does.
    const DialogView &view(const DialogView &system, std::uint64_t now);

    struct Line {
        std::string name, text;
        bool own = false;
        std::uint64_t at = 0;
    };
    [[nodiscard]] const std::deque<Line> &lines() const noexcept { return lines_; }

private:
    void add(Line line);
    void insert(std::string_view utf8);
    void erase();
    void confirm(std::uint64_t now);
    void cancel();
    void press_key(std::uint64_t now);

    std::deque<Line> lines_;
    bool writing_ = false, grid_ = false;
    std::string text_;
    std::optional<std::string> outgoing_;
    KeyPad keys_;
    std::uint64_t opened_ = 0;
    std::uint32_t held_ = ~0u; // the controller's buttons last time: what was down when the chat opened does not count
    std::uint64_t repeat_at_ = 0;

    bool changed_ = true;
    std::size_t shown_ = 0; // messages in the picture
    std::uint64_t system_version_ = 0, version_ = 0;
    DialogView view_;
};

} // namespace mhf::psp
