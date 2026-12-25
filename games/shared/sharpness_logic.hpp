#pragma once

// The sharpness gauge (docs/06-mhfu-module.md section 9): how much is left of the weapon's current sharpness colour.
// The game's own gauge only shows the colour; the frontend darkens the part of the blade that is worn away, in steps
// of kSharpnessStep. Pure logic, without the game's memory (sharpness.cpp reads it).

#include <array>
#include <cstdint>
#include <optional>

namespace mhf::shared {

// Red, orange, yellow, green, blue, white, purple: the colours a blademaster weapon's bar is made of, from the
// bottom. A weapon's bar gives each colour a length (0 for the colours it does not have).
inline constexpr std::size_t kSharpnessColours = 7;
using SharpnessBar = std::array<std::uint16_t, kSharpnessColours>;

// The steps the gauge moves by: 5 % of the current colour.
inline constexpr float kSharpnessStep = 0.05f;

struct SharpnessLevel {
    std::size_t colour = 0; // the colour the blade is at
    float left = 0.0f;      // how much of that colour is left, 0..1
    bool operator==(const SharpnessLevel &) const = default;
};

// The bar as the game stores it: where each colour ends, counted from the bottom (cumulative, as the game's sharpness
// tables hold them), cut at `max`, the most the hunter's weapon can have (its level and Sharpness +1 included). A colour
// that ends where the one before it does, or past `max`, has no length.
[[nodiscard]] SharpnessBar sharpness_bar_from_ends(const std::array<std::int16_t, kSharpnessColours> &ends, std::int32_t max);

// Where a weapon whose bar is `bar` stands with `value` left in all (the sum of the colours' lengths when sharp).
// std::nullopt when the bar is empty. A value past the bar's end counts as the bar's end; at 0 the blade is at the
// bottom colour with nothing left of it.
[[nodiscard]] std::optional<SharpnessLevel> sharpness_level(const SharpnessBar &bar, std::uint32_t value);

// `left` in whole steps of `step`, rounded up: a colour with anything left of it never shows empty.
[[nodiscard]] float sharpness_steps(float left, float step = kSharpnessStep);

} // namespace mhf::shared
