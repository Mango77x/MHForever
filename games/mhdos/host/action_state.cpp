#include "action_state.hpp"

#include "hooks.hpp"

#include "ps2_runtime.h"

namespace mhf::mhdos {
namespace {

constexpr std::uint32_t kHunter = 0x5F89D0; // the one at this console
constexpr std::uint32_t kWeapon = 0x02, kDrawn = 0x12;
constexpr std::uint32_t kOverlay = 0x6AF204; // the number of the program loaded beside the main one
constexpr std::uint32_t kQuestProgram = 3, kVillageProgram = 4;
constexpr std::uint32_t kVillageBusy = 0x8BDC18; // in the village's program: talking, or using the box, the forge...

// What the game itself asks before it gives the pad to the hunter (0x33E1A0): a menu is open, someone types in the chat, or
// a quest's box is.
constexpr std::uint32_t kMenuOpen = 0x6ADCBE, kTyping = 0x5BB0B8, kScreen = 0x5B3930;
constexpr std::uint32_t kScreenBusy = 0x07, kBoxOpen = 0xB7, kNoBox = 0x6ADCF1;

bool hunter_waits(const std::uint8_t* ram) {
    if (ram[kMenuOpen] != 0 || ram[kTyping] != 0) return true;
    const std::uint32_t screen = read32(ram, kScreen) & 0x1FFFFFF;
    return screen < 0x2000000 - 0x100 && (ram[screen + kScreenBusy] != 0 || (ram[screen + kBoxOpen] != 0 && ram[kNoBox] == 0));
}

} // namespace

host::ActionState action_state(PS2Runtime& runtime) {
    const std::uint8_t* ram = runtime.memory().getRDRAM();
    host::ActionState state;
    state.weapon = ram[kHunter + kWeapon];
    const std::uint32_t program = read32(ram, kOverlay);
    if (hunter_waits(ram)) return state;
    if (program == kQuestProgram)
        state.now = ram[kHunter + kDrawn] != 0 ? host::when::kDrawn : host::when::kSheathed;
    else if (program == kVillageProgram && read32(ram, kVillageBusy) == 0)
        state.now = host::when::kVillage;
    return state;
}

} // namespace mhf::mhdos
