#include "sharpness_logic.hpp"

#include <algorithm>
#include <cmath>

namespace mhf::shared {

SharpnessBar sharpness_bar_from_ends(const std::array<std::int16_t, kSharpnessColours> &ends, std::int32_t max) {
    SharpnessBar bar{};
    std::int32_t start = 0;
    for (std::size_t colour = 0; colour < ends.size(); ++colour) {
        const std::int32_t end = std::min<std::int32_t>(ends[colour], max);
        if (end > start) {
            bar[colour] = static_cast<std::uint16_t>(end - start);
            start = end;
        }
    }
    return bar;
}

std::optional<SharpnessLevel> sharpness_level(const SharpnessBar &bar, std::uint32_t value) {
    std::uint32_t total = 0;
    for (const std::uint16_t length : bar) total += length;
    if (total == 0) return std::nullopt;
    value = std::min(value, total);
    // The colours wear away from the top: the blade is at the colour the value falls in.
    std::uint32_t start = 0;
    std::optional<SharpnessLevel> level;
    for (std::size_t colour = 0; colour < bar.size(); ++colour) {
        const std::uint32_t length = bar[colour];
        if (length == 0) continue;
        if (!level) level = SharpnessLevel{colour, 0.0f}; // the bottom colour, where an empty blade stays
        if (value > start) {
            level = SharpnessLevel{colour, static_cast<float>(std::min(value - start, length)) / static_cast<float>(length)};
        }
        start += length;
    }
    return level;
}

float sharpness_steps(float left, float step) {
    if (!(left > 0.0f)) return 0.0f;
    if (left >= 1.0f || !(step > 0.0f)) return std::min(left, 1.0f);
    const float steps = 1.0f / step;
    // A hair under a whole step (float error) is that step, not the next one.
    return std::min(1.0f, std::ceil(left * steps - 1e-3f) / steps);
}

} // namespace mhf::shared
