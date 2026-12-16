#pragma once

// The host threads a game runs on: the CPU time of the two that set the pace (the game's own, where every PSP thread is a
// fiber, and the drawing one), and which cores a thread may use on a phone.

#include <atomic>
#include <cstdint>

#if defined(__ANDROID__)
#include <sched.h>

#include <array>
#include <cstddef>
#include <cstdio>
#endif

namespace mhf::psp {

// CPU time used so far by the calling thread, in microseconds (0 where the system cannot tell).
std::uint64_t host_thread_cpu_us();
// The game's thread's, as of its last frame.
std::atomic<std::uint64_t> &game_thread_cpu_us();

enum class Cores { Fast, Any };

// A phone's processor has slow cores and fast ones, two to five times apart. The system moves a thread to a fast core when it
// is busy all the time; the game's and the drawing thread are busy for a part of each frame and wait for the rest, so it
// can leave them on slow ones, where that part no longer fits in the frame. Fast keeps the calling thread off the slowest
// cores. Threads start with the cores of the one that starts them: background work goes back to Any.
inline void use_cores([[maybe_unused]] Cores cores) {
#if defined(__ANDROID__)
    constexpr int kMost = 32;
    static const auto speeds = [] {
        std::array<long, kMost> out{};
        for (int i = 0; i < kMost; ++i) {
            char path[80];
            std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
            if (std::FILE *f = std::fopen(path, "r")) {
                if (std::fscanf(f, "%ld", &out[static_cast<std::size_t>(i)]) != 1) out[static_cast<std::size_t>(i)] = 0;
                std::fclose(f);
            }
        }
        return out;
    }();
    long slowest = 0;
    for (const long s : speeds) {
        if (s > 0 && (slowest == 0 || s < slowest)) slowest = s;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    int count = 0;
    for (int i = 0; i < kMost; ++i) {
        const long s = speeds[static_cast<std::size_t>(i)];
        if (s > slowest || (cores == Cores::Any && s > 0)) {
            CPU_SET(i, &set);
            ++count;
        }
    }
    // Both threads need one: with fewer fast cores, or when the system does not say, it decides alone.
    if (slowest > 0 && count >= 2) sched_setaffinity(0, sizeof set, &set);
#endif
}

} // namespace mhf::psp
