#pragma once

#include "host/actions.hpp"

#include "mhf/psp/runtime.hpp"

namespace mhf::mhfu {

// The situation the hunter is in, for the advanced controls (core/host/actions.hpp): in a menu, walking in the village or
// hunting with the weapon away or out, and which class of weapon they carry. Whatever is not known is a menu, where the
// buttons keep their simple meaning.
[[nodiscard]] host::ActionState action_state(psp::Runtime &rt);

} // namespace mhf::mhfu
