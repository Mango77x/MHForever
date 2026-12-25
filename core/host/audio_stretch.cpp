#include "host/audio_stretch.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace mhf::host {
namespace {

constexpr float kGood = 0.85f;

// How alike two pieces of stereo sound are, 1 the same wave; silence is like silence.
float likeness(const std::int16_t *a, const std::int16_t *b, std::size_t frames) {
    float ab = 0.0f, aa = 0.0f, bb = 0.0f;
    for (std::size_t i = 0; i < frames; i += 2) { // every other frame is enough to choose by
        const float x = static_cast<float>(a[i * 2]) + static_cast<float>(a[i * 2 + 1]);
        const float y = static_cast<float>(b[i * 2]) + static_cast<float>(b[i * 2 + 1]);
        ab += x * y;
        aa += x * x;
        bb += y * y;
    }
    const float quiet = static_cast<float>(frames) * 2000.0f; // an average of some 45 of 65536
    if (aa < quiet && bb < quiet) return 1.0f;
    return 2.0f * ab / (aa + bb + 1.0f); // and as loud
}

// From `a` to `b` over `frames`, into `out`.
void crossfade(const std::int16_t *a, const std::int16_t *b, std::size_t frames, std::int16_t *out) {
    for (std::size_t i = 0; i < frames; ++i) {
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(frames);
        for (std::size_t c = 0; c < 2; ++c) {
            const float v = static_cast<float>(a[i * 2 + c]) * (1.0f - t) + static_cast<float>(b[i * 2 + c]) * t;
            out[i * 2 + c] = static_cast<std::int16_t>(std::lround(std::clamp(v, -32768.0f, 32767.0f)));
        }
    }
}

} // namespace

AudioStretch::AudioStretch(int rate)
    : fade_(static_cast<std::size_t>(rate) * 6 / 1000), least_(static_cast<std::size_t>(rate) * 5 / 1000), most_(static_cast<std::size_t>(rate) * 20 / 1000) {}

int AudioStretch::next(std::vector<std::int16_t> &sound, Want want, bool at_once) {
    int added = 0;
    if (want == Want::Longer) added = longer(sound, at_once);
    if (want == Want::Shorter) added = shorter(sound, at_once);
    played_.insert(played_.end(), sound.begin(), sound.end());
    if (played_.size() > most_ * 2) played_.erase(played_.begin(), played_.end() - static_cast<std::ptrdiff_t>(most_ * 2));
    return added;
}

// Goes back a little in what was played, and on from there.
int AudioStretch::longer(std::vector<std::int16_t> &sound, bool at_once) const {
    const std::size_t before = played_.size() / 2;
    if (sound.size() / 2 < fade_ || before < least_) return 0;
    std::vector<std::int16_t> all = played_;
    all.insert(all.end(), sound.begin(), sound.end());
    const std::int16_t *now = all.data() + before * 2;
    std::size_t back = 0;
    float best = -2.0f;
    for (std::size_t n = least_; n <= before; n += 2) {
        if (const float like = likeness(now, now - n * 2, fade_); like > best) {
            best = like;
            back = n;
        }
    }
    if (back == 0 || (best < kGood && !at_once)) return 0;
    std::vector<std::int16_t> out(all.begin() + static_cast<std::ptrdiff_t>((before - back) * 2), all.end());
    crossfade(now, now - back * 2, fade_, out.data());
    sound = std::move(out);
    return static_cast<int>(back);
}

// Goes on from a little further ahead.
int AudioStretch::shorter(std::vector<std::int16_t> &sound, bool at_once) const {
    const std::size_t frames = sound.size() / 2;
    if (frames < least_ + fade_) return 0;
    std::size_t ahead = 0;
    float best = -2.0f;
    for (std::size_t n = least_; n <= std::min(most_, frames - fade_); n += 2) {
        if (const float like = likeness(sound.data(), sound.data() + n * 2, fade_); like > best) {
            best = like;
            ahead = n;
        }
    }
    if (ahead == 0 || (best < kGood && !at_once)) return 0;
    std::vector<std::int16_t> out(sound.begin() + static_cast<std::ptrdiff_t>(ahead * 2), sound.end());
    crossfade(sound.data(), sound.data() + ahead * 2, fade_, out.data());
    sound = std::move(out);
    return -static_cast<int>(ahead);
}

} // namespace mhf::host
