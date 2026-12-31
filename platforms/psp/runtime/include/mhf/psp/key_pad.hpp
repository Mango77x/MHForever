#pragma once

// The on-screen keyboard's keys, laid out as on a phone: letters in QWERTY order with a shift key (once, or locked by
// pressing it twice) and a page of symbols. It knows which keys there are, where the controller's cursor is and what a
// key gives; whoever owns the text writes it. For the system's keyboard (hle_utility.cpp) and the hall's chat.

#include "mhf/psp/dialog.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace mhf::psp {

class KeyPad {
public:
    // Keys that are not a character of their own, in the rows and as press() gives them.
    static constexpr char kSpace = '\x01', kDelete = '\x02', kDone = '\x03', kCancel = '\x04', kShift = '\x05', kSymbols = '\x06', kLetters = '\x07';
    using Shift = DialogView::Shift;

#if defined(__ANDROID__)
    static constexpr bool kTouch = true;
#else
    static constexpr bool kTouch = false;
#endif
    // The letters, with the cursor on the first one; on a touch screen it stays hidden until a controller is used. A text
    // begins with a capital.
    void open(bool text_is_empty, bool touch = kTouch);
    void move(DialogKey direction);
    // Puts the cursor on a key the player touched (DialogOverlay::Target::choice); false when there is none.
    bool point(int choice);
    // Presses the key under the cursor: a character to write, or kSpace, kDelete, kDone or kCancel; 0 when it only changed
    // the keys shown. `now` is in microseconds.
    char press(std::uint64_t now);
    void press_shift(std::uint64_t now);
    void press_symbols(); // and back to the letters
    // After every change of the text, wherever it came from.
    void text_changed(bool text_is_empty);
    void show(DialogView &view) const;

    // A key's place and width in its row, in keys: every row is kUnits wide.
    static constexpr float kUnits = 10.0f;
    struct Place {
        float left = 0.0f, width = 1.0f;
    };
    [[nodiscard]] static Place place(const std::string &row, std::size_t col);

private:
    [[nodiscard]] const std::vector<std::string> &keys() const;

    bool symbols_ = false, shift_pressed_ = false;
    Shift shift_ = Shift::Off;
    std::uint64_t shift_at_ = 0;
    bool cursor_ = true;
    int row_ = 1, col_ = 0;
};

} // namespace mhf::psp
