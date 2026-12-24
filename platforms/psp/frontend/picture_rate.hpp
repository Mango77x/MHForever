#pragma once

#include <algorithm>
#include <chrono>

namespace mhf::psp {

// How many pictures a flip gets with frame interpolation (1: the game's own and none in between), so that a device that
// cannot draw them all shows fewer instead of slowing the game down. A picture in between is only begun while the drawing
// thread has nothing to do, but it takes that thread from the game's next display list. So when the flips keep coming
// late and the thread's work does not fit between two of them, the rate is halved, down to none; after a while it is
// tried again, and later each time it does not go well.
class PictureRate {
public:
    using Duration = std::chrono::steady_clock::duration;

    explicit PictureRate(int wanted = 1) { want(wanted); }

    // The rate the player chose; it starts there.
    void want(int wanted) {
        wanted_ = now_ = std::max(wanted, 1);
        late_ = hold_ = calm_ = 0;
        penalty_ = kFirstHold;
    }

    // At every flip: how long after the last one it came and how much of that the drawing thread had nothing to do.
    // Returns the pictures the next flips get.
    int flip(Duration took, Duration spare) {
        using namespace std::chrono_literals;
        if (wanted_ == 1 || took > 200ms) return now_; // (a loading screen says nothing)
        // Late, and the thread's own work did not fit in the time of a flip (the game then waits for the next refresh, so
        // some time is left over even so).
        if (now_ > 1 && took > 41ms && took - spare > 32ms) late_ += 4;
        else if (late_ > 0) --late_;
        if (late_ > kLateLimit) {
            now_ /= 2;
            late_ = calm_ = 0;
            hold_ = penalty_;
            penalty_ = std::min(penalty_ * 2, kLongestHold);
        } else if (hold_ > 0) {
            if (--hold_ == 0) now_ = std::min(now_ * 2, wanted_);
            if (hold_ == 0 && now_ < wanted_) hold_ = kFirstHold;
        } else if (++calm_ == kCalm) {
            penalty_ = kFirstHold;
        }
        return now_;
    }

private:
    // In flips, 30 a second. A hitch (an area that loads, a shader made) is a few late flips and changes nothing, nor does
    // one late flip in five: that is less to see than the pictures in between coming and going.
    static constexpr int kLateLimit = 40, kFirstHold = 60, kLongestHold = 1800, kCalm = 900;
    int wanted_ = 1, now_ = 1;
    int late_ = 0;              // how many flips came late lately
    int hold_ = 0;              // flips until one step up is tried
    int penalty_ = kFirstHold;  // what that is after the next time it goes down
    int calm_ = 0;              // flips at the chosen rate since then
};

} // namespace mhf::psp
