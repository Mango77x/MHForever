// The shared module of the advanced controls (hunter_state.cpp) with offsets that are not its defaults, as Freedom has
// them: a quest's boxes and results are menus, and the hunter's keys come back after them. Made-up memory only.
#include "../hunter_state.hpp"
#include "check.hpp"

#include <cstdint>

using namespace mhf::psp;
namespace when = mhf::host::when;

int main() {
    constexpr std::uint32_t kPointers = 0x08810000, kSys = 0x08811000, kManager = 0x08812000, kPlayer = 0x08813000;
    constexpr std::uint32_t kCockpit = 0x08815000, kResults = 0x08816000, kStage = kPointers + 0x10;
    constexpr std::uint32_t kGameTask = 71;
    mhf::shared::HunterLayout at{.game_sys = kPointers, .player_manager = kPointers + 4, .cockpit = kPointers + 8, .cockpit_menu = 0x2CB,
                                 .stance = 0x42C, .weapon = 0x508, .box_flags = 0x5FC, .box_open = 0x2, .stage_manager = kStage,
                                 .results_step = 0x2C, .results_steps = 0x1C};
    Runtime rt(RuntimeOptions{});
    const auto now = [&] { return mhf::shared::hunter_state(rt, at).now; };
    const Program quest{"synthetic_ovl_game_task", 0, 0, {}, {}, 0x09A5F300, 0x09A60300, kGameTask, {}};
    rt.add_overlay(quest);
    auto &m = rt.memory();
    MHF_CHECK(rt.activate_overlay(kGameTask));
    MHF_CHECK(now() == when::kMenu); // no hunter yet
    m.store32(at.game_sys, kSys);
    m.store32(at.player_manager, kManager);
    m.store32(at.cockpit, kCockpit);
    m.store32(kManager + 0x0C, kPlayer);
    MHF_CHECK(now() == when::kSheathed); // no results object yet

    m.store32(kPlayer + 0x5FC, 0x2u);
    MHF_CHECK(now() == when::kMenu);
    m.store32(kPlayer + 0x5FC, ~0x2u); // another bit leaves the hunter the stick
    MHF_CHECK(now() == when::kSheathed);
    m.store32(kPlayer + 0x5FC, 0u);

    m.store32(kStage + 0x38, kResults);
    MHF_CHECK(now() == when::kSheathed);
    for (const std::uint32_t step : {1u, 0x1Bu}) {
        m.store32(kResults + 0x2C, step);
        MHF_CHECK(now() == when::kMenu);
    }
    m.store32(kResults + 0x2C, 0x1Cu); // no step of the results
    MHF_CHECK(now() == when::kSheathed);

    m.store32(kResults + 0x2C, 1u);
    at.stage_manager = 0; // a release whose map lacks it
    MHF_CHECK(now() == when::kSheathed);
    return mhf::test::finish("test_hunter_state");
}
