#pragma once

// --quest-return: once a solo quest's objective is met, "Return from Quest" in the last entry of the quest's Start menu
// ends the wait before the rewards (docs/06-mhfu-module.md section 9).

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

namespace mhf::psp {
class Runtime;
}

namespace mhf::mhfu {

inline constexpr bool kQuestReturnMapped = psp::generated::mhfu_region_data::mh_quest_return_timer_offset.has_value();

void attach_quest_return(psp::Runtime &runtime);
void set_quest_return(bool on); // the in-game menu changes it while playing

} // namespace mhf::mhfu
