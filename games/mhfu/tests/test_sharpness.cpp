// The sharpness gauge's logic (games/shared/sharpness_logic.hpp): which colour a value falls in, how much of it is
// left, and the 5 % steps the gauge shows. Made-up bars: no game data.

#include "check.hpp"
#include "../../shared/sharpness_logic.hpp"

#include <cmath>

using namespace mhf::shared;

namespace {

bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

} // namespace

int main() {
    // Red 20, orange 30, yellow 50, no green, blue 100: 200 in all.
    const SharpnessBar bar{20, 30, 50, 0, 100, 0, 0};

    // Sharp: all of the top colour is left.
    auto level = sharpness_level(bar, 200);
    MHF_CHECK(level && level->colour == 4 && near(level->left, 1.0f));
    // Past the end counts as the end.
    level = sharpness_level(bar, 5000);
    MHF_CHECK(level && level->colour == 4 && near(level->left, 1.0f));
    // A quarter of blue worn away.
    level = sharpness_level(bar, 175);
    MHF_CHECK(level && level->colour == 4 && near(level->left, 0.75f));
    // One unit of blue left.
    level = sharpness_level(bar, 101);
    MHF_CHECK(level && level->colour == 4 && near(level->left, 0.01f));
    // Blue worn away: all of yellow left (the missing green is skipped).
    level = sharpness_level(bar, 100);
    MHF_CHECK(level && level->colour == 2 && near(level->left, 1.0f));
    level = sharpness_level(bar, 60);
    MHF_CHECK(level && level->colour == 2 && near(level->left, 0.2f));
    level = sharpness_level(bar, 35);
    MHF_CHECK(level && level->colour == 1 && near(level->left, 0.5f));
    level = sharpness_level(bar, 1);
    MHF_CHECK(level && level->colour == 0 && near(level->left, 0.05f));
    // Empty: the bottom colour, nothing left.
    level = sharpness_level(bar, 0);
    MHF_CHECK(level && level->colour == 0 && near(level->left, 0.0f));
    // A bar whose bottom colour is not red.
    level = sharpness_level(SharpnessBar{0, 0, 40, 40, 0, 0, 10}, 0);
    MHF_CHECK(level && level->colour == 2 && near(level->left, 0.0f));
    level = sharpness_level(SharpnessBar{0, 0, 40, 40, 0, 0, 10}, 85);
    MHF_CHECK(level && level->colour == 6 && near(level->left, 0.5f));
    // No bar.
    MHF_CHECK(!sharpness_level(SharpnessBar{}, 10));

    // The bar from where each colour ends (cumulative), cut at the weapon's most.
    const std::array<std::int16_t, kSharpnessColours> ends{30, 60, 100, 220, 300, 420, 450};
    MHF_CHECK((sharpness_bar_from_ends(ends, 450) == SharpnessBar{30, 30, 40, 120, 80, 120, 30}));
    MHF_CHECK((sharpness_bar_from_ends(ends, 150) == SharpnessBar{30, 30, 40, 50, 0, 0, 0})); // cut in green
    MHF_CHECK((sharpness_bar_from_ends(ends, 100) == SharpnessBar{30, 30, 40, 0, 0, 0, 0})); // cut where yellow ends
    MHF_CHECK((sharpness_bar_from_ends({0, 50, 50, 90, 0, 0, 0}, 450) == SharpnessBar{0, 50, 0, 40, 0, 0, 0}));
    MHF_CHECK((sharpness_bar_from_ends(ends, 0) == SharpnessBar{}));
    // A value exactly where a colour ends is that colour, all of it left (the game counts the ends below the value).
    level = sharpness_level(sharpness_bar_from_ends(ends, 150), 100);
    MHF_CHECK(level && level->colour == 2 && near(level->left, 1.0f));
    level = sharpness_level(sharpness_bar_from_ends(ends, 150), 101);
    MHF_CHECK(level && level->colour == 3 && near(level->left, 0.02f));

    // Steps of 5 %, rounded up.
    MHF_CHECK(near(sharpness_steps(1.0f), 1.0f));
    MHF_CHECK(near(sharpness_steps(0.99f), 1.0f));
    MHF_CHECK(near(sharpness_steps(0.95f), 0.95f));
    MHF_CHECK(near(sharpness_steps(0.75f), 0.75f));
    MHF_CHECK(near(sharpness_steps(0.7001f), 0.75f));
    MHF_CHECK(near(sharpness_steps(0.01f), 0.05f));
    MHF_CHECK(near(sharpness_steps(0.0f), 0.0f));
    MHF_CHECK(near(sharpness_steps(-1.0f), 0.0f));
    MHF_CHECK(near(sharpness_steps(2.0f), 1.0f));
    MHF_CHECK(near(sharpness_steps(0.3f), 0.3f)); // 0.3 * 20 is a hair over 6 in floats
    MHF_CHECK(near(sharpness_steps(0.31f, 0.1f), 0.4f));
    // Every step of 5 % stays itself.
    for (int i = 1; i <= 20; ++i) MHF_CHECK(near(sharpness_steps(static_cast<float>(i) * 0.05f), static_cast<float>(i) * 0.05f));

    return mhf::test::finish("mhfu_sharpness");
}
