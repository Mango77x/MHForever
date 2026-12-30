// No game: a synthetic guest sleeps on the real scheduler while the host pauses it, as the in-game menu does from the
// host poll. The program must not see the time the pause took.
#include "hle_net.hpp"
#include "check.hpp"

#include <chrono>
#include <thread>

namespace {

constexpr std::uint32_t kDelayUs = 60'000;
constexpr std::uint64_t kPauseUs = 400'000;
std::uint64_t g_guest_us = 0; // how long the guest's delay took, by its own clock

void guest(mhf::psp::Runtime &rt, mhf::psp::Context &ctx) {
    const auto *delay = rt.find_hle("ThreadManForUser", 0xCEADEB47u); // sceKernelDelayThread
    MHF_CHECK(delay != nullptr);
    if (delay == nullptr) return;
    const std::uint64_t started = rt.now_us();
    ctx.gpr[4] = kDelayUs;
    delay->handler(rt, ctx);
    g_guest_us = rt.now_us() - started;
}

void test_the_guest_does_not_see_a_pause() {
    mhf::psp::Runtime rt{mhf::psp::RuntimeOptions{}};
    bool paused = false;
    int kept_alive = 0;
    rt.set_pause_hook([&] { ++kept_alive; });
    rt.kernel_host_poll([&] {
        if (paused || rt.now_us() < 10'000) return;
        paused = true;
        rt.hold_time(true);
        const std::uint64_t at = rt.now_us();
        rt.hold_time(true); // holding it twice is holding it once
        std::uint64_t elsewhere = 0;
        std::this_thread::sleep_for(std::chrono::microseconds(kPauseUs));
        std::thread([&] { elsewhere = rt.now_us(); }).join();
        rt.run_pause_hook();
        MHF_CHECK(rt.now_us() == at && elsewhere == at);
        rt.hold_time(false);
        rt.hold_time(false);
        MHF_CHECK(rt.now_us() >= at && rt.now_us() < at + kPauseUs / 2);
    });
    constexpr mhf::psp::FunctionEntry entry{0x08800000u, &guest};
    const mhf::psp::Program program{"host pause fixture", entry.address, 0, {&entry, 1}, {}};
    const auto started = std::chrono::steady_clock::now();
    MHF_CHECK(rt.run(program, "ms0:/pause-test") == 0);
    const auto real = std::chrono::steady_clock::now() - started;
    MHF_CHECK(paused && kept_alive == 1);
    MHF_CHECK(real >= std::chrono::microseconds(kPauseUs));
    MHF_CHECK(g_guest_us >= kDelayUs && g_guest_us < kPauseUs);
}

// What keeps the menu from pausing: the game's ad hoc network, from the moment the game starts it.
void test_the_network_in_use() {
    mhf::psp::Runtime rt{mhf::psp::RuntimeOptions{}};
    MHF_CHECK(!rt.adhoc_in_use());
    auto &net = mhf::psp::hle::net_state(rt);
    net.adhoc_inited = true;
    MHF_CHECK(rt.adhoc_in_use());
    net.adhoc_inited = false;
    (void)net.adhocctl->init();
    MHF_CHECK(rt.adhoc_in_use() && !rt.adhoc_in_hall());
}

} // namespace

int main() {
    test_the_guest_does_not_see_a_pause();
    test_the_network_in_use();
    return mhf::test::finish("host_pause");
}
