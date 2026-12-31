// Which keys the advanced controls use (host/action_state.cpp): the menu's on every screen with a cursor, the hunter's
// while they can walk. Made-up memory only: no executable, ISO or save data needed.
#include "action_state.hpp"
#include "check.hpp"
#include "mhfu_region_data.hpp"

#include <cstdint>

using namespace mhf::psp;
namespace region = mhf::psp::generated::mhfu_region_data;
namespace when = mhf::host::when;

namespace {

constexpr std::uint32_t kSys = 0x08810000, kManager = 0x08890000, kPlayer = 0x08891000, kCockpit = 0x08894000;
constexpr std::uint32_t kControl = 0x08895000, kKitchen = 0x08896000, kResults = 0x08897000;
constexpr std::uint32_t kLobbyTask = 70, kGameTask = 71;

} // namespace

int main() {
    Runtime rt(RuntimeOptions{});
    const auto now = [&] { return mhf::mhfu::action_state(rt).now; };
    if (!region::mh_game_sys) {
        MHF_CHECK(now() == when::kMenu);
        return mhf::test::finish("test_action_state_unmapped");
    }
    const Program lobby{"synthetic_ovl_lobby_task", 0, 0, {}, {}, 0x09A5F300, 0x09A60300, kLobbyTask, {}};
    const Program quest{"synthetic_ovl_game_task", 0, 0, {}, {}, 0x09A5F300, 0x09A60300, kGameTask, {}};
    rt.add_overlay(lobby);
    rt.add_overlay(quest);
    auto &m = rt.memory();
    m.store32(*region::mh_game_sys, kSys);
    m.store32(*region::mh_player_manager, kManager);
    m.store32(*region::mh_cockpit, kCockpit);
    m.store32(*region::mh_farm_control, kControl);
    m.store32(*region::mh_kitchen_ptr, kKitchen);
    m.store32(kManager + 0x0C, kPlayer);

    // A quest: hunting, then at a box.
    MHF_CHECK(rt.activate_overlay(kGameTask));
    MHF_CHECK(now() == when::kSheathed);
    for (const std::uint32_t box : {0x2u, 0x200u}) {
        m.store32(kPlayer + 0x614, box);
        MHF_CHECK(now() == when::kMenu);
    }
    m.store32(kPlayer + 0x614, 0xFFFFFFFFu & ~0x202u); // the other bits say nothing about a box
    MHF_CHECK(now() == when::kSheathed);
    m.store32(kPlayer + 0x614, 0u);
    m.store8(kPlayer + 0x410, std::uint8_t{8});
    MHF_CHECK(now() == when::kDrawn);
    m.store32(kKitchen + 0x6C, 1u); // the kitchen is not in a quest
    MHF_CHECK(now() == when::kDrawn);
    m.store32(kKitchen + 0x6C, 0u);

    // Its results, from their first step to their last; a value that is no step is not one.
    if (region::mh_quest_results) {
        m.store32(*region::mh_quest_results, kResults);
        MHF_CHECK(now() == when::kDrawn);
        for (const std::uint32_t step : {1u, 0x23u}) {
            m.store32(kResults + 0xA0, step);
            MHF_CHECK(now() == when::kMenu);
        }
        m.store32(kResults + 0xA0, 0x24u);
        MHF_CHECK(now() == when::kDrawn);
        m.store32(kResults + 0xA0, 0u);
        MHF_CHECK(now() == when::kDrawn);
    }

    // The village: walking, ordering in the kitchen, and walking again after it.
    MHF_CHECK(rt.activate_overlay(kLobbyTask));
    MHF_CHECK(now() == when::kVillage);
    m.store32(kKitchen + 0x6C, 1u);
    MHF_CHECK(now() == when::kMenu);
    m.store32(kKitchen + 0x6C, 0u);
    MHF_CHECK(now() == when::kVillage);
    m.store32(*region::mh_kitchen_ptr, 0u);
    MHF_CHECK(now() == when::kVillage);
    m.store16(kControl + 0x1A, std::uint16_t{1});
    MHF_CHECK(now() == when::kMenu);
    return mhf::test::finish("test_action_state");
}
