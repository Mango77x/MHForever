#pragma once

// Portable 3rd's side of the enhancements it shares with Freedom Unite (docs/20-mhp3-module.md): how much of the current
// sharpness colour is left, and Hold to gather. The game keeps both in other places than Freedom Unite and Freedom 2,
// whose code is in games/shared. The HD Ver. has the same fields, those past Player + 0x478 16 bytes later.

#include "../../shared/gathering_logic.hpp"
#include "mhf/psp/runtime.hpp"

#include <functional>
#include <optional>

namespace mhf::mhp3 {

// The local hunter's Player, if there is one with `size` bytes in memory.
[[nodiscard]] std::optional<std::uint32_t> local_player(const psprecomp::GuestMemory &m, std::uint32_t size);

// Whether the region map has what each one reads.
[[nodiscard]] bool sharpness_mapped();
[[nodiscard]] bool hold_to_gather_mapped();

// How much of the weapon's current sharpness colour is left, 0..1 in steps of 5 %. std::nullopt outside quests, with a
// gunner's weapon or while one of the game's menus is open. Asks the game for the weapon's record: only from a hook.
[[nodiscard]] std::optional<float> sharpness_left(psp::Runtime &rt, const psp::Context &ctx);

// While Circle stays held after a press that started gathering, carving, mining or catching bugs, the game gets a new
// press each time that action ends, until the spot is used up (shared::GatheringRepeat).
class HoldToGather {
public:
    bool on = false;
    std::function<bool()> input_blocked; // the frontend's menu or a dialog has the input
    // Right after the game has read the pad (mh_pad_updated): adds the press the hold asks for to this frame's.
    void pad_updated(psp::Runtime &rt);

private:
    shared::GatheringRepeat repeat_;
    bool held_ = false;
};

} // namespace mhf::mhp3
