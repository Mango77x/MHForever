#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace ps2_blend
{
    // A few threads that help the one that owns them with pieces of work that do not depend on each other. With none, it does
    // them all itself, in order. What comes out must not depend on who did what.
    class Crew
    {
    public:
        explicit Crew(unsigned helpers)
        {
            for (unsigned i = 0; i < helpers; ++i)
                m_threads.emplace_back([this] { help(); });
        }
        ~Crew()
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_leaving = true;
            }
            m_work.notify_all();
            for (std::thread &t : m_threads)
                t.join();
        }
        Crew(const Crew &) = delete;
        Crew &operator=(const Crew &) = delete;

        // As many as leave the game's own threads room. A third would gain nothing: the rest goes in order.
        static unsigned helpersFor(unsigned cores) { return std::min(cores / 4u, 2u); }

        size_t hands() const { return m_threads.size() + 1u; }

        void give(std::function<void()> piece)
        {
            if (m_threads.empty())
            {
                piece();
                return;
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_pieces.push_back(std::move(piece));
                ++m_left;
            }
            m_work.notify_one();
        }

        // Helps, and returns when all that was given is done.
        void finish()
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            while (m_left)
                if (!takeOne(lock))
                    m_done.wait(lock, [this] { return !m_left || m_next < m_pieces.size(); });
        }

        // piece(i) for each of `count` things, by whoever is free.
        template <typename Piece>
        void each(size_t count, const Piece &piece)
        {
            std::atomic<size_t> next{0};
            const auto some = [&]
            {
                for (size_t i = next.fetch_add(1); i < count; i = next.fetch_add(1))
                    piece(i);
            };
            for (size_t i = 1; i < std::min(hands(), count); ++i)
                give(some);
            some();
            finish();
        }

        // piece(first, last) over `count` things, in parts of `least` or more.
        template <typename Piece>
        void split(size_t count, size_t least, const Piece &piece)
        {
            const size_t parts = std::clamp<size_t>(count / std::max<size_t>(least, 1u), 1u, hands());
            each(parts, [&](size_t i) { piece(count * i / parts, count * (i + 1u) / parts); });
        }

    private:
        // With the lock, which it lets go of meanwhile.
        bool takeOne(std::unique_lock<std::mutex> &lock)
        {
            if (m_next == m_pieces.size())
                return false;
            const std::function<void()> piece = std::move(m_pieces[m_next++]);
            if (m_next == m_pieces.size())
            {
                m_pieces.clear();
                m_next = 0;
            }
            lock.unlock();
            piece();
            lock.lock();
            if (--m_left == 0u)
                m_done.notify_all();
            return true;
        }

        void help()
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            while (true)
            {
                m_work.wait(lock, [this] { return m_leaving || m_next < m_pieces.size(); });
                if (m_leaving)
                    return;
                takeOne(lock);
            }
        }

        std::vector<std::thread> m_threads;
        std::mutex m_mutex;
        std::condition_variable m_work, m_done;
        std::vector<std::function<void()>> m_pieces;
        size_t m_next = 0, m_left = 0;
        bool m_leaving = false;
    };
}
