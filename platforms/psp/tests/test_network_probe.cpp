#include "network_probe.hpp"
#include "network_diagnostics.hpp"
#include "check.hpp"

int main() {
    mhf::test::ProbeSamples<5> samples;
    MHF_CHECK(!samples.percentile(0.5));
    for (double value : {9., 1., 3., 5., 7., 99., -1.}) samples.add(value);
    MHF_CHECK(samples.size() == 5);
    MHF_CHECK(samples.percentile(0.5) == 5.);
    MHF_CHECK(samples.percentile(0.95) == 9.);
    MHF_CHECK(!samples.percentile(1.1));
    unsigned omitted = 0;
    for (unsigned i = 0; i < 100; ++i) omitted += mhf::test::omit_probe(i);
    MHF_CHECK(omitted == 20);
    MHF_CHECK(mhf::test::probe_delay_ms(0) == 0);
    MHF_CHECK(mhf::test::probe_delay_ms(1) == 12);
    using namespace mhf::psp::hle;
    namespace se = mhf::psp::adhoc::sockerr;
    SocketDiagnostics diagnostics;
    MHF_CHECK(!diagnostics.note(SocketProtocol::Pdp, 0, 0, 100));
    MHF_CHECK(!diagnostics.note(SocketProtocol::Pdp, se::kWouldBlock, 100, 200));
    MHF_CHECK(!diagnostics.note(SocketProtocol::Ptp, se::kDisconnected, 200, 300));
    MHF_CHECK(diagnostics.note(SocketProtocol::Ptp, se::kTimeout, 300, 5'000'100));
    const auto &pdp = diagnostics.counters(SocketProtocol::Pdp);
    const auto &ptp = diagnostics.counters(SocketProtocol::Ptp);
    MHF_CHECK(pdp.calls == 2 && pdp.ok == 1 && pdp.would_block == 1 && pdp.elapsed_us == 200);
    MHF_CHECK(ptp.calls == 2 && ptp.timeout == 1 && ptp.errors == 1 && ptp.max_us == 4'999'800);
    diagnostics.reset();
    MHF_CHECK(diagnostics.counters(SocketProtocol::Pdp).calls == 0);
    MHF_CHECK(diagnostics.counters(SocketProtocol::Ptp).calls == 0);
    return mhf::test::finish("network_probe");
}
