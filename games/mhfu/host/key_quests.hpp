#pragma once

// --key-quests: a small label marks the key quests at the quest counters (docs/06-mhfu-module.md section 9).

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

namespace mhf::psp {
class Runtime;
}

namespace mhf::mhfu {

inline constexpr bool kKeyQuestsMapped = psp::generated::mhfu_region_data::mh_key_quest_print.has_value();

void attach_key_quests(psp::Runtime &rt);
void set_key_quests(bool on); // the in-game menu changes it while playing

}
