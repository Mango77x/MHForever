#pragma once

// The sounds played over the game with RetroAchievements' notices: short bell chimes made here, in code (no recorded
// samples), as interleaved stereo 16-bit at `rate` samples per second.

#include <cstdint>
#include <vector>

namespace mhf::achievements {

// An achievement unlocked: two bell notes rising a fifth, under a second.
std::vector<std::int16_t> unlock_sound(int rate = 44100);
// Every achievement unlocked: four bell notes up the major chord, about two seconds.
std::vector<std::int16_t> completion_sound(int rate = 44100);

} // namespace mhf::achievements
