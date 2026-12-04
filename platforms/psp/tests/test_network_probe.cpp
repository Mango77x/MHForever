#include "network_probe.hpp"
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
    return mhf::test::finish("network_probe");
}
