// Which keys the advanced controls use (host/action_state.cpp): the menu's on a quest's results, the hunter's while they can
// walk. Made-up memory only: no executable, ISO or save data needed.
#include "action_state.hpp"
#include "check.hpp"
#include "mhp3_region_data.hpp"

#include <cstdint>

using namespace mhf::psp;
namespace region = mhf::psp::generated::mhp3_region_data;
namespace when = mhf::host::when;

int main() {
    constexpr std::uint32_t kSys = 0x08810000, kManager = 0x08890000, kPlayer = 0x08891000, kMenu = 0x08894000;
    constexpr std::uint32_t kControl = 0x08895000, kQuest = 0x08896000, kRules = 0x08897000, kOwner = 0x08898000, kArea = 0x0889C000;
    constexpr std::uint32_t kLobbyTask = 122, kGameTask = 123;
    RuntimeOptions options;
    if (*region::mh_village_control >= 0x0A000000) options.ram_size = 64u * 1024u * 1024u; // the HD Ver.
    Runtime rt(options);
    const auto now = [&] { return mhf::mhp3::action_state(rt).now; };
    const Program lobby{"synthetic_ovl_lobby_task", 0, 0, {}, {}, 0x0A05E600, 0x0A05F600, kLobbyTask, {}};
    const Program quest{"synthetic_ovl_game_task", 0, 0, {}, {}, 0x0A05E600, 0x0A05F600, kGameTask, {}};
    rt.add_overlay(lobby);
    rt.add_overlay(quest);
    auto &m = rt.memory();
    MHF_CHECK(now() == when::kMenu); // nothing is there yet
    m.store32(*region::mh_game_sys, kSys);
    m.store32(*region::mh_player_manager, kManager);
    m.store32(*region::mh_quest_menu, kMenu);
    m.store32(*region::mh_village_control, kControl);
    m.store32(kManager + 0x08, kPlayer);

    // Without the quest or the area the results are not looked for.
    MHF_CHECK(rt.activate_overlay(kGameTask));
    MHF_CHECK(now() == when::kSheathed);

    m.store32(*region::mh_quest, kQuest);
    m.store32(kQuest + 0x10, kRules);
    m.store32(*region::mh_area_owner, kOwner);
    m.store32(kOwner + 0x3034, kArea);
    for (const std::uint32_t stage : {1u, 3u}) { // under way, and the time left after it
        m.store32(kRules + 0x20, stage);
        MHF_CHECK(now() == when::kSheathed);
    }
    m.store32(kRules + 0x20, 1u); // from one area to the next
    m.store32(kOwner + 0x3034, 0u);
    MHF_CHECK(now() == when::kSheathed);
    m.store32(kRules + 0x20, 4u); // the results
    MHF_CHECK(now() == when::kMenu);
    m.store32(kRules + 0x20, 1u); // the next quest
    m.store32(kOwner + 0x3034, kArea);
    MHF_CHECK(now() == when::kSheathed);
    m.store8(kPlayer + 0x27C, std::uint8_t{8});
    MHF_CHECK(now() == when::kDrawn);
    m.store8(kMenu + 0x18, std::uint8_t{1}); // the supply box
    MHF_CHECK(now() == when::kMenu);

    // The village, whatever the last quest left behind.
    m.store32(kRules + 0x20, 4u);
    m.store32(kOwner + 0x3034, 0u);
    MHF_CHECK(rt.activate_overlay(kLobbyTask));
    MHF_CHECK(now() == when::kVillage);
    m.store32(kControl, 1u);
    MHF_CHECK(now() == when::kMenu);
    return mhf::test::finish("test_action_state");
}
