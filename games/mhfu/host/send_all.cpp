#include "send_all.hpp"

#include "send_all_logic.hpp"

#include <array>
#include <atomic>
#include <cstdio>

// The game's own "Send to Box" takes one stack at a time: it gives the stack to its Item Box routine, which answers how
// many did not fit, and leaves those on the screen. SELECT, which the screen does not use, does the same for each stack.
// Nothing is sold or thrown away: what the box has no room for stays there, for the player to choose.

namespace mhf::mhfu {
namespace {

namespace region = psp::generated::mhfu_region_data;
using psp::Context;
using psp::Runtime;

constexpr std::uint32_t kGameSysResults = 0x390, kResultSlots = 32; // {u16 item, s16 count}
// The cockpit's results screen: its menu (0), then the items to the pouch (1) or to the box (2). The others are the
// pouch shown over it (3), the question before leaving (4) and the way out (5, 6).
constexpr std::uint32_t kResultState = 0x120A, kLastItemState = 2;
constexpr std::uint32_t kSoundTaken = 0x19, kSoundRefuse = 0x15; // what the game plays for one stack
constexpr std::uint32_t kSelectSprite = 0x3A;
constexpr char kLabel[] = "Send all to Box"; // English in every language, like the other screens the host adds
constexpr int kHintX = 8, kHintY = 136, kHintH = 28; // under the screen's menu and, in a quest, its countdown

std::atomic<bool> enabled{false};
std::uint32_t g_block = 0;

class Results : GameUi {
public:
    Results(Runtime &rt, const Context &ctx, std::uint32_t cockpit) : GameUi(rt, ctx, g_block), cockpit_(cockpit) {
        if constexpr (kSendAllMapped) sys_ = m_.load32(*region::mh_game_sys);
    }

    // Whether the player is choosing where the items go, with some left to send.
    bool ready() const {
        if (!m_.contains(sys_, kGameSysResults + kResultSlots * 4) || !m_.contains(cockpit_, kResultState + 1)) return false;
        if (m_.load8(cockpit_ + kResultState) > kLastItemState) return false;
        for (std::uint32_t i = 0; i < kResultSlots; ++i) {
            if (m_.load16(slot(i)) != 0) return true;
        }
        return false;
    }

    void send() {
        if constexpr (kSendAllMapped) {
            std::array<ResultStack, kResultSlots> stacks;
            for (std::uint32_t i = 0; i < kResultSlots; ++i)
                stacks[i] = {m_.load16(slot(i)), static_cast<std::int16_t>(m_.load16(slot(i) + 2))};
            const SendAllResult r = send_all(stacks, [this](std::uint16_t item, std::uint16_t count) {
                const std::uint32_t rest = call(*region::mh_box_add, {sys_, item, count, 0xFFFF}) & 0xFFFF;
                if (rest < count) call(*region::mh_result_item_taken, {sys_, item});
                return rest;
            });
            for (std::uint32_t i = 0; i < kResultSlots; ++i) {
                m_.store16(slot(i), stacks[i].item);
                m_.store16(slot(i) + 2, static_cast<std::uint16_t>(stacks[i].count));
            }
            call(*region::mh_ui_sound, {m_.load32(*region::mh_sound_manager), 0, r.left == 0 ? kSoundTaken : kSoundRefuse});
        }
    }

    void draw_hint() {
        if constexpr (kSendAllMapped) {
            if (!begin_drawing()) return;
            const int text = static_cast<int>(sizeof kLabel - 1) * kAdvance;
            frame(kHintX, kHintY, text + 44, kHintH);
            call(*region::mh_menu_sprite_draw, {hud_, u(kHintX + 8), u(kHintY + 6), kSelectSprite});
            print(kLabel, kHintX + 32, kHintY + 7, kWhite);
            end_drawing();
        }
    }

private:
    std::uint32_t slot(std::uint32_t i) const { return sys_ + kGameSysResults + i * 4; }
    std::uint32_t cockpit_ = 0, sys_ = 0;
};

// The screen has read the buttons (s3) and looks at no item yet (s4 the cockpit).
void on_result_buttons(Runtime &rt, Context &ctx) {
    if (!enabled || (ctx.gpr[19] & GameUi::kSelect) == 0) return;
    Results results(rt, ctx, ctx.gpr[20]);
    if (!results.ready()) return;
    results.send();
    ctx.gpr[19] = 0; // the frame's other buttons were meant for what was there
}

// The screen is drawn (s1 the cockpit).
void on_result_drawn(Runtime &rt, Context &ctx) {
    if (!enabled) return;
    Results results(rt, ctx, ctx.gpr[17]);
    if (results.ready()) results.draw_hint();
}

} // namespace

void set_send_all(bool on) { enabled = on; }

void attach_send_all(Runtime &rt, bool on) {
    enabled = on;
    if constexpr (kSendAllMapped) {
        const auto block = rt.allocate_kernel_block("send all", GameUi::kBlockBytes);
        if (!block) {
            std::fprintf(stderr, "[send all] no memory for it: off\n");
            return;
        }
        g_block = *block;
        GameUi::set_up(rt, g_block);
        rt.register_hook("mh_result_buttons", &on_result_buttons);
        rt.register_hook("mh_result_drawn", &on_result_drawn);
    }
}

} // namespace mhf::mhfu
