// The PS2 renderer's pictures in between (third_party/ps2recomp, gs_between_pace.h): what a card too slow for them gives up,
// and when it gets it back.

#include "gs/gs_between_pace.h"

#include "check.hpp"

#include <algorithm>

namespace {

using ps2_blend::Pace;

// A card that takes `still` seconds for a scene and `pixels` more at 1x.
struct Card {
    double still, pixels;
    double takes(const Pace::Choice& c) const { return still + pixels * c.scale * c.scale; }
};

// Runs for some seconds; returns how many times the choice changed.
int run(Pace& pace, const Card& card, double& now, double seconds, int rate, double refresh) {
    int changes = 0;
    for (const double end = now + seconds; now < end;) {
        const Pace::Choice drawn = pace.choice();
        now += std::max(drawn.every / std::min<double>(rate, refresh), card.takes(drawn));
        pace.took(drawn, card.takes(drawn), now);
        changes += !(pace.choice() == drawn);
    }
    return changes;
}

} // namespace

int main() {
    double now = 100.0;

    // Enough card: what was asked for, always.
    {
        Pace pace;
        pace.want(9, 120, 4, 120.0);
        MHF_CHECK(run(pace, {0.0005, 0.00005}, now, 60, 120, 120) == 0);
        MHF_CHECK((pace.choice() == Pace::Choice{9, 1}));
    }

    // Too slow for 9x at 180: less resolution within a second, no less than the window has, and it stays there.
    {
        Pace pace;
        pace.want(9, 180, 4, 180.0);
        const Card card{0.0005, 0.0001}; // 8.6 ms of 5.5
        run(pace, card, now, 1.0, 180, 180);
        MHF_CHECK(pace.choice().every == 1 && pace.choice().scale >= 4 && pace.choice().scale < 9);
        MHF_CHECK(card.takes(pace.choice()) < 1.0 / 180);
        const Pace::Choice settled = pace.choice();
        run(pace, card, now, 5.0, 180, 180);
        MHF_CHECK(run(pace, card, now, 60.0, 180, 180) == 0);
        MHF_CHECK(pace.choice().scale >= settled.scale);

        // A lighter place: back up, one step at a time.
        run(pace, {0.0002, 0.00002}, now, 30.0, 180, 180);
        MHF_CHECK((pace.choice() == Pace::Choice{9, 1}));
    }

    // The screen shows fewer than asked for: only those have to be in time.
    {
        Pace pace;
        pace.want(6, 180, 3, 60.0);
        MHF_CHECK(run(pace, {0.001, 0.0002}, now, 20.0, 180, 60) == 0); // 8.2 ms of 16.7
    }

    // Not even the window's resolution in time: half the pictures before less than that.
    {
        Pace pace;
        pace.want(9, 120, 4, 144.0);
        run(pace, {0.001, 0.0005}, now, 10.0, 120, 144); // 9 ms at 4x, of 8.3
        MHF_CHECK((pace.choice() == Pace::Choice{4, 2}));
        run(pace, {0.001, 0.0015}, now, 10.0, 120, 144); // 25 ms at 4x, of 16.7
        MHF_CHECK(pace.choice().every == 2 && pace.choice().scale < 4);
    }

    // 60 a second is not halved: the game's own would be all that is left.
    {
        Pace pace;
        pace.want(4, 60, 3, 60.0);
        run(pace, {0.001, 0.004}, now, 10.0, 60, 60);
        MHF_CHECK(pace.choice().every == 1 && pace.choice().scale < 3);
        // As low as it goes, and no further.
        run(pace, {1.0, 1.0}, now, 30.0, 60, 60);
        MHF_CHECK((pace.choice() == Pace::Choice{1, 1}));
    }

    // One slow moment is a hitch.
    {
        Pace pace;
        pace.want(5, 60, 3, 60.0);
        run(pace, {0.001, 0.0002}, now, 3.0, 60, 60);
        run(pace, {0.050, 0.0002}, now, 0.2, 60, 60);
        run(pace, {0.001, 0.0002}, now, 3.0, 60, 60);
        MHF_CHECK((pace.choice() == Pace::Choice{5, 1}));
    }

    // A load that comes and goes: it does not follow every time.
    {
        Pace pace;
        pace.want(9, 120, 4, 120.0);
        int changes = 0;
        for (int i = 0; i < 30; ++i) {
            changes += run(pace, {0.0005, 0.00015}, now, 2.0, 120, 120);
            changes += run(pace, {0.0005, 0.00003}, now, 2.0, 120, 120);
        }
        MHF_CHECK(changes < 30); // of two minutes
    }

    // A new resolution or rate starts at what was asked for; the same again changes nothing.
    {
        Pace pace;
        pace.want(9, 120, 4, 120.0);
        run(pace, {0.001, 0.0002}, now, 5.0, 120, 120);
        const Pace::Choice low = pace.choice();
        MHF_CHECK(low.scale < 9);
        pace.want(9, 120, 4, 120.0);
        MHF_CHECK(pace.choice() == low);
        pace.want(3, 120, 4, 120.0);
        MHF_CHECK((pace.choice() == Pace::Choice{3, 1}));
    }
    return mhf::test::finish("ps2_between_pace");
}
