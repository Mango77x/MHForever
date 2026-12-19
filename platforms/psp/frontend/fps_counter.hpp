#pragma once

// The on-screen fps counter's figure (LiveSettings::fps_counter): pictures put on the window per second, the in-between
// ones included, worked out again twice a second. Pure, so the tests use it without a window.

#include <chrono>
#include <cmath>

namespace mhf::psp {

class FpsCounter {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kEvery{500};

    // A new picture is on the window since `now`. True when the figure was worked out again.
    bool shown(Clock::time_point now) {
        if (!started_) {
            started_ = true;
            since_ = now;
            return false;
        }
        ++pictures_;
        if (now - since_ < kEvery) return false;
        value_ = static_cast<int>(std::lround(pictures_ / std::chrono::duration<double>(now - since_).count()));
        pictures_ = 0;
        since_ = now;
        return true;
    }
    void reset() { *this = {}; }
    // Below 0 until the first half second has passed.
    [[nodiscard]] int value() const { return value_; }

private:
    bool started_ = false;
    Clock::time_point since_{};
    int pictures_ = 0;
    int value_ = -1;
};

} // namespace mhf::psp
