// The hall's chat without a network or a window: what is shown and for how long, writing with a keyboard and with a
// controller, and text from the network that must not reach the screen as it is.

#include "hall_chat.hpp"

#include "check.hpp"

#include <string>

using namespace mhf::psp;

int main() {
    constexpr std::uint64_t kSecond = 1'000'000;
    using Kind = DialogView::Kind;
    const DialogView nothing;

    // Text from the network.
    MHF_CHECK(clean_chat_text("  hi \n", 63) == "hi");
    MHF_CHECK(clean_chat_text("a\x1b[31m\x07z", 63) == "a[31mz");
    MHF_CHECK(clean_chat_text("\xC3\xA9t\xC3\xA9", 63) == "\xC3\xA9t\xC3\xA9");
    MHF_CHECK(clean_chat_text("\xC3\xA9t\xC3\xA9", 4) == "\xC3\xA9t"); // cut between characters
    MHF_CHECK(clean_chat_text("a\xC3", 63) == "a" && clean_chat_text("a\xFF\xE2\x82z", 63) == "az");
    MHF_CHECK(clean_chat_text("a\xE2\x80\xAE" "b", 63) == "ab"); // right-to-left override
    MHF_CHECK(clean_chat_text(" \x01 ", 63).empty());

    // Messages show for a while, the newest four.
    {
        HallChat chat;
        MHF_CHECK(chat.view(nothing, 0).kind == Kind::None);
        chat.received("Ana", "hello", kSecond);
        chat.received("Ana", "\n", kSecond); // nothing to show
        chat.received("", "who?", 3 * kSecond);
        const DialogView two = chat.view(nothing, 3 * kSecond);
        MHF_CHECK(two.kind == Kind::Toast && two.title.empty() && two.chat.size() == 2);
        MHF_CHECK(two.chat[0].name == "Ana" && two.chat[1].name == "Hunter" && !two.chat[0].own);
        MHF_CHECK(chat.view(nothing, 4 * kSecond).version == two.version); // the same picture
        const DialogView one = chat.view(nothing, 10 * kSecond);
        MHF_CHECK(one.version != two.version && one.chat.size() == 1 && one.chat[0].text == "who?");
        MHF_CHECK(chat.view(nothing, 12 * kSecond).kind == Kind::None);
        for (int i = 0; i < 60; ++i) chat.received("Ana", std::to_string(i), 20 * kSecond);
        const DialogView &many = chat.view(nothing, 20 * kSecond);
        MHF_CHECK(many.chat.size() == HallChat::kShown && many.chat.back().text == "59" && chat.lines().size() == HallChat::kKept);

        // With "Game saved" above them; a dialog of the game's goes before them.
        DialogView saved;
        saved.kind = Kind::Toast;
        saved.title = "Game saved";
        saved.version = 7;
        MHF_CHECK(chat.view(saved, 20 * kSecond).title == "Game saved" && chat.view(saved, 20 * kSecond).chat.size() == 4);
        MHF_CHECK(chat.view(saved, 40 * kSecond).chat.empty() && chat.view(saved, 40 * kSecond).kind == Kind::Toast);
        DialogView message;
        message.kind = Kind::Message;
        message.version = 8;
        chat.open(false, 40 * kSecond);
        MHF_CHECK(chat.view(message, 41 * kSecond).kind == Kind::Message);
    }

    // Writing with a keyboard.
    {
        HallChat chat;
        chat.received("Ana", "hello", 0);
        chat.type("x", 0);
        chat.open(false, 60 * kSecond);
        chat.type("t", 60 * kSecond); // the key that opened it
        MHF_CHECK(chat.view(nothing, 60 * kSecond).kind == Kind::Chat && chat.view(nothing, 60 * kSecond).text.empty());
        MHF_CHECK(chat.view(nothing, 60 * kSecond).chat.size() == 1); // the conversation, though it is old
        chat.type("\xC3\xA9", 61 * kSecond);
        chat.key(DialogKey::Backspace, 61 * kSecond);
        MHF_CHECK(chat.view(nothing, 61 * kSecond).text.empty());
        chat.type("On y va ? ", 61 * kSecond);
        MHF_CHECK(!chat.take_outgoing());
        chat.key(DialogKey::Enter, 62 * kSecond);
        MHF_CHECK(!chat.writing() && chat.take_outgoing() == std::optional<std::string>("On y va ?") && !chat.take_outgoing());
        MHF_CHECK(chat.lines().back().own && chat.lines().back().text == "On y va ?");

        chat.open(false, 70 * kSecond);
        chat.type(std::string(62, 'x') + "\xC3\xA9", 71 * kSecond); // the last one does not fit
        MHF_CHECK(chat.view(nothing, 71 * kSecond).text.size() == 62);
        chat.close(); // the game's own dialog came: the text is kept
        chat.open(false, 72 * kSecond);
        MHF_CHECK(chat.view(nothing, 72 * kSecond).text.size() == 62);
        chat.key(DialogKey::Escape, 73 * kSecond);
        MHF_CHECK(!chat.writing() && !chat.take_outgoing());
        chat.open(false, 74 * kSecond);
        MHF_CHECK(chat.view(nothing, 74 * kSecond).text.empty());
        chat.key(DialogKey::Enter, 75 * kSecond); // nothing written: nothing sent
        MHF_CHECK(!chat.writing() && !chat.take_outgoing());
    }

    // Writing with a controller: the first press brings the key grid, whose cursor starts on Q; a message begins with a capital.
    {
        HallChat chat;
        std::uint64_t now = kSecond;
        const auto press = [&](std::uint32_t button) {
            ControllerState state;
            chat.pad(state, now += 20'000);
            state.buttons = button;
            chat.pad(state, now += 20'000);
        };
        chat.open(false, now);
        ControllerState held;
        held.buttons = buttons::kCross; // down since before
        chat.pad(held, now);
        MHF_CHECK(chat.view(nothing, now).kind == Kind::Chat);
        press(buttons::kCross);
        MHF_CHECK(chat.view(nothing, now).kind == Kind::Keyboard && chat.view(nothing, now).text.empty());
        press(buttons::kCross);
        press(buttons::kRight);
        press(buttons::kCross);
        press(buttons::kTriangle);
        press(buttons::kDown);
        press(buttons::kCross);
        MHF_CHECK(chat.view(nothing, now).text == "Qw a");
        press(buttons::kSquare);
        chat.pick(4, now);
        chat.pick(9999, now);
        MHF_CHECK(chat.view(nothing, now).text == "Qw 5");
        press(buttons::kLTrigger);
        press(buttons::kCross); // the cursor is on 5 now: a number has no capital, and uses the shift up
        press(buttons::kRTrigger);
        press(buttons::kDown);
        press(buttons::kCross);
        MHF_CHECK(chat.view(nothing, now).text == "Qw 55&");
        press(buttons::kStart);
        MHF_CHECK(!chat.writing() && chat.take_outgoing() == std::optional<std::string>("Qw 55&"));
        chat.open(true, now);
        press(buttons::kCircle);
        MHF_CHECK(!chat.writing() && !chat.take_outgoing());
    }
    return mhf::test::finish("psp_hall_chat");
}
