// The hall's Felyne as a smith (games/mhfu/host/hall_smithy_text.hpp): its conversation with our page after it, read back
// the way the game reads it. Made-up words: no game data.

#include "check.hpp"
#include "hall_smithy_text.hpp"

#include <algorithm>

using namespace mhf::mhfu;

namespace {

std::uint32_t word(const std::vector<std::uint8_t> &talk, std::size_t at) {
    return talk[at] | talk[at + 1] << 8 | talk[at + 2] << 16 | static_cast<std::uint32_t>(talk[at + 3]) << 24;
}

std::string text(const std::vector<std::uint8_t> &talk, std::size_t page) {
    return reinterpret_cast<const char *>(&talk.at(word(talk, 8 * page + 4)));
}

std::size_t letters(std::string_view line) {
    std::size_t n = 0;
    for (const char c : line) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    return n;
}

} // namespace

int main() {
    // The game's last page (type 0) is no longer the last.
    const TalkPage own[]{{kTalkMore, "One."}, {kTalkLast, "Two,\nthree."}};
    const auto first = hall_smithy_talk(own, "Smith.");
    MHF_CHECK(word(first, 0) == kTalkMore && word(first, 8) == kTalkMore && word(first, 16) == kTalkLast);
    MHF_CHECK(text(first, 0) == "One." && text(first, 1) == "Two,\nthree." && text(first, 2) == "Smith.");
    MHF_CHECK(first.back() == 0);

    const auto later = hall_smithy_talk({}, "Smith.");
    MHF_CHECK(word(later, 0) == kTalkLast && text(later, 0) == "Smith.");

    // Each language's words fit the talk window: 7 lines of 22 letters.
    for (const std::string_view words : kHallSmithyWords) {
        MHF_CHECK(!words.empty());
        std::size_t lines = 0;
        for (std::size_t at = 0; at <= words.size(); ++lines) {
            const std::size_t end = std::min(words.find('\n', at), words.size());
            MHF_CHECK(letters(words.substr(at, end - at)) <= 22);
            at = end + 1;
        }
        MHF_CHECK(lines <= 7);
    }
    return mhf::test::finish("mhfu_hall_smithy");
}
