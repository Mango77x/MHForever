#include "enhancements.hpp"

#if defined(MHF_HAS_FRONTEND)
#include "psp_frontend.hpp"

namespace mhf::shared {

void offer_hold_to_gather(psp::Frontend &frontend, bool &on) {
    frontend.add_enhancement("Hunting", {"holdToGather", "Hold to gather",
                             "Holding the button keeps gathering, carving or mining until the spot is used up.", false,
                             on ? 1 : 0, 0, 1, 1, "", [&on](int v) { on = v != 0; }});
}

void offer_hold_to_gather(psp::Frontend &frontend, HoldToGather &hold) { offer_hold_to_gather(frontend, hold.on); }

void offer_give_any_item(psp::Frontend &frontend, std::atomic<bool> &on) {
    frontend.add_enhancement("Hunting", {"giveAnyItem", "Give any item",
                             "Online, give another hunter items of any rarity, not only 1 to 3. Both of you need it.", false,
                             on ? 1 : 0, 0, 1, 1, "", [&on](int v) { on = v != 0; }});
}

void offer_sharpness_gauge(psp::Frontend &frontend, std::atomic<bool> &on) {
    frontend.add_enhancement("Hunting", {"sharpnessGauge", "Sharpness gauge",
                             "Shows how much of the sharpness colour is left, on the blade, in steps of 5%.", false,
                             on ? 1 : 0, 0, 1, 1, "", [&on](int v) { on = v != 0; },
                             {}, true}); // drawn by the OpenGL renderer (LiveSettings::sharpness_left)
}

void offer_fast_transitions(psp::Frontend &frontend, FastTransitions &transitions) {
    frontend.add_enhancement("Faster start", {"fastTransitions", "Fast transitions",
                             "Shortens the black and loading screens in the village, the farm, the offline hall and solo quests.",
                             false, transitions.on ? 1 : 0, 0, 1, 1, "", [&transitions](int v) { transitions.on = v != 0; }});
}

void offer_fast_supply_box(psp::Frontend &frontend, FastSupplyBox &box) {
    frontend.add_enhancement("Faster start", {"fastSupplyBox", "Fast supply box", "Shortens the delay between items taken from the supply box.",
                             false, box.on ? 1 : 0, 0, 1, 1, "", [&box](int v) { box.on = v != 0; }});
}

} // namespace mhf::shared
#endif
