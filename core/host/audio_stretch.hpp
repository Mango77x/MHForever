#pragma once
// Keeps the sound of a game that runs a little late, or early, at its own pitch.
//
// A game's sound is made on the game's clock and played on the device's. When the game loses time (a loading, a busy scene)
// the device gets less than it plays; playing it slower would pay for that and is heard, as everything goes flat and then
// sharp again. Here the time is made up by playing a few hundredths of a second twice, or leaving them out, where the wave
// looks the same on both sides of the cut, with a short crossfade over it.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mhf::host {

class AudioStretch {
public:
    explicit AudioStretch(int rate);

    enum class Want { AsIs, Longer, Shorter };
    // `sound` (interleaved stereo) is the next piece to play, right after the last one: made longer or shorter when asked and
    // a good enough place is found, or the best there is when `at_once`. Returns the frames added (removed when negative).
    int next(std::vector<std::int16_t> &sound, Want want, bool at_once);
    // What comes next does not follow what was played (there was silence between).
    void reset() { played_.clear(); }

private:
    int longer(std::vector<std::int16_t> &sound, bool at_once) const;
    int shorter(std::vector<std::int16_t> &sound, bool at_once) const;

    std::size_t fade_, least_, most_; // frames: the crossfade, and the shortest and longest cut
    std::vector<std::int16_t> played_; // the last most_ frames
};

} // namespace mhf::host
