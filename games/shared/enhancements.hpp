#pragma once

// The enhancements several games have, and their switches in the in-game menu: the same setting, words and place in every
// game, as in the launcher (launcher/ui/src/SettingsPage.tsx).

#include "fast_start.hpp"
#include "hold_to_gather.hpp"
#include "sharpness_gauge.hpp"

#include <atomic>

namespace mhf::psp {
class Frontend;
}

namespace mhf::shared {

void offer_hold_to_gather(psp::Frontend &frontend, bool &on);
void offer_hold_to_gather(psp::Frontend &frontend, HoldToGather &hold);
void offer_give_any_item(psp::Frontend &frontend, std::atomic<bool> &on);
void offer_sharpness_gauge(psp::Frontend &frontend, std::atomic<bool> &on);
void offer_fast_transitions(psp::Frontend &frontend, FastTransitions &transitions);
void offer_fast_supply_box(psp::Frontend &frontend, FastSupplyBox &box);

} // namespace mhf::shared
