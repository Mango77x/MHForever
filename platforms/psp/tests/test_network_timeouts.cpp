// No game or external server: a synthetic guest tests the actual HLE scheduler
// against an unreachable loopback relay. Run in its own process because the
// vendored relay client has a process-global initialization lifetime.
#include "hle_net.hpp"
#include "check.hpp"

#include <string_view>

namespace {

using namespace mhf::psp::adhoc;

// A small synthetic guest entry, not game code. Receive/accept with no sender
// exercises the real HLE wait path on the scheduler, including a bounded timeout.
void guest_timeout(mhf::psp::Runtime &rt, mhf::psp::Context &ctx) {
    auto &s = mhf::psp::hle::net_state(rt);
    const auto pdp = s.sockets->pdp_create(2500);
    const auto ptp = s.sockets->ptp_listen(3500);
    MHF_CHECK(pdp > 0 && ptp > 0);
    if (pdp <= 0 || ptp <= 0) return;
    constexpr std::uint32_t params = 0x08A00000u;
    constexpr std::uint32_t timeout_us = 25'000;
    const auto *recv = rt.find_hle("sceNetAdhoc", 0xDFE53E03u);
    const auto *accept = rt.find_hle("sceNetAdhoc", 0x9DF81198u);
    MHF_CHECK(recv && accept);
    if (!recv || !accept) return;
    rt.memory().store32(params + 32, 8);
    ctx.gpr[4] = static_cast<std::uint32_t>(pdp);
    ctx.gpr[5] = params;
    ctx.gpr[6] = params + 8;
    ctx.gpr[7] = params + 16;
    ctx.gpr[8] = params + 32;
    ctx.gpr[9] = timeout_us;
    ctx.gpr[10] = 1; // nonblocking
    recv->handler(rt, ctx);
    MHF_CHECK(ctx.gpr[2] == sockerr::kWouldBlock);
    ctx.gpr[10] = 0;
    const auto start = rt.kernel().now_us();
    recv->handler(rt, ctx);
    MHF_CHECK(ctx.gpr[2] == sockerr::kTimeout);
    MHF_CHECK(rt.kernel().now_us() - start >= timeout_us);
    MHF_CHECK(rt.memory().load32(params + 32) == 8);

    ctx.gpr[4] = static_cast<std::uint32_t>(ptp);
    ctx.gpr[5] = params;
    ctx.gpr[6] = params + 8;
    ctx.gpr[7] = timeout_us;
    ctx.gpr[8] = 1;
    accept->handler(rt, ctx);
    MHF_CHECK(ctx.gpr[2] == sockerr::kWouldBlock);
    ctx.gpr[8] = 0;
    const auto accept_start = rt.kernel().now_us();
    accept->handler(rt, ctx);
    MHF_CHECK(ctx.gpr[2] == sockerr::kTimeout);
    MHF_CHECK(rt.kernel().now_us() - accept_start >= timeout_us);
    MHF_CHECK(s.sockets->ptp_close(static_cast<int>(ptp)) == 0);
    MHF_CHECK(s.sockets->pdp_delete(static_cast<int>(pdp)) == 0);
}

void test_guest_timeouts(const Sockets::Config &config) {
    mhf::psp::RuntimeOptions options;
    options.adhoc_mac = config.mac;
    mhf::psp::Runtime rt(options);
    auto &state = mhf::psp::hle::net_state(rt);
    state.adhoc_inited = true;
    state.sockets = std::make_unique<Sockets>(config);
    constexpr mhf::psp::FunctionEntry entry{0x08800000u, &guest_timeout};
    const mhf::psp::Program program{"network timeout fixture", entry.address, 0, {&entry, 1}, {}};
    MHF_CHECK(rt.run(program, "ms0:/network-test") == 0);
    const char *enabled = std::getenv("MHF_NET_DIAGNOSTICS");
    for (auto protocol : {mhf::psp::hle::SocketProtocol::Pdp, mhf::psp::hle::SocketProtocol::Ptp}) {
        const auto &counts = state.socket_diagnostics.counters(protocol);
        if (enabled && std::string_view(enabled) == "1") {
            MHF_CHECK(counts.calls == 2 && counts.would_block == 1 && counts.timeout == 1);
            MHF_CHECK(counts.max_us >= 25'000);
        } else {
            MHF_CHECK(counts.calls == 0);
        }
    }
}

} // namespace

int main() {
    Sockets::Config config;
    config.host = "127.0.0.1";
    config.relay_port = 0; // reserved TCP port: no listener can bind it
    config.mac = {0x02, 0x4D, 0x48, 0x46, 0, 5};
    test_guest_timeouts(config);
    return mhf::test::finish("network_timeouts");
}
