#include "achievements/sounds.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace mhf::achievements {

namespace {

struct Note {
    double start;     // seconds
    double frequency; // Hz
    double level;     // 0..1
    double decay;     // seconds for the note to fall to about a third
};

// Each note: a quick attack, then partials that fade (the higher ones faster), as a small bell. Slightly wider in
// stereo: the right channel is a little later.
std::vector<std::int16_t> bells(std::initializer_list<Note> notes, double length, int rate) {
    const std::size_t frames = static_cast<std::size_t>(length * rate);
    std::vector<double> left(frames, 0.0), right(frames, 0.0);
    constexpr double kTwoPi = 6.283185307179586;
    struct Partial {
        double ratio, level, decay_scale;
    };
    constexpr Partial kPartials[] = {{1.0, 1.0, 1.0}, {2.0, 0.32, 0.55}, {3.01, 0.12, 0.35}, {4.2, 0.05, 0.25}};
    const std::size_t lag = static_cast<std::size_t>(0.004 * rate);
    for (const Note &n : notes) {
        const std::size_t first = static_cast<std::size_t>(n.start * rate);
        for (std::size_t i = first; i < frames; ++i) {
            const double t = static_cast<double>(i - first) / rate;
            const double attack = std::min(1.0, t / 0.004);
            double v = 0.0;
            for (const Partial &p : kPartials) {
                v += p.level * std::exp(-t / (n.decay * p.decay_scale)) * std::sin(kTwoPi * n.frequency * p.ratio * t);
            }
            v *= attack * n.level;
            left[i] += v;
            if (i + lag < frames) right[i + lag] += v;
        }
    }
    // The end fades out so the sound never clicks off.
    const std::size_t tail = std::min<std::size_t>(frames, static_cast<std::size_t>(0.05 * rate));
    for (std::size_t k = 0; k < tail; ++k) {
        const double g = static_cast<double>(k) / static_cast<double>(tail);
        left[frames - 1 - k] *= g;
        right[frames - 1 - k] *= g;
    }
    std::vector<std::int16_t> out(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        out[i * 2] = static_cast<std::int16_t>(std::clamp(left[i] * 9000.0, -32767.0, 32767.0));
        out[i * 2 + 1] = static_cast<std::int16_t>(std::clamp(right[i] * 9000.0, -32767.0, 32767.0));
    }
    return out;
}

} // namespace

std::vector<std::int16_t> unlock_sound(int rate) {
    // C6 then G6.
    return bells({{0.0, 1046.5, 0.9, 0.30}, {0.11, 1568.0, 1.0, 0.40}}, 0.9, rate);
}

std::vector<std::int16_t> completion_sound(int rate) {
    // C6, E6, G6, C7.
    return bells({{0.0, 1046.5, 0.8, 0.35}, {0.12, 1318.5, 0.8, 0.35}, {0.24, 1568.0, 0.85, 0.40}, {0.38, 2093.0, 1.0, 0.65}},
                 2.0, rate);
}

} // namespace mhf::achievements
