#pragma once

// Give any item (--give-any-item) of the PSP games (docs/06-mhfu-module.md section 9). Online, a hunter can give another
// only items of rarity 1 to 3. The giver's menu and the receiver's game both compare the rarity, so both hunters need the
// option; with only one of them having it the item stays with the giver. Each region map names the two comparisons.

#include "mhf/psp/runtime.hpp"

#include <atomic>

namespace mhf::shared {

inline std::atomic<bool> g_give_any_item{false};

// The registers the games hold the item's rarity in when they compare it, in both places.
inline constexpr unsigned kFreedomRarityRegister = 2;     // v0: Freedom, Freedom 2, Freedom Unite
inline constexpr unsigned kPortable3rdRarityRegister = 3; // v1

// Right before the comparison: every item is taken for one of the lowest rarity. The game does not use the register again.
template <unsigned kRarityRegister>
void on_give_rarity_compared(psp::Runtime &, psp::Context &ctx) {
    if (g_give_any_item) ctx.set_gpr(kRarityRegister, 0);
}

// The hooks read the switch every time, so the in-game menu can turn it on and off.
template <unsigned kRarityRegister>
void attach_give_any_item(psp::Runtime &rt) {
    rt.register_hook("mh_give_rarity_giver", &on_give_rarity_compared<kRarityRegister>);
    rt.register_hook("mh_give_rarity_receiver", &on_give_rarity_compared<kRarityRegister>);
}

} // namespace mhf::shared
