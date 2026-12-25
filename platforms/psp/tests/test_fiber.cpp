// The fibers every PSP thread runs on: switching back and forth keeps each fiber's locals and floating point values, a
// fiber's stack is usable to its depth, and many fibers interleave in order. Built once with the platform's fibers and,
// on Linux, once more with the hand-written switch Android uses (MHF_FIBER_ASM).

#include "fiber.hpp"

#include "check.hpp"

#include <cstdint>
#include <memory>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using mhf::psp::Fiber;

namespace {

std::unique_ptr<Fiber> g_main;

struct Worker {
    std::unique_ptr<Fiber> fiber;
    int id{};
    std::vector<int> *log{};
    std::uint64_t sum{};
    double product{1.0};
};

// Recursion deep enough to need real stack, with a switch at the bottom.
std::uint64_t descend(Worker &w, int depth) {
    volatile std::uint64_t frame[16];
    for (int i = 0; i < 16; ++i) frame[i] = static_cast<std::uint64_t>(depth * 16 + i);
    if (depth == 0) {
        Fiber::switch_to(*w.fiber, *g_main);
        return 0;
    }
    std::uint64_t total = descend(w, depth - 1);
    for (int i = 0; i < 16; ++i) total += frame[i];
    return total;
}

void worker_entry(void *argument) {
    auto &w = *static_cast<Worker *>(argument);
    for (int round = 0; round < 50; ++round) {
        const std::uint64_t local = static_cast<std::uint64_t>(w.id) * 1000003u + static_cast<std::uint64_t>(round);
        const double factor = 1.0 + 1.0 / (w.id + round + 2);
        w.log->push_back(w.id);
        Fiber::switch_to(*w.fiber, *g_main);
        w.sum += local; // `local` and `factor` live across the switch
        w.product *= factor;
    }
    w.sum += descend(w, 200);
    for (;;) Fiber::switch_to(*w.fiber, *g_main);
}

#if defined(_WIN32)
// Whether the running fiber's stack still ends in a guard page: without one, an overflow writes over other memory.
bool g_guarded = false;
void guard_entry(void *argument) {
    auto &fiber = *static_cast<std::unique_ptr<Fiber> *>(argument);
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    MEMORY_BASIC_INFORMATION region{};
    for (ULONG_PTR at = low; at < high && VirtualQuery(reinterpret_cast<void *>(at), &region, sizeof region) != 0;
         at = reinterpret_cast<ULONG_PTR>(region.BaseAddress) + region.RegionSize) {
        if (region.State == MEM_COMMIT && (region.Protect & PAGE_GUARD) != 0) g_guarded = true;
    }
    for (;;) Fiber::switch_to(*fiber, *g_main);
}
#endif

} // namespace

int main() {
    g_main = Fiber::from_current_thread();
#if defined(_WIN32)
    for (const std::size_t size : {std::size_t{256} * 1024, std::size_t{16} * 1024 * 1024}) {
        std::unique_ptr<Fiber> fiber;
        fiber = std::make_unique<Fiber>(size, &guard_entry, &fiber);
        g_guarded = false;
        Fiber::switch_to(*g_main, *fiber);
        MHF_CHECK(g_guarded);
    }
#endif
    std::vector<int> log;
    constexpr int kWorkers = 8;
    std::vector<std::unique_ptr<Worker>> workers;
    for (int i = 0; i < kWorkers; ++i) {
        auto w = std::make_unique<Worker>();
        w->id = i;
        w->log = &log;
        w->fiber = std::make_unique<Fiber>(256 * 1024, &worker_entry, w.get());
        workers.push_back(std::move(w));
    }

    volatile double seed = 0.1;
    const double main_value = seed * 3.0; // kept in a register across the switches below
    for (int round = 0; round < 51; ++round) {
        for (auto &w : workers) Fiber::switch_to(*g_main, *w->fiber);
    }
    for (auto &w : workers) Fiber::switch_to(*g_main, *w->fiber); // back from the deep recursion's end

    MHF_CHECK(log.size() == static_cast<std::size_t>(kWorkers * 50));
    for (std::size_t i = 0; i < log.size(); ++i) MHF_CHECK(log[i] == static_cast<int>(i % kWorkers));

    for (auto &w : workers) {
        std::uint64_t sum = 0;
        double product = 1.0;
        for (int round = 0; round < 50; ++round) {
            sum += static_cast<std::uint64_t>(w->id) * 1000003u + static_cast<std::uint64_t>(round);
            product *= 1.0 + 1.0 / (w->id + round + 2);
        }
        // The recursion's frames, read back after it was parked at its bottom, are in the sum too.
        for (int depth = 1; depth <= 200; ++depth) {
            for (int i = 0; i < 16; ++i) sum += static_cast<std::uint64_t>(depth * 16 + i);
        }
        MHF_CHECK(w->sum == sum);
        MHF_CHECK(w->product == product);
    }
    MHF_CHECK(main_value == seed * 3.0);
    return mhf::test::finish(MHF_FIBER_TEST_NAME);
}
