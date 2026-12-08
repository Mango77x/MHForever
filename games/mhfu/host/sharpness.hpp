#pragma once

// The sharpness gauge (docs/06-mhfu-module.md section 9): how much of the current sharpness colour the hunter's
// blademaster weapon has left, read from the game on every host poll and shown over the game's own gauge
// (Frontend::set_sharpness). The logic is in sharpness_logic.hpp.

#include "mhf/psp/runtime.hpp"
#include "overlay/song_panel.hpp"

#include <optional>

namespace mhf::mhfu {

class SharpnessGaugeReader {
public:
    // Whether this release has what the gauge reads (games/mhfu/regions/<disc>/symbols.toml).
    [[nodiscard]] static bool mapped();
    // std::nullopt outside quests, with a gunner's weapon, while one of the game's menus is open, or when the release
    // does not map what it reads.
    [[nodiscard]] std::optional<overlay::SharpnessGauge> read(psp::Runtime &rt) const;
};

} // namespace mhf::mhfu
