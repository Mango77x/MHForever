#include "check.hpp"
#include "../../shared/gathering_logic.hpp"
#include <array>
using namespace mhf::shared;
int main() {
    std::array<GatheringItem, 5> bag{{{0, 0}, {0x90, 0}, {0x91, 2}, {0x94, 1}, {0x123, 4}}};
    GatheringInput in{0, 3, bag};
    auto out = decide_gathering(in);
    MHF_CHECK(out.kind == GatheringKind::mining);
    MHF_CHECK(out.tool_slot == 2);
    in.node_type = 4;
    out = decide_gathering(in);
    MHF_CHECK(out.kind == GatheringKind::bugs && out.tool_slot == 3);
    in.inventory = {};
    out = decide_gathering(in);
    MHF_CHECK(out.kind == GatheringKind::bugs && !out.tool_slot);
    in.node_type = 1;
    out = decide_gathering(in);
    MHF_CHECK(out.kind == GatheringKind::gather && !out.tool_slot);
    in.node_index = 0xffff;
    MHF_CHECK(decide_gathering(in).kind == GatheringKind::none);
    in.node_index = 0;
    in.node_index = 0x10000;
    MHF_CHECK(decide_gathering(in).kind == GatheringKind::none);
    in.node_index = 0;
    in.node_type = 3;
    in.inventory = bag;
    bag[2] = {0x4c9, 1};
    MHF_CHECK(decide_gathering(in).tool_slot == 2);
    in.node_type = 4;
    bag[3] = {0x4ca, 1};
    MHF_CHECK(decide_gathering(in).tool_slot == 3);
    bag[3].count = 0;
    MHF_CHECK(!decide_gathering(in).tool_slot);
    in.node_type = 3;
    in.exhausted = true;
    auto empty = decide_gathering(in);
    MHF_CHECK(empty.kind == GatheringKind::mining && !empty.available);
    in.exhausted = false;
    MHF_CHECK(decide_gathering(in).available);
    in.inventory = {};
    MHF_CHECK(!decide_gathering(in).available);
    in.carving = true;
    auto carve = decide_gathering(in);
    MHF_CHECK(carve.kind == GatheringKind::carve && carve.available && !carve.tool_slot);
    in.exhausted = true;
    MHF_CHECK(!decide_gathering(in).available);

    // Hold to gather, with made-up action numbers: 1 standing, 2 gathering, 3 walking.
    GatheringRepeat hold;
    GatheringHold h{true, true, true, true, 1};
    MHF_CHECK(!hold.update(h)); // the real press
    h.pressed = false;
    MHF_CHECK(!hold.update(h)); // the game has not started yet
    h.action = 2;
    for (int i = 0; i < 100; ++i) MHF_CHECK(!hold.update(h)); // gathering: nothing to give
    h.action = 1;
    MHF_CHECK(hold.update(h)); // it has ended: press again
    MHF_CHECK(hold.update(h)); // and again until the game takes it
    h.action = 2;
    MHF_CHECK(!hold.update(h));
    h.action = 1;
    MHF_CHECK(hold.update(h));
    h.available = false; // the spot is used up
    MHF_CHECK(!hold.update(h));
    h.available = true;
    MHF_CHECK(!hold.update(h)); // stays off until a new press
    // Letting go ends it.
    h = {true, true, true, true, 1};
    hold.update(h);
    h.pressed = false;
    h.action = 2;
    hold.update(h);
    h.held = false;
    h.action = 1;
    MHF_CHECK(!hold.update(h));
    h.held = true;
    MHF_CHECK(!hold.update(h));
    // A press with nothing to use, or with the weapon drawn, never repeats.
    for (const bool available : {false, true}) {
        h = {true, true, available, !available, 1};
        hold.update(h);
        h.pressed = false;
        h.action = 2;
        hold.update(h);
        h.action = 1;
        h.available = h.allowed = true;
        MHF_CHECK(!hold.update(h));
    }
    // Drawing the weapon between two gathers stops it.
    h = {true, true, true, true, 1};
    hold.update(h);
    h.pressed = false;
    h.action = 2;
    hold.update(h);
    h.action = 1;
    h.allowed = false;
    MHF_CHECK(!hold.update(h));
    h.allowed = true;
    MHF_CHECK(!hold.update(h));
    // A press that starts nothing gives up; so does a game that does not take the presses.
    h = {true, true, true, true, 1};
    hold.update(h);
    h.pressed = false;
    for (int i = 0; i <= GatheringRepeat::kStartFrames; ++i) hold.update(h);
    h.action = 2;
    hold.update(h);
    h.action = 1;
    MHF_CHECK(!hold.update(h));
    h = {true, true, true, true, 1};
    hold.update(h);
    h.pressed = false;
    h.action = 2;
    hold.update(h);
    h.action = 3;
    int given = 0;
    for (int i = 0; i < 100; ++i) given += hold.update(h) ? 1 : 0;
    MHF_CHECK(given == GatheringRepeat::kRetryFrames);

    // Pokke Farm mining: the step stays 0 (as standing), only the group says the hunter is mining.
    const auto standing = farm_action(0, 0), mining = farm_action(8, 0);
    MHF_CHECK(standing != mining && farm_action(8, 1) != mining);
    h = {true, true, true, true, standing};
    hold.reset();
    MHF_CHECK(!hold.update(h));
    h.pressed = false;
    h.action = mining;
    MHF_CHECK(!hold.update(h));
    h.action = standing;
    MHF_CHECK(hold.update(h)); // mined once: press again
    h.action = mining;
    MHF_CHECK(!hold.update(h));

    // Pokke Farm: synthetic state, laid out as the game's (only the offsets matter).
    std::array<std::uint8_t, kFarmStateSize> farm{};
    farm[2] = 1;                         // type 15: spots 0 and 1 open
    farm[0x08 + 8] = 0x11;               // type 15 spot 1 has an item, spot 0 none
    farm[4] = 2;                         // type 17 at level 2
    farm[0x48 + 32 + 1] = 0x01;          // its list starts with item 0x100
    farm[3] = 0;                         // type 16: only spot 0
    farm[0x30 + 8] = 0x05;               // spot 1 has items but is not open
    MHF_CHECK(farm_spot_available(15, 1, farm) == true);
    MHF_CHECK(farm_spot_available(15, 0, farm) == false);
    MHF_CHECK(farm_spot_available(15, 2, farm) == false);
    MHF_CHECK(farm_spot_available(17, 0, farm) == true);
    MHF_CHECK(farm_spot_available(16, 1, farm) == false);
    MHF_CHECK(farm_spot_available(18, 0, farm) == false); // level 0: closed
    MHF_CHECK(farm_spot_available(20, 0, farm) == false);
    MHF_CHECK(!farm_spot_available(1, 0, farm));  // an exit
    MHF_CHECK(!farm_spot_available(19, 0, farm)); // fishing
    MHF_CHECK(!farm_spot_available(21, 0, farm));
    // Freedom 2 numbers the same types one lower, and some lists start elsewhere.
    farm[0x38 + 32 + 1] = 0x01;
    MHF_CHECK(farm_spot_available(14, 1, farm, kFreedom2Farm) == true);
    MHF_CHECK(farm_spot_available(16, 0, farm, kFreedom2Farm) == true);
    MHF_CHECK(!farm_spot_available(18, 0, farm, kFreedom2Farm));
    // Freedom's: a smaller farm.
    farm = {};
    farm[0x06 + 8] = 0x11; // type 13 spot 1: no byte says whether it is open
    MHF_CHECK(farm_spot_available(13, 1, farm, kFreedomFarm) == true);
    MHF_CHECK(farm_spot_available(13, 0, farm, kFreedomFarm) == false);
    farm[4] = 1;           // type 15 at level 1, whose list is the first of 12 bytes
    farm[0x36] = 0x11;
    MHF_CHECK(farm_spot_available(15, 0, farm, kFreedomFarm) == true);
    farm[0x5A] = 0x11;     // type 16: one list, once bit 3 is set
    MHF_CHECK(farm_spot_available(16, 0, farm, kFreedomFarm) == false);
    farm[5] = 0x0C;
    MHF_CHECK(farm_spot_available(16, 2, farm, kFreedomFarm) == true);
    farm[0x68 + 28] = 0x11; // type 18 spot 1, open once the last open spot is 1
    MHF_CHECK(farm_spot_available(18, 1, farm, kFreedomFarm) == false);
    farm[0] = 1;
    MHF_CHECK(farm_spot_available(18, 1, farm, kFreedomFarm) == true);
    MHF_CHECK(!farm_spot_available(17, 0, farm, kFreedomFarm)); // fishing
    MHF_CHECK(!farm_spot_available(15, 0, std::span(farm).first(0x100))); // too short
    return mhf::test::finish("test_gathering");
}
