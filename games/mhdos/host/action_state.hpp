#pragma once

// What the hunter is doing, for the advanced controls (core/host/actions.hpp).

#include "host/actions.hpp"

class PS2Runtime;

namespace mhf::mhdos {

[[nodiscard]] host::ActionState action_state(PS2Runtime& runtime);

} // namespace mhf::mhdos
