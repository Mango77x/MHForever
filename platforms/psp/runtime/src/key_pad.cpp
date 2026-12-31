#include "mhf/psp/key_pad.hpp"

#include <algorithm>
#include <cmath>

namespace mhf::psp {

namespace {

constexpr std::uint64_t kTwiceUs = 400'000; // two presses of shift this close lock it

const std::vector<std::string> kSmall = {"1234567890", "qwertyuiop", "asdfghjkl", "\x05zxcvbnm\x02", "\x06,\x01.\x04\x03"};
const std::vector<std::string> kCapitals = {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "\x05ZXCVBNM\x02", "\x06,\x01.\x04\x03"};
const std::vector<std::string> kSigns = {"1234567890", "@#$%&-+()/", "*\"':;!?_=\\", "~^<>[]{}\x02", "\x07,\x01.\x04\x03"};

// A key's width; 0: it shares what the row's other keys leave.
float width_of(char key) {
    switch (key) {
    case KeyPad::kShift: case KeyPad::kDelete: return 0.0f;
    case KeyPad::kSpace: return 3.5f;
    case KeyPad::kSymbols: case KeyPad::kLetters: case KeyPad::kCancel: case KeyPad::kDone: return 1.5f;
    default: return 1.0f;
    }
}

} // namespace

const std::vector<std::string> &KeyPad::keys() const { return symbols_ ? kSigns : shift_ == Shift::Off ? kSmall : kCapitals; }

KeyPad::Place KeyPad::place(const std::string &row, std::size_t col) {
    float fixed = 0.0f;
    int sharing = 0;
    for (const char key : row) {
        fixed += width_of(key);
        sharing += width_of(key) == 0.0f ? 1 : 0;
    }
    const float share = sharing == 0 ? 0.0f : (kUnits - fixed) / static_cast<float>(sharing);
    Place p{sharing == 0 ? (kUnits - fixed) * 0.5f : 0.0f, 1.0f}; // a short row stands in the middle
    for (std::size_t i = 0; i <= col && i < row.size(); ++i) {
        if (i != 0) p.left += p.width;
        p.width = width_of(row[i]) == 0.0f ? share : width_of(row[i]);
    }
    return p;
}

void KeyPad::open(bool text_is_empty, bool touch) {
    *this = {};
    cursor_ = !touch;
    text_changed(text_is_empty);
}

void KeyPad::text_changed(bool text_is_empty) {
    if (shift_ != Shift::Locked) shift_ = text_is_empty ? Shift::Once : Shift::Off;
}

void KeyPad::move(DialogKey direction) {
    if (!cursor_) {
        cursor_ = true;
        return;
    }
    const auto &rows = keys();
    const std::string &from = rows[static_cast<std::size_t>(row_)];
    const int count = static_cast<int>(rows.size()), length = static_cast<int>(from.size());
    switch (direction) {
    case DialogKey::Left: col_ = (col_ + length - 1) % length; return;
    case DialogKey::Right: col_ = (col_ + 1) % length; return;
    case DialogKey::Up:
    case DialogKey::Down: break;
    default: return;
    }
    const Place here = place(from, static_cast<std::size_t>(col_));
    row_ = (row_ + (direction == DialogKey::Up ? count - 1 : 1)) % count;
    const std::string &to = rows[static_cast<std::size_t>(row_)];
    // The key right above or below: the one whose middle is nearest.
    float best = 2.0f * kUnits;
    for (std::size_t c = 0; c < to.size(); ++c) {
        const Place p = place(to, c);
        const float away = std::abs(p.left + p.width * 0.5f - here.left - here.width * 0.5f);
        if (away < best - 0.01f) best = away, col_ = static_cast<int>(c);
    }
}

bool KeyPad::point(int choice) {
    if (choice < 0) return false;
    const auto &rows = keys();
    const auto row = static_cast<std::size_t>(choice / kDialogKeyRow), col = static_cast<std::size_t>(choice % kDialogKeyRow);
    if (row >= rows.size() || col >= rows[row].size()) return false;
    row_ = static_cast<int>(row);
    col_ = static_cast<int>(col);
    cursor_ = true;
    return true;
}

void KeyPad::press_shift(std::uint64_t now) {
    symbols_ = false;
    const bool twice = shift_pressed_ && now - shift_at_ < kTwiceUs;
    shift_pressed_ = shift_ != Shift::Locked && !twice;
    shift_at_ = now;
    if (shift_ == Shift::Locked) shift_ = Shift::Off;
    else if (twice) shift_ = Shift::Locked;
    else shift_ = shift_ == Shift::Off ? Shift::Once : Shift::Off;
    col_ = std::min(col_, static_cast<int>(keys()[static_cast<std::size_t>(row_)].size()) - 1);
}

void KeyPad::press_symbols() {
    symbols_ = !symbols_;
    col_ = std::min(col_, static_cast<int>(keys()[static_cast<std::size_t>(row_)].size()) - 1);
}

char KeyPad::press(std::uint64_t now) {
    if (!cursor_) {
        cursor_ = true; // the player sees first where it is
        return 0;
    }
    const char key = keys()[static_cast<std::size_t>(row_)][static_cast<std::size_t>(col_)];
    switch (key) {
    case kShift: press_shift(now); return 0;
    case kSymbols:
    case kLetters: press_symbols(); return 0;
    case kSpace: symbols_ = false; return key; // the next word is letters again
    default: return key;
    }
}

void KeyPad::show(DialogView &view) const {
    view.grid = keys();
    view.grid_row = cursor_ ? row_ : -1;
    view.grid_col = col_;
    view.shift = symbols_ ? Shift::Off : shift_;
}

} // namespace mhf::psp
