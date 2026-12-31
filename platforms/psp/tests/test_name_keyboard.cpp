// The on-screen keyboard as a game sees it: what it answers when the player confirms, changes or cancels a name. The
// "game" here is synthetic.

#include "mhf/psp/dialog.hpp"
#include "mhf/psp/key_pad.hpp"
#include "mhf/psp/runtime.hpp"

#include "check.hpp"

#include <string>

namespace {

using mhf::psp::DialogKey;
using mhf::psp::Runtime;

constexpr std::uint32_t kParams = 0x08A00000u, kField = 0x08A00100u, kIn = 0x08A00200u, kOut = 0x08A00300u;
constexpr std::uint32_t kInit = 0xF6269B82u, kStatus = 0xF3F76017u, kShutdown = 0x3DFAEBA9u;
constexpr std::uint32_t kNoAnswer = 0, kCancelled = 1, kChanged = 2;

std::uint32_t call(Runtime &rt, std::uint32_t nid, std::uint32_t argument) {
    const auto *function = rt.find_hle("sceUtility", nid);
    MHF_CHECK(function != nullptr);
    if (!function) return ~0u;
    mhf::psp::Context ctx{};
    ctx.gpr[4] = argument;
    function->handler(rt, ctx);
    return ctx.gpr[2];
}

struct Answer {
    std::uint32_t result;
    std::u16string text;
};

// Opens the keyboard with `name`, types, ends it with `last` and reads what the game reads.
Answer ask(Runtime &rt, const std::u16string &name, const std::string &typed, DialogKey last) {
    auto &m = rt.memory();
    for (std::uint32_t i = 0; i < 0x400; i += 4) m.store32(kParams + i, 0);
    m.store32(kParams + 0x30, 1); // one field
    m.store32(kParams + 0x34, kField);
    m.store32(kField + 32, kIn);
    m.store32(kField + 36, 13); // twelve characters and the end
    m.store32(kField + 40, kOut);
    for (std::uint32_t i = 0; i < name.size(); ++i) m.store16(kIn + i * 2, static_cast<std::uint16_t>(name[i]));
    MHF_CHECK(call(rt, kInit, kParams) == 0);
    MHF_CHECK(m.load32(kField + 44) == kNoAnswer);
    if (!typed.empty()) mhf::psp::dialog_text(rt, typed);
    mhf::psp::dialog_key(rt, last);
    MHF_CHECK(call(rt, kStatus, 0) == 3); // finished
    (void)call(rt, kShutdown, 0);
    MHF_CHECK(call(rt, kStatus, 0) == 4);
    MHF_CHECK(call(rt, kStatus, 0) == 0);
    Answer answer{m.load32(kField + 44), {}};
    for (std::uint32_t at = kOut; m.load16(at) != 0; at += 2) answer.text.push_back(static_cast<char16_t>(m.load16(at)));
    return answer;
}

// The keys alone: capitals, symbols and the way from a row to the next.
void check_key_pad() {
    using mhf::psp::DialogView;
    using mhf::psp::KeyPad;
    KeyPad pad;
    DialogView view;
    std::string text;
    std::uint64_t now = 0;
    const auto key = [&](char c) { // touches the key that shows `c`, as the player finds it; false when it is not there
        pad.show(view);
        now += 1'000'000;
        for (std::size_t r = 0; r < view.grid.size(); ++r) {
            const std::size_t col = view.grid[r].find(c);
            if (col == std::string::npos) continue;
            MHF_CHECK(pad.point(mhf::psp::kDialogKeyRow * static_cast<int>(r) + static_cast<int>(col)));
            const char given = pad.press(now);
            if (given == KeyPad::kDelete) text.pop_back();
            else if (given == KeyPad::kSpace) text += ' ';
            else if (given != 0) text += given;
            if (given != 0) pad.text_changed(text.empty());
            pad.show(view);
            return true;
        }
        return false;
    };
    pad.open(true);
    MHF_CHECK(key('Q') && !key('W') && key('w') && text == "Qw"); // one capital
    MHF_CHECK(key(KeyPad::kShift) && key('E') && !key('R') && text == "QwE");
    MHF_CHECK(key(KeyPad::kShift) && view.shift == DialogView::Shift::Once && key(KeyPad::kShift) && view.shift == DialogView::Shift::Off);
    pad.press_shift(now += 1'000'000);
    pad.press_shift(now += 200'000); // twice in a row: locked
    MHF_CHECK(key('A') && key('B') && view.shift == DialogView::Shift::Locked && text == "QwEAB");
    MHF_CHECK(key(KeyPad::kShift) && view.shift == DialogView::Shift::Off && key('c'));
    MHF_CHECK(key(KeyPad::kSymbols) && !key('c') && key('#') && key('?') && key(KeyPad::kSpace) && key('d') && text == "QwEABc#? d");
    MHF_CHECK(key(KeyPad::kSymbols) && key(KeyPad::kLetters) && key('e'));
    while (!text.empty()) MHF_CHECK(key(KeyPad::kDelete));
    MHF_CHECK(view.shift == DialogView::Shift::Once); // empty again: a capital
    // With the lock, deleting everything keeps it; a new text starts without it.
    pad.press_shift(now += 1'000'000);
    pad.press_shift(now += 100'000);
    MHF_CHECK(key('Z') && key(KeyPad::kDelete) && view.shift == DialogView::Shift::Locked);
    pad.open(false);
    pad.show(view);
    MHF_CHECK(view.shift == DialogView::Shift::Off);
    // Down from P: L, delete, done, and round to 0. Every row is as wide.
    MHF_CHECK(key('p'));
    std::string way;
    for (int i = 0; i < 4; ++i) {
        pad.move(DialogKey::Down);
        pad.show(view);
        way += view.grid[static_cast<std::size_t>(view.grid_row)][static_cast<std::size_t>(view.grid_col)];
    }
    MHF_CHECK(way == std::string("l") + KeyPad::kDelete + KeyPad::kDone + "0");
    for (int page = 0; page < 2; ++page) {
        pad.show(view);
        for (const std::string &row : view.grid) {
            const KeyPad::Place first = KeyPad::place(row, 0), last = KeyPad::place(row, row.size() - 1);
            const float space = first.left + last.left + last.width - KeyPad::kUnits;
            MHF_CHECK(space > -0.01f && space < 0.01f);
        }
        pad.press_symbols();
    }
    MHF_CHECK(!pad.point(-1) && !pad.point(9999));
    // On a touch screen a controller's first press only shows the cursor; a touch works at once.
    pad.open(false, true);
    pad.show(view);
    MHF_CHECK(view.grid_row == -1 && pad.press(now) == 0);
    pad.show(view);
    MHF_CHECK(view.grid_row == 1 && view.grid_col == 0 && pad.press(now) == 'q');
    pad.open(false, true);
    text.clear();
    MHF_CHECK(key('m') && text == "m");
}

} // namespace

int main() {
    check_key_pad();
    mhf::psp::RuntimeOptions options;
    options.interactive_dialogs = true;
    options.osk_default_text = "Hunter";
    Runtime rt(options);

    // A name confirmed as it is counts as an answer: Portable 3rd waits for one when a palico is hired.
    const Answer kept = ask(rt, u"Polka", "", DialogKey::Enter);
    MHF_CHECK(kept.result == kChanged && kept.text == u"Polka");
    const Answer typed = ask(rt, u"Polka", "s", DialogKey::Enter);
    MHF_CHECK(typed.result == kChanged && typed.text == u"Polkas");
    const Answer cancelled = ask(rt, u"Polka", "s", DialogKey::Escape);
    MHF_CHECK(cancelled.result == kCancelled && cancelled.text == u"Polka");
    // A Japanese name, which the grid cannot show, stays Japanese unless the player changes it.
    const Answer japanese = ask(rt, u"\u30DD\u30EB\u30AB", "", DialogKey::Enter);
    MHF_CHECK(japanese.result == kChanged && japanese.text == u"\u30DD\u30EB\u30AB");
    // An empty field offers the player's name.
    const Answer offered = ask(rt, u"", "", DialogKey::Enter);
    MHF_CHECK(offered.result == kChanged && offered.text == u"Hunter");
    return mhf::test::finish("test_name_keyboard");
}
