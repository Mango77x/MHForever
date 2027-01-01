// What the hunter is doing in 3 Ultimate for Wii U, read from a made-up memory laid out as the game's.
#include "../action_state.hpp"
#include "check.hpp"

#include <map>

int main() {
    using namespace mhf;
    std::map<std::uint32_t, std::uint8_t> memory;
    const auto put8 = [&](std::uint32_t at, int value) { memory[at] = static_cast<std::uint8_t>(value); };
    const auto put = [&](std::uint32_t at, std::uint32_t value) {
        for (std::uint32_t i = 0; i < 4; ++i) memory[at + i] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
    };
    const auto read8 = [&](std::uint32_t at) { return memory.contains(at) ? memory.at(at) : std::uint8_t{0}; };
    const auto read32 = [&](std::uint32_t at) {
        return static_cast<std::uint32_t>(read8(at) << 24 | read8(at + 1) << 16 | read8(at + 2) << 8 | read8(at + 3));
    };
    const auto state = [&] { return mh3u_wiiu::action_state(read32, read8); };

    MHF_CHECK(state() == host::ActionState{}); // before the game has anything

    constexpr std::uint32_t kSid = 0x2e000000, kSplayer = 0x2e001000, kHunter = 0x2f000000, kBoth = 0x2e002000, kNote = 0x2f010000, kOther = 0x2f018000,
                            kPanels = 0x2f020000, kCameras = 0x2e003000, kScreens = 0x2e004000, kMenus = 0x2e007000;
    put(0x1024bbf4, kSid), put(0x1024bd10, kSplayer), put(0x1024b994, kCameras), put(0x102eb428, kScreens), put(0x1024bcc8, kMenus);
    put(kSplayer + 0x40, kHunter), put(kCameras + 0x34, 0x2f030000), put(kScreens + 0x54, 0x2f030000);
    put(kSid + 0x3c, kBoth), put(kBoth + 0xb8, kNote), put(kNote, 0x10055000), put(kNote + 0x14, kOther), put(kOther, 0x10056000), put(kOther + 0x14, kPanels);
    put(kPanels, 0x1007cb4c), put8(kPanels + 0x56c, 1), put8(kPanels + 0x56d, 1);

    put(kSid + 0x4c, 0x2e005000), put8(kHunter + 0xe42, 8);
    MHF_CHECK((state() == host::ActionState{host::when::kVillage, 7})); // a switch axe, in the village
    put8(kPanels + 0x56c, 0);
    MHF_CHECK((state() == host::ActionState{host::when::kMenu, 7})); // a talk
    put8(kPanels + 0x56c, 1), put8(kMenus + 0x52, 0x27);
    MHF_CHECK((state() == host::ActionState{host::when::kMenu, 7})); // a question
    put8(kMenus + 0x52, 0);

    put(kSid + 0x4c, 0), put(kSid + 0x44, 0x2e006000), put8(kHunter + 0xe42, 6);
    MHF_CHECK((state() == host::ActionState{host::when::kSheathed, 5})); // the light bowgun, after the medium one
    put8(kHunter + 0xe98, 1);
    MHF_CHECK((state() == host::ActionState{host::when::kDrawn, 5}));
    put(kScreens + 0x54, 0x2f031000);
    MHF_CHECK(state().now == host::when::kMenu); // a cutscene
    put(kScreens + 0x54, 0x2f030000), put(kOther + 0x14, 0);
    MHF_CHECK(state().now == host::when::kMenu); // no panels yet
    return mhf::test::finish("mh3u_wiiu_action_state");
}
