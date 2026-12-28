// The console's software keyboard, the library applet a title starts to ask the player for text (Monster Hunter 3 Ultimate
// for the hunter's name). The title fills a 0x400-byte configuration and shares a block of memory for the text; the applet
// gives the configuration back with the result, and the text in the block. Here the player writes in the runtime's own
// box (play_main.cpp), through Process::keyboard() and answer_keyboard().
// The configuration's layout is the one libctru documents (SwkbdState).

#include "process.hpp"

#include <algorithm>
#include <cstring>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kKeyboard = 0x401;
constexpr std::uint32_t kSignalMessage = 5, kSignalWakeupByExit = 10;

// Where the configuration has each thing.
constexpr std::size_t kButtons = 0x04, kFilters = 0x18, kMaxLength = 0x20, kHint = 0x90, kInitialText = 0x120, kResult = 0x138,
                      kTextOffset = 0x144, kTextLength = 0x148, kCheckResult = 0x14C, kCheckMessage = 0x150;
constexpr std::uint32_t kAsksTitle = 1u << 5; // a filter: the title looks at the text before the keyboard closes
constexpr std::size_t kHintUnits = 65, kMessageUnits = 257;

std::uint32_t word(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    std::uint32_t v = 0;
    if (at + 4 <= bytes.size()) std::memcpy(&v, bytes.data() + at, 4);
    return v;
}

void put(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint32_t v, std::size_t size = 4) {
    if (at + size <= bytes.size()) std::memcpy(bytes.data() + at, &v, size);
}

std::string to_utf8(const std::vector<std::uint16_t>& units) {
    std::string out;
    for (std::size_t i = 0; i < units.size(); ++i) {
        std::uint32_t c = units[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size()) c = 0x10000 + ((c - 0xD800) << 10) + (units[++i] - 0xDC00u);
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | c >> 18);
            out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::vector<std::uint16_t> to_utf16(const std::string& text) {
    std::vector<std::uint16_t> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<std::uint8_t>(text[i]);
        const int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
        std::uint32_t c = more == 0 ? first : first & (0x3Fu >> more);
        for (int k = 1; k <= more && i + k < text.size(); ++k) c = c << 6 | (static_cast<std::uint8_t>(text[i + k]) & 0x3Fu);
        i += static_cast<std::size_t>(more) + 1;
        if (c >= 0x10000) {
            out.push_back(static_cast<std::uint16_t>(0xD800 + ((c - 0x10000) >> 10)));
            out.push_back(static_cast<std::uint16_t>(0xDC00 + ((c - 0x10000) & 0x3FF)));
        } else {
            out.push_back(static_cast<std::uint16_t>(c));
        }
    }
    return out;
}

// The text at an offset of the configuration, up to its zero.
std::vector<std::uint16_t> units_at(const std::vector<std::uint8_t>& bytes, std::size_t at, std::size_t most) {
    std::vector<std::uint16_t> out;
    for (std::size_t i = 0; i < most && at + 2 * i + 2 <= bytes.size(); ++i) {
        std::uint16_t u = 0;
        std::memcpy(&u, bytes.data() + at + 2 * i, 2);
        if (u == 0) break;
        out.push_back(u);
    }
    return out;
}

} // namespace

void Process::apt_send(AptParameter parameter) {
    apt_parameter_ = std::move(parameter);
    if (const auto it = handles_.find(apt_parameter_event_); it != handles_.end()) it->second->value = 1;
}

void Process::open_keyboard() {
    Keyboard k;
    k.max_length = word(keyboard_config_, kMaxLength) & 0xFFFF;
    k.hint = to_utf8(units_at(keyboard_config_, kHint, kHintUnits));
    k.can_cancel = word(keyboard_config_, kButtons) != 0;
    if (keyboard_text_ != 0 && word(keyboard_config_, kInitialText) != 0xFFFFFFFF) {
        std::vector<std::uint16_t> units;
        const std::uint32_t at = keyboard_text_ + word(keyboard_config_, kInitialText);
        try {
            for (std::uint32_t i = 0; i < k.max_length; ++i) {
                const std::uint16_t u = memory_.read16(at + 2 * i);
                if (u == 0) break;
                units.push_back(u);
            }
        } catch (const GuestFault&) {
            units.clear();
        }
        k.text = to_utf8(units);
    }
    keyboard_ = std::move(k);
}

void Process::answer_keyboard(const std::optional<std::string>& text) {
    if (!keyboard_) return;
    const std::uint32_t buttons = std::min<std::uint32_t>(word(keyboard_config_, kButtons), 2);
    if (!text) { // the left button of two or of three
        finish_keyboard(buttons == 2 ? 3 : 1);
        return;
    }
    std::vector<std::uint16_t> units = to_utf16(*text);
    if (units.size() > keyboard_->max_length) units.resize(keyboard_->max_length);
    put(keyboard_config_, kTextOffset, 0); // the applet says where in the block it put the text
    if (keyboard_text_ != 0) {
        for (std::size_t i = 0; i <= units.size(); ++i) {
            memory_.write16(keyboard_text_ + static_cast<std::uint32_t>(2 * i), i < units.size() ? units[i] : 0);
        }
    }
    put(keyboard_config_, kTextLength, static_cast<std::uint32_t>(units.size()), 2);
    keyboard_answer_ = *text;
    const std::int32_t confirmed = buttons == 0 ? 0 : buttons == 1 ? 2 : 5;
    if ((word(keyboard_config_, kFilters) & kAsksTitle) != 0) {
        put(keyboard_config_, kResult, static_cast<std::uint32_t>(confirmed));
        keyboard_.reset();
        apt_send({kKeyboard, kSignalMessage, keyboard_config_, 0});
        return;
    }
    finish_keyboard(confirmed);
}

void Process::keyboard_checked(const std::vector<std::uint8_t>& config) {
    if (word(config, kCheckResult) == 2) { // not that one: the player writes again
        open_keyboard();
        keyboard_->text = keyboard_answer_;
        keyboard_->error = to_utf8(units_at(config, kCheckMessage, kMessageUnits));
        return;
    }
    finish_keyboard(static_cast<std::int32_t>(word(keyboard_config_, kResult)));
}

void Process::finish_keyboard(std::int32_t result) {
    put(keyboard_config_, kResult, static_cast<std::uint32_t>(result));
    keyboard_.reset();
    trace("APT: the software keyboard closes");
    apt_send({kKeyboard, kSignalWakeupByExit, keyboard_config_, 0});
}

} // namespace mhf::ctr
