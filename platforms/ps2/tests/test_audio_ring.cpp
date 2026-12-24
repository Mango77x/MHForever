// The PS2's sound between the console and the device (third_party/ps2recomp, ps2_audio_stream.*): while the game loads it
// makes less of it than is played, and more just after. What is heard keeps its pitch, without gaps or clicks.

#include "ps2_audio_stream.h"

#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

constexpr double kRate = 48000.0, kPi = 3.14159265358979323846;

struct Heard {
    std::vector<std::int16_t> left;
    std::uint64_t gaps = 0, skipped = 0;
};

// `seconds` of a note, made at `pace` of the device's speed after a second at its own, two vblanks' worth at a time.
Heard play(double note, double pace, double seconds) {
    Spu2FrameRing ring(12000, 1920, 9600, 4800); // as ps2_audio_stream.cpp makes it
    Heard heard;
    double made = 0, owed = 4800;
    std::vector<std::int16_t> in, out(480 * 2);
    std::uint64_t at = 0;
    for (int step = 0; step < static_cast<int>((seconds + 1.0) * 100.0); ++step) {
        owed += 480.0 * (step < 100 ? 1.0 : pace);
        while (owed >= 1600.0) {
            owed -= 1600.0;
            in.clear();
            for (int i = 0; i < 1600; ++i, ++at) {
                const auto s = static_cast<std::int16_t>(std::lrint(9000.0 * std::sin(2 * kPi * note * static_cast<double>(at) / kRate)));
                in.push_back(s);
                in.push_back(static_cast<std::int16_t>(-s));
            }
            made += static_cast<double>(ring.push(in.data(), 1600));
        }
        ring.pop(out.data(), 480);
        bool opposite = true;
        for (std::size_t i = 0; i < out.size(); i += 2) {
            opposite = opposite && std::abs(out[i] + out[i + 1]) <= 1;
            if (step >= 20) heard.left.push_back(out[i]);
        }
        MHF_CHECK(opposite); // both channels move together
    }
    MHF_CHECK(made > 0);
    heard.gaps = ring.underruns();
    heard.skipped = ring.latencyDroppedFrames();
    return heard;
}

// Of a note that never stops, from its crossings upward.
double pitch(const std::vector<std::int16_t>& s) {
    std::size_t first = 0, last = 0, count = 0;
    for (std::size_t i = 1; i < s.size(); ++i)
        if (s[i - 1] < 0 && s[i] >= 0) {
            if (count++ == 0) first = i;
            last = i;
        }
    return count < 2 ? 0.0 : static_cast<double>(count - 1) * kRate / static_cast<double>(last - first);
}

int loudest_step(const std::vector<std::int16_t>& s) {
    int most = 0;
    for (std::size_t i = 1; i < s.size(); ++i) most = std::max(most, std::abs(s[i] - s[i - 1]));
    return most;
}

} // namespace

int main() {
    for (const double note : {220.0, 440.0, 1000.0})
        for (const double pace : {1.0, 0.95, 0.87, 1.1}) {
            const Heard heard = play(note, pace, 4.0);
            const double off = std::fabs(pitch(heard.left) / note - 1.0);
            const double own_step = 9000.0 * 2 * kPi * note / kRate;
            std::printf("%4.0f Hz at %.2f: %.2f%% off, step %.2f of its own, %llu gaps, %llu skipped\n", note, pace, off * 100, loudest_step(heard.left) / own_step,
                        static_cast<unsigned long long>(heard.gaps), static_cast<unsigned long long>(heard.skipped));
            MHF_CHECK(off < 0.004);                               // a semitone is 6%
            MHF_CHECK(loudest_step(heard.left) < own_step * 1.4); // no clicks
            MHF_CHECK(heard.gaps == 0 && heard.skipped == 0);
        }
    return mhf::test::finish("ps2_audio_ring");
}
