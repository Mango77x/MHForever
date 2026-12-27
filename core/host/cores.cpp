#include "host/cores.hpp"

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#if defined(__ANDROID__)
#include <sched.h>

#include <array>
#include <cstddef>
#include <cstdio>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdlib>
#include <cstring>
#endif

namespace mhf::host {

#if defined(__linux__) // Android too
namespace {
void behind(Cores cores) {
    if (cores == Cores::Background) setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5);
}
} // namespace
#elif !defined(_WIN32)
namespace {
void behind(Cores) {}
} // namespace
#endif

#if defined(__ANDROID__)

// A phone's processor has slow cores and fast ones, two to five times apart. The system moves a thread to a fast core when it
// is busy all the time; the game's and the drawing thread are busy for a part of each frame and wait for the rest, so it
// can leave them on slow ones, where that part no longer fits in the frame. Fast keeps the calling thread off the slowest
// cores.
void use_cores(Cores cores) {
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
        if (s > slowest || (cores != Cores::Fast && s > 0)) {
            CPU_SET(i, &set);
            ++count;
        }
    }
    // Both threads need one: with fewer fast cores, or when the system does not say, it decides alone.
    if (slowest > 0 && count >= 2) sched_setaffinity(0, sizeof set, &set);
    behind(cores);
}

#elif defined(_WIN32)

namespace {

// Asks Windows to run the whole program at the processor's full speed. Without it Windows 11 may hold a program back to save
// power: it decides by the window (one that is covered, minimised or behind another), and on processors with
// performance and efficiency cores it then prefers the slow ones at a low clock. The timers keep their 1 ms too.
void full_speed_process() {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.StateMask = 0; // named in the mask and not in the state: off, whatever Windows would choose
#if defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state)) return;
#endif
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED; // Windows 10 refuses what it does not know
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
}

} // namespace

void use_cores(Cores cores) {
    // Testing aid: MHF_CORES=system leaves every choice to Windows, to compare.
    static const bool ours = [] {
        const char *v = std::getenv("MHF_CORES");
        const bool on = v == nullptr || std::strcmp(v, "system") != 0;
        if (on) full_speed_process();
        return on;
    }();
    if (!ours) return;
    // The threads a picture waits for go before the rest, ours and other programs': the game's and the drawing thread work
    // for a part of each frame, so they never keep a core from anyone for long.
    const HANDLE thread = GetCurrentThread();
    THREAD_POWER_THROTTLING_STATE state{};
    state.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    if (cores == Cores::Fast) state.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED; // and not in the state: full speed
    SetThreadInformation(thread, ThreadPowerThrottling, &state, sizeof state);
    SetThreadPriority(thread, cores == Cores::Fast ? THREAD_PRIORITY_ABOVE_NORMAL : cores == Cores::Any ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
}

#else

void use_cores(Cores cores) { behind(cores); }

#endif

} // namespace mhf::host
