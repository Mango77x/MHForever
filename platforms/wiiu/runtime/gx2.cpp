#include "guest.hpp"
namespace mhf::wiiu {
uint64_t vsync_period() { return kTicksPerSecond * 1001 / 60000; }
namespace {
uint32_t swaps = 0;
uint64_t next_vsync() { return (system_ticks() / vsync_period() + 1) * vsync_period(); }
}
WIIU_FUNCTION(GX2WaitForVsync) { sleep_until(next_vsync()); }
WIIU_FUNCTION(GX2SwapScanBuffers) { ++swaps; after_frame(); }
WIIU_FUNCTION(GX2GetSwapStatus) {
    const uint64_t now = system_ticks() / vsync_period() * vsync_period();
    s32(c->r[3], swaps), s32(c->r[4], swaps), s64(c->r[5], now), s64(c->r[6], now);
}
WIIU_FUNCTION(GX2GetLastSubmittedTimeStamp) { set_pair(c, system_ticks()); }
WIIU_RETURNS(GX2WaitTimeStamp, 1)
WIIU_RETURNS(GX2DrawDone, 1)
}  // namespace mhf::wiiu
