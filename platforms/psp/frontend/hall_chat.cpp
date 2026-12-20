#include "hall_chat.hpp"

#include <algorithm>

namespace mhf::psp {

namespace {

// The character at `i` and its length in bytes; length 0 for a broken sequence.
std::pair<std::uint32_t, std::size_t> character(std::string_view s, std::size_t i) {
    const auto byte = [&](std::size_t k) { return static_cast<std::uint32_t>(static_cast<unsigned char>(s[k])); };
    const std::uint32_t first = byte(i);
    if (first < 0x80) return {first, 1};
    const std::size_t n = first >= 0xF0 && first < 0xF5 ? 4 : first >= 0xE0 && first < 0xF0 ? 3 : first >= 0xC2 && first < 0xE0 ? 2 : 0;
    if (n == 0 || i + n > s.size()) return {0, 0};
    std::uint32_t cp = first & (0xFFu >> (n + 1));
    for (std::size_t k = 1; k < n; ++k) {
        if ((byte(i + k) & 0xC0) != 0x80) return {0, 0};
        cp = (cp << 6) | (byte(i + k) & 0x3F);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return {0, 0};
    return {cp, n};
}

bool shown_character(std::uint32_t cp) {
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return false;                                    // control characters
    if ((cp >= 0x200B && cp <= 0x200F) || (cp >= 0x2028 && cp <= 0x202E)) return false;           // invisible, direction
    return !((cp >= 0x2060 && cp <= 0x206F) || cp == 0xFEFF || cp == 0xFFFE || cp == 0xFFFF);
}

// The characters of `text` that may be shown, up to `max_bytes`.
std::string printable(std::string_view text, std::size_t max_bytes) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto [cp, n] = character(text, i);
        if (n == 0) {
            ++i;
            continue;
        }
        if (shown_character(cp)) {
            if (out.size() + n > max_bytes) break;
            out.append(text.substr(i, n));
        }
        i += n;
    }
    return out;
}

} // namespace

std::string clean_chat_text(std::string_view text, std::size_t max_bytes) {
    const std::size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos) return {};
    std::string out = printable(text.substr(start), max_bytes);
    out.erase(0, std::min(out.find_first_not_of(' '), out.size()));
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

void HallChat::add(Line line) {
    lines_.push_back(std::move(line));
    if (lines_.size() > kKept) lines_.pop_front();
    changed_ = true;
}

void HallChat::received(std::string_view name, std::string_view text, std::uint64_t now) {
    std::string clean = clean_chat_text(text, kMaxBytes);
    if (clean.empty()) return;
    std::string who = clean_chat_text(name, kMaxName);
    add({who.empty() ? "Hunter" : std::move(who), std::move(clean), false, now});
}

void HallChat::notice(std::string_view text, std::uint64_t now) {
    if (!lines_.empty() && lines_.back().text == text && now - lines_.back().at < kShowUs) return; // still there
    add({"MHForever", std::string(text), false, now});
}

void HallChat::open(bool key_grid, std::uint64_t now) {
    writing_ = true;
    grid_ = key_grid;
    row_ = 1;
    col_ = 0;
    opened_ = now;
    held_ = ~0u;
    changed_ = true;
}

void HallChat::close() {
    if (!writing_) return;
    writing_ = false;
    changed_ = true;
}

void HallChat::cancel() {
    text_.clear();
    close();
}

void HallChat::insert(std::string_view utf8) {
    text_ += printable(utf8, kMaxBytes - text_.size());
    changed_ = true;
}

void HallChat::erase() {
    while (!text_.empty() && (static_cast<unsigned char>(text_.back()) & 0xC0) == 0x80) text_.pop_back();
    if (!text_.empty()) text_.pop_back();
    changed_ = true;
}

void HallChat::confirm(std::uint64_t now) {
    std::string message = clean_chat_text(text_, kMaxBytes);
    if (!message.empty()) {
        add({"You", message, true, now});
        outgoing_ = std::move(message);
    }
    cancel();
}

