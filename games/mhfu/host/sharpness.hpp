#pragma once

// The sharpness gauge (docs/06-mhfu-module.md section 9): how much of the current sharpness colour the hunter's
// blademaster weapon has left, read from the game on every host poll and shown on the game's own gauge
// (Frontend::set_sharpness: the renderer darkens the blade the game draws). The logic is in sharpness_logic.hpp.

#include "mhf/psp/runtime.hpp"

#include <optional>

namespace mhf::mhfu {

class SharpnessGaugeReader {
public:
    // Whether this release has what the gauge reads (games/mhfu/regions/<disc>/symbols.toml).
    [[nodiscard]] static bool mapped();
    // How much of the current colour is left, 0..1 in steps of kSharpnessStep. std::nullopt outside quests, with a
    // gunner's weapon, while one of the game's menus is open, or when the release does not map what it reads.
    [[nodiscard]] std::optional<float> read(psp::Runtime &rt) const;
};

} // namespace mhf::mhfu
