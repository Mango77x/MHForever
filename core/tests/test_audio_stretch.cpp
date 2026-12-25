// The sound of a late game keeps its pitch, has no holes and no clicks, and comes out as long as the device needs.
#include "host/audio_stretch.hpp"
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

using mhf::host::AudioStretch;
using Want = AudioStretch::Want;

namespace {

constexpr int kRate = 32728;
constexpr std::size_t kPiece = 547; // a refresh

std::int16_t wave(std::size_t frame, double pitch) {
    const double t = static_cast<double>(frame) / kRate * 6.283185307179586;
    return static_cast<std::int16_t>(8000.0 * std::sin(t * pitch) + 3000.0 * std::sin(t * pitch * 1.5));
}

std::vector<std::int16_t> piece(std::size_t from, double pitch, std::size_t frames = kPiece) {
    std::vector<std::int16_t> out;
    for (std::size_t i = 0; i < frames; ++i) out.insert(out.end(), 2, wave(from + i, pitch));
    return out;
}

// How strong a tone is in the left channel.
double strength(const std::vector<std::int16_t> &sound, double pitch) {
    double a = 0, b = 0;
    const std::size_t n = sound.size() / 2;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kRate * 6.283185307179586 * pitch;
        const double w = 0.5 - 0.5 * std::cos(6.283185307179586 * static_cast<double>(i) / static_cast<double>(n));
        a += sound[i * 2] * std::cos(t) * w;
        b += sound[i * 2] * std::sin(t) * w;
    }
    return std::hypot(a, b) / static_cast<double>(n);
}

int steepest(const std::vector<std::int16_t> &sound) {
    int most = 0;
    for (std::size_t i = 2; i < sound.size(); ++i) most = std::max(most, std::abs(sound[i] - sound[i - 2]));
    return most;
}

} // namespace

int main() {
    // As it is: not a sample changes.
    {
        AudioStretch stretch(kRate);
        auto sound = piece(0, 220);
        const auto same = sound;
        MHF_CHECK(stretch.next(sound, Want::AsIs, false) == 0 && sound == same);
        // Nothing to go back to, and too short a piece: left alone.
        AudioStretch fresh(kRate);
        MHF_CHECK(fresh.next(sound, Want::Longer, true) == 0 && sound == same);
        auto small = piece(0, 220, 50);
        MHF_CHECK(stretch.next(small, Want::Longer, true) == 0 && small.size() == 100);
        MHF_CHECK(stretch.next(small, Want::Shorter, true) == 0 && small.size() == 100);
        std::vector<std::int16_t> none;
        MHF_CHECK(stretch.next(none, Want::Longer, true) == 0 && none.empty());
    }
    for (const double pitch : {110.0, 220.0, 440.0}) {
        std::vector<std::int16_t> plain;
        for (std::size_t i = 0; i < 180; ++i) {
            const auto p = piece(i * kPiece, pitch);
            plain.insert(plain.end(), p.begin(), p.end());
        }
        // A fifth longer, then a fifth shorter, each three seconds of the game.
        for (const Want want : {Want::Longer, Want::Shorter}) {
            AudioStretch stretch(kRate);
            std::vector<std::int16_t> out;
            int owed = 0, changes = 0;
            for (std::size_t i = 0; i < 180; ++i) {
                auto p = piece(i * kPiece, pitch);
                owed += static_cast<int>(kPiece / 5);
                const int n = std::abs(stretch.next(p, owed > 0 ? want : Want::AsIs, false));
                owed -= n;
                changes += n != 0 ? 1 : 0;
                out.insert(out.end(), p.begin(), p.end());
            }
            const double length = static_cast<double>(out.size()) / static_cast<double>(plain.size());
            MHF_CHECK(changes > 10 && (want == Want::Longer ? length > 1.17 && length < 1.23 : length > 0.77 && length < 0.83));
            MHF_CHECK(steepest(out) < steepest(plain) * 5 / 4); // no click
            MHF_CHECK(strength(out, pitch) > strength(plain, pitch) * 0.7);
            MHF_CHECK(strength(out, pitch * (want == Want::Longer ? 0.83 : 1.25)) < strength(plain, pitch) * 0.2); // the tone it would have
        }
    }
    // Two unlike sounds: only when it cannot wait.
    {
        AudioStretch stretch(kRate);
        auto tone = piece(0, 440), noise = piece(0, 440);
        std::uint32_t seed = 1;
        for (auto &s : noise) s = static_cast<std::int16_t>((seed = seed * 1664525u + 1013904223u) >> 18);
        (void)stretch.next(tone, Want::AsIs, false);
        auto kept = noise;
        AudioStretch hurried = stretch;
        MHF_CHECK(stretch.next(kept, Want::Longer, false) == 0 && kept == noise);
        MHF_CHECK(hurried.next(noise, Want::Longer, true) > 0);
        stretch.reset();
        MHF_CHECK(stretch.next(kept, Want::Longer, true) == 0);
    }
    return mhf::test::finish("test_audio_stretch");
}
