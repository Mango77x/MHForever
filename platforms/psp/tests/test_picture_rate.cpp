// PictureRate: the pictures in between give way when they slow the game down, and only then.
#include "check.hpp"
#include "picture_rate.hpp"

#include <algorithm>

using mhf::psp::PictureRate;
using namespace std::chrono_literals;

namespace {
// A device where the game's own drawing takes `own` a flip and each picture in between `each`. Returns the flips that came
// late out of `flips`.
struct Device {
    PictureRate::Duration own, each;
    int rate;
    int late = 0;
    void run(PictureRate &r, int flips) {
        late = 0;
        for (int i = 0; i < flips; ++i) {
            const PictureRate::Duration busy = own + each * (rate - 1);
            // The game waits for the next refresh, 60 a second, and no less than two of them.
            const auto refresh = 16'683us;
            const PictureRate::Duration took = std::max<PictureRate::Duration>(refresh * 2, (busy + refresh - 1us) / refresh * refresh);
            if (took > 41ms) ++late;
            rate = r.flip(took, took - busy);
        }
    }
};
} // namespace

int main() {
    { // room for all of them: nothing changes
        PictureRate r(6);
        Device d{8ms, 3ms, 6};
        d.run(r, 3000);
        MHF_CHECK(d.rate == 6 && d.late == 0);
    }
    { // no room for any (own 18 ms, 30 more for one): soon none, and hardly a late flip after that
        PictureRate r(2);
        Device d{18ms, 30ms, 2};
        d.run(r, 15);
        MHF_CHECK(d.rate == 1);
        d.run(r, 9000); // five minutes
        MHF_CHECK(d.late < 9000 / 50);
    }
    { // room for one, not for three: it settles there most of the time
        PictureRate r(4);
        Device d{12ms, 13ms, 4};
        d.run(r, 15);
        MHF_CHECK(d.rate == 2);
        int at_two = 0;
        for (int i = 0; i < 3000; ++i) {
            d.run(r, 1);
            at_two += d.rate == 2 ? 1 : 0;
        }
        MHF_CHECK(at_two > 2700);
    }
    { // a heavy place left behind: all of them again
        PictureRate r(4);
        Device d{18ms, 30ms, 4};
        d.run(r, 300);
        MHF_CHECK(d.rate < 4);
        d.each = 2ms;
        d.run(r, 2400);
        MHF_CHECK(d.rate == 4);
    }
    { // a hitch, a loading screen or a slow game with the drawing thread at rest: not the pictures' fault
        PictureRate r(2);
        for (int i = 0; i < 5; ++i) MHF_CHECK(r.flip(60ms, 0ms) == 2);
        for (int i = 0; i < 100; ++i) MHF_CHECK(r.flip(33ms, 10ms) == 2);
        for (int i = 0; i < 600; ++i) MHF_CHECK(r.flip(i % 6 == 0 ? 50ms : 33ms, 0ms) == 2); // now and then
        for (int i = 0; i < 100; ++i) MHF_CHECK(r.flip(400ms, 0ms) == 2);
        for (int i = 0; i < 100; ++i) MHF_CHECK(r.flip(50ms, 25ms) == 2);
    }
    { // another choice starts over; the game's own rate has nothing to give up
        PictureRate r(2);
        for (int i = 0; i < 11; ++i) r.flip(50ms, 0ms);
        MHF_CHECK(r.flip(33ms, 0ms) == 1);
        r.want(4);
        MHF_CHECK(r.flip(33ms, 0ms) == 4);
        r.want(1);
        for (int i = 0; i < 100; ++i) MHF_CHECK(r.flip(50ms, 0ms) == 1);
    }
    return mhf::test::finish("picture rate");
}
