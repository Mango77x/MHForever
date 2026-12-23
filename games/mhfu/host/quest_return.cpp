#include "quest_return.hpp"

#include "game_ui.hpp"

#include <atomic>
#include <cstdint>

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
constexpr std::uint32_t kQuestState = 0, kQuestStep = 1;
constexpr std::uint32_t kReturning = 1, kCountingDown = 2;
// The Start menu of a quest: two pages of six entries, the last one blank in the game. The village has its own menu.
constexpr std::uint32_t kMenuSelection = 0x57D; // u8 in Cockpit
constexpr std::uint32_t kRowsPerPage = 6, kReturnMenuIndex = 11;
constexpr std::uint32_t kGamePlayerSlot = 0x28, kGamePlayerPresent = 0x30, kGamePlayerStride = 0x8C;
constexpr std::uint32_t kMaxCountdownFrames = 1800;
constexpr std::uint64_t kRecentUpdateUs = 200'000;
constexpr char kReturnText[] = "Return from Quest"; // English in every language, like the other screens the host adds
constexpr std::uint32_t kLabelShift = 3; // one letter wider than the game's longest entry: kept off the frame

std::atomic<bool> enabled{false}; // the in-game menu turns it on and off while playing
std::uint32_t quest = 0, text = 0;
std::uint64_t countdown_updated = 0;

bool solo_quest(psp::Runtime &rt) {
    if (rt.adhoc_in_hall()) return false;
    auto &mem = rt.memory();
    const std::uint32_t game = mem.load32(*region::mh_game_sys_ptr);
    if (!game || !mem.contains(game, kGamePlayerPresent + 4 * kGamePlayerStride) ||
        mem.load8(game + kGamePlayerSlot) != 0) return false;
    for (std::uint32_t slot = 1; slot < 4; ++slot) {
        if (mem.load8(game + kGamePlayerPresent + slot * kGamePlayerStride) != 0) return false;
    }
    return true;
}

bool can_return(psp::Runtime &rt) {
    if (!enabled.load() || quest == 0 || rt.now_us() - countdown_updated > kRecentUpdateUs || !solo_quest(rt)) return false;
    auto &mem = rt.memory();
    const auto timer = *region::mh_quest_return_timer_offset;
    if (!mem.contains(quest, timer + 4) || mem.load8(quest + kQuestState) != kReturning ||
        mem.load8(quest + kQuestStep) != kCountingDown) return false;
    const auto remaining = mem.load32(quest + timer);
    return remaining > 1 && remaining <= kMaxCountdownFrames;
}

void on_countdown(psp::Runtime &rt, psp::Context &ctx) {
    quest = ctx.gpr[17];
    countdown_updated = rt.now_us();
}

void on_menu_draw(psp::Runtime &rt, psp::Context &ctx) {
    // s2 is the row being drawn, a1 its x, a3 its colour; v0 holds the label the call is about to take.
    auto &mem = rt.memory();
    const auto cockpit = mem.load32(*region::mh_cockpit);
    if (!cockpit) return;
    const auto entry = mem.load8(cockpit + kMenuSelection) / kRowsPerPage * kRowsPerPage + ctx.gpr[18];
    if (entry != kReturnMenuIndex || !can_return(rt)) return;
    ctx.set_gpr(5, ctx.gpr[5] - kLabelShift);
    ctx.set_gpr(7, GameUi::kWhite);
    ctx.set_gpr(2, text);
}

void on_menu_input(psp::Runtime &rt, psp::Context &ctx) {
    // s1 is the cockpit, s0 the buttons, and the cursor has moved. On confirmation the menu closes as the cancel button closes it,
    // and the countdown's next step is its last: the game ends the quest itself, with its rewards.
    if ((ctx.gpr[16] & GameUi::kConfirm) == 0 ||
        rt.memory().load8(ctx.gpr[17] + kMenuSelection) != kReturnMenuIndex || !can_return(rt)) return;
    rt.memory().store32(quest + *region::mh_quest_return_timer_offset, 1);
    ctx.set_gpr(16, (ctx.gpr[16] & ~GameUi::kConfirm) | GameUi::kBack);
}

} // namespace

void set_quest_return(bool on) { enabled = on; }

void attach_quest_return(psp::Runtime &rt) {
    if (!region::mh_quest_return_timer_offset || !region::mh_game_sys_ptr || !region::mh_cockpit) return;
    const auto block = rt.allocate_kernel_block("quest return label", sizeof kReturnText);
    if (!block) return;
    text = *block;
    for (std::uint32_t i = 0; i < sizeof kReturnText; ++i) {
        rt.memory().store8(text + i, static_cast<std::uint8_t>(kReturnText[i]));
    }
    rt.register_hook("mh_quest_return_countdown", &on_countdown);
    rt.register_hook("mh_quest_return_menu_draw", &on_menu_draw);
    rt.register_hook("mh_quest_return_menu_input", &on_menu_input);
}

} // namespace mhf::mhfu
