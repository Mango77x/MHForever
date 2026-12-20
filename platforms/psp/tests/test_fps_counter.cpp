// The on-screen fps counter's figure (frontend/fps_counter.hpp).

#include "check.hpp"
#include "fps_counter.hpp"

using mhf::psp::FpsCounter;
using namespace std::chrono_literals;

int main() {
    FpsCounter c;
    auto now = FpsCounter::Clock::time_point{} + 1h;
    MHF_CHECK(!c.shown(now) && c.value() < 0);
    const auto run = [&](std::chrono::microseconds step, int pictures) {
        bool worked_out = false;
        for (int i = 0; i < pictures; ++i) worked_out |= c.shown(now += step);
        return worked_out;
    };
    MHF_CHECK(!run(33'367us, 14) && c.value() < 0); // not half a second yet
    MHF_CHECK(run(33'367us, 1) && c.value() == 30); // the PSP's 29.97
    MHF_CHECK(run(16'683us, 30) && c.value() == 60);
    MHF_CHECK(run(5'561us, 90) && c.value() == 180);
    // A long gap (a loading screen that shows nothing) is told at the first picture after it.
    MHF_CHECK(run(2s, 1) && c.value() == 1);
    c.reset();
    MHF_CHECK(c.value() < 0 && !c.shown(now += 10s));
    return mhf::test::finish("psp_fps_counter");
}
