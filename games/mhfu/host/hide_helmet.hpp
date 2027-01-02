#pragma once

// --hide-helmet: the player's own hunter is shown bareheaded while the helmet stays equipped, with its defense and its
// skills (docs/06-mhfu-module.md section 9).

#include "mhfu_region_data.hpp" // generated from this release's regions/<disc>/symbols.toml [data]

namespace mhf::psp {
class Runtime;
}

namespace mhf::mhfu {

inline constexpr bool kHideHelmetMapped = psp::generated::mhfu_region_data::mh_game_sys_ptr.has_value();

void attach_hide_helmet(psp::Runtime &runtime, bool on);
void set_hide_helmet(bool on); // the in-game menu changes it while playing: from the next time the model is loaded

} // namespace mhf::mhfu
