#pragma once

#include "adhoc_sockets.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace mhf::psp::hle {

enum class SocketProtocol { Pdp, Ptp };

// Counts completed HLE waits, not raw TCP operations. No identifiers or
// payload, no allocation, and no sampling of transport state.
struct SocketCallCounters {
    std::uint64_t calls = 0, ok = 0, would_block = 0, timeout = 0, errors = 0;
    std::uint64_t elapsed_us = 0, max_us = 0;

    void note(std::uint32_t status, std::uint64_t duration) {
        ++calls;
        if (status == 0) ++ok;
        else if (status == adhoc::sockerr::kWouldBlock) ++would_block;
        else if (status == adhoc::sockerr::kTimeout) ++timeout;
        else ++errors;
        elapsed_us += duration;
        max_us = std::max(max_us, duration);
    }
};

class SocketDiagnostics {
public:
    // Returns true when the caller should emit and reset the current summary.
    bool note(SocketProtocol protocol, std::uint32_t status, std::uint64_t start, std::uint64_t end) {
        if (!active_) {
            active_ = true;
            window_start_ = end; // rate limit by completion time, even across overlapping guest waits
        }
        counters_[static_cast<std::size_t>(protocol)].note(status, end - start);
        return end - window_start_ >= 5'000'000;
    }
    [[nodiscard]] const SocketCallCounters &counters(SocketProtocol protocol) const {
        return counters_[static_cast<std::size_t>(protocol)];
    }
    void reset() { *this = {}; }

private:
    std::array<SocketCallCounters, 2> counters_{};
    std::uint64_t window_start_ = 0;
    bool active_ = false;
};

} // namespace mhf::psp::hle
