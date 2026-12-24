#pragma once

// Where the hunter is and what weapon they have, for the advanced controls (core/host/actions.hpp). Only reads the
// game's memory.

#include "host/actions.hpp"
#include "mhf/psp/runtime.hpp"

namespace mhf::mhp3 {

[[nodiscard]] host::ActionState action_state(psp::Runtime &rt);

} // namespace mhf::mhp3
