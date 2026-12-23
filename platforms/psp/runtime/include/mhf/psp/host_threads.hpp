#pragma once

// The host threads a game runs on: the CPU time of the two that set the pace (the game's own, where every PSP thread is a
// fiber, and the drawing one), and which cores a thread may use on a phone (host/cores.hpp).

#include "host/cores.hpp"

#include <atomic>
#include <cstdint>

namespace mhf::psp {

// CPU time used so far by the calling thread, in microseconds (0 where the system cannot tell).
std::uint64_t host_thread_cpu_us();
// The game's thread's, as of its last frame.
std::atomic<std::uint64_t> &game_thread_cpu_us();

using host::Cores;
using host::use_cores;

} // namespace mhf::psp
