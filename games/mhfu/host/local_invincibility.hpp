#pragma once

#include "mhf/psp/runtime.hpp"
#include "mhfu_region_data.hpp"

namespace mhf::mhfu::debug {
inline bool invincible = false; // The developer overlay callback runs on the game thread.

inline void on_health_delta(psp::Runtime &rt, psp::Context &ctx) {
    if (!invincible || !rt.options().disable_network || (ctx.gpr[5] & 0x8000u) == 0) return;
    auto &memory = rt.memory();
    const auto system = memory.load32(*psp::generated::mhfu_region_data::mh_game_sys);
    const auto manager = memory.load32(*psp::generated::mhfu_region_data::mh_player_manager);
    // Same local hunter selection as the song HUD. Check the full ranges before adding offsets.
    if (!memory.contains(system, 0x29) || !memory.contains(manager, 0x0C + 6 * 4)) return;
    const auto slot = memory.load8(system + 0x28);
    if (slot < 6 && ctx.gpr[4] != 0 && ctx.gpr[4] == memory.load32(manager + 0x0C + 4u * slot))
        ctx.gpr[5] = 0; // The recompiled game still executes its own HP routine.
}
} // namespace mhf::mhfu::debug