void HallChat::type(const std::string &utf8, std::uint64_t now) {
    if (!writing_) return;
    // The key that opened the chat may still come as a character.
    if (now - opened_ < 100'000 && (utf8 == "t" || utf8 == "T")) return;
    insert(utf8);
}

void HallChat::key(DialogKey key, std::uint64_t now) {
    if (!writing_) return;
    switch (key) {
    case DialogKey::Enter: confirm(now); return;
    case DialogKey::Escape: cancel(); return;
    case DialogKey::Backspace: erase(); return;
    default:
        if (!grid_) return;
        move_on_key_grid(row_, col_, key);
        changed_ = true;
    }
}

void HallChat::press_key(std::uint64_t now) {
    const char c = dialog_key_grid()[static_cast<std::size_t>(row_)][static_cast<std::size_t>(col_)];
    switch (c) {
    case '\x01': insert(" "); break;
    case '\x02': erase(); break;
    case '\x03': confirm(now); break;
    case '\x04': cancel(); break;
    default: insert(std::string_view(&c, 1));
    }
    changed_ = true;
}

void HallChat::pick(int choice, std::uint64_t now) {
    if (!writing_ || !grid_ || choice < 0) return;
    const auto &grid = dialog_key_grid();
    const auto row = static_cast<std::size_t>(choice / kDialogKeyRow), col = static_cast<std::size_t>(choice % kDialogKeyRow);
    if (row >= grid.size() || col >= grid[row].size()) return;
    row_ = static_cast<int>(row);
    col_ = static_cast<int>(col);
    press_key(now);
}

void HallChat::pad(const ControllerState &state, std::uint64_t now) {
    if (!writing_) return;
    std::uint32_t down = state.buttons;
    if (state.ly < 48) down |= buttons::kUp;
    if (state.ly > 208) down |= buttons::kDown;
    if (state.lx < 48) down |= buttons::kLeft;
    if (state.lx > 208) down |= buttons::kRight;
    std::uint32_t pressed = down & ~held_;
    held_ = down;
    constexpr std::uint32_t kDirections = buttons::kUp | buttons::kDown | buttons::kLeft | buttons::kRight;
    constexpr std::uint32_t kUsed = kDirections | buttons::kCross | buttons::kCircle | buttons::kSquare | buttons::kTriangle | buttons::kStart;
    if (!grid_) {
        if ((pressed & kUsed) == 0) return;
        grid_ = changed_ = true; // a controller: it writes with the key grid
        return;
    }
    if ((pressed & kDirections) != 0) {
        repeat_at_ = now + 400'000;
    } else if ((down & kDirections) != 0 && now >= repeat_at_) {
        pressed |= down & kDirections;
        repeat_at_ = now + 90'000;
    }
    if ((pressed & buttons::kUp) != 0) key(DialogKey::Up, now);
    if ((pressed & buttons::kDown) != 0) key(DialogKey::Down, now);
    if ((pressed & buttons::kLeft) != 0) key(DialogKey::Left, now);
    if ((pressed & buttons::kRight) != 0) key(DialogKey::Right, now);
    if ((pressed & buttons::kSquare) != 0) erase();
    if ((pressed & buttons::kTriangle) != 0) insert(" ");
    if ((pressed & buttons::kCross) != 0) press_key(now);
    else if ((pressed & buttons::kCircle) != 0) cancel();
    else if ((pressed & buttons::kStart) != 0) confirm(now);
}

std::optional<std::string> HallChat::take_outgoing() {
    std::optional<std::string> out;
    out.swap(outgoing_);
    return out;
}

const DialogView &HallChat::view(const DialogView &system, std::uint64_t now) {
    using Kind = DialogView::Kind;
    const bool system_dialog = system.kind != Kind::None && system.kind != Kind::Toast;
    // While writing, the last messages stay; else each shows for a while.
    std::size_t shown = 0;
    while (shown < std::min(kShown, lines_.size()) && (writing_ || now - lines_[lines_.size() - 1 - shown].at < kShowUs)) ++shown;
    if (!changed_ && shown == shown_ && system.version == system_version_) return view_;
    changed_ = false;
    shown_ = shown;
    system_version_ = system.version;
    view_ = system;
    view_.version = (1ull << 63) | ++version_; // never one of the system dialogs'
    if (system_dialog) return view_;
    if (writing_) {
        view_.kind = grid_ ? Kind::Keyboard : Kind::Chat;
        view_.title = "Message to the hall";
        view_.message.clear();
        view_.text = text_;
        view_.max_length = kMaxBytes;
        view_.hint = "Enter: send  \xC2\xB7  Esc: cancel";
        if (grid_) {
            view_.grid = dialog_key_grid();
            view_.grid_row = row_;
            view_.grid_col = col_;
#if defined(__ANDROID__)
            view_.hint.clear();
#endif
            return view_; // the key grid takes the screen
        }
    } else if (shown != 0) {
        view_.kind = Kind::Toast;
    }
    for (std::size_t i = lines_.size() - shown; i < lines_.size(); ++i) view_.chat.push_back({lines_[i].name, lines_[i].text, lines_[i].own});
    return view_;
}

} // namespace mhf::psp
