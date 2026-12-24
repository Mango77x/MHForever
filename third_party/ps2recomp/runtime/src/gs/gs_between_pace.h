#pragma once

#include <algorithm>
#include <vector>

namespace ps2_blend
{
    // How much is drawn for every picture shown with the pictures in between, so that the card has each one in time. All of
    // the scene is drawn again for each, at the player's resolution, and a card that cannot do that as often as asked shows
    // them unevenly and holds the game back. So the time the card takes is measured, and while it is too long the resolution
    // goes down, first to no less than the window has; then half the pictures go, then more resolution. It comes back when
    // there is room.
    class Pace
    {
    public:
        struct Choice
        {
            int scale = 1;
            int every = 1; // one of so many of the pictures asked for
            bool operator==(const Choice &) const = default;
        };

        // The player's resolution and rate, the least resolution that fills the window, and how many pictures a second the
        // screen shows (0: not known). Starts again when something changed.
        void want(int scale, int rate, int fills, double refresh)
        {
            if (scale == m_scale && rate == m_rate && fills == m_fills && refresh == m_refresh)
                return;
            m_scale = scale;
            m_rate = rate;
            m_fills = fills;
            m_refresh = refresh;
            const double shown = refresh > 1.0 ? std::min<double>(rate, refresh) : rate;
            m_time = 1.0 / std::max(shown, 1.0);
            m_choices.clear();
            const int least = std::clamp(fills, 1, scale);
            for (int s = scale; s >= least; --s)
                m_choices.push_back({s, 1});
            const int every = shown >= 100.0 ? 2 : 1;
            if (every > 1)
                m_choices.push_back({least, every});
            for (int s = least - 1; s >= 1; --s)
                m_choices.push_back({s, every});
            m_at = 0;
            m_hold = kFirstHold;
            restart(0.0);
        }

        const Choice &choice() const { return m_choices[m_at]; }
        // The share of its time that the card needed lately.
        double load() const { return m_load; }

        // The card took `seconds` for a picture drawn as `drawn`; `now` is any clock, in seconds.
        void took(const Choice &drawn, double seconds, double now)
        {
            if (!(drawn == choice()))
                return; // asked for before the last change
            if (m_since <= 0.0 || now - m_last > 0.5) // nothing was drawn for a while: a loading screen, the menu
                restart(now);
            m_last = now;
            m_sum += seconds;
            ++m_count;
            if (now - m_since < kLook)
                return;
            m_load = m_sum / m_count / share(choice());
            m_since = now;
            m_sum = 0.0;
            m_count = 0;
            if (m_load > kTooMuch)
            {
                m_roomy = 0.0;
                if (++m_over < 2)
                    return; // a hitch
                if (m_raised > 0.0 && now - m_raised < 10.0)
                    m_hold = std::min(m_hold * 2.0, kLongestHold); // it had just come back up
                size_t to = m_at;
                while (to + 1u < m_choices.size() && guess(m_choices[to]) > kEnough)
                    ++to;
                move(to, now);
                m_raised = 0.0;
                return;
            }
            m_over = 0;
            if (m_raised > 0.0 && now - m_raised > 60.0)
                m_hold = kFirstHold;
            // The guess is for the pixels alone, so on the way up it is never too low.
            if (m_at == 0u || guess(m_choices[m_at - 1u]) > kEnough)
            {
                m_roomy = 0.0;
                return;
            }
            m_roomy += kLook;
            if (m_roomy < m_hold)
                return;
            move(m_at - 1u, now);
            m_raised = now;
        }

    private:
        static constexpr double kLook = 0.25, kTooMuch = 0.85, kEnough = 0.7, kFirstHold = 1.0, kLongestHold = 30.0;

        double share(const Choice &c) const { return m_time * c.every; }
        double guess(const Choice &c) const
        {
            const Choice &from = choice();
            return m_load * (c.scale * c.scale * from.every) / static_cast<double>(from.scale * from.scale * c.every);
        }
        void restart(double now)
        {
            m_since = m_last = now;
            m_sum = m_roomy = 0.0;
            m_count = m_over = 0;
        }
        void move(size_t to, double now)
        {
            m_at = to;
            restart(now);
        }

        std::vector<Choice> m_choices{Choice{}};
        size_t m_at = 0u;
        int m_scale = 0, m_rate = 0, m_fills = 0;
        double m_refresh = 0.0, m_time = 1.0 / 60.0;
        double m_since = 0.0, m_last = 0.0, m_sum = 0.0, m_load = 0.0;
        double m_roomy = 0.0, m_raised = 0.0, m_hold = kFirstHold;
        int m_count = 0, m_over = 0;
    };
}
