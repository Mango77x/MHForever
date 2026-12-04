#pragma once

// Bounded, synthetic probe statistics. Used only by the test executables.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace mhf::test {

template <std::size_t Capacity>
class ProbeSamples {
public:
    void add(double value) {
        if (size_ < Capacity && std::isfinite(value) && value >= 0)
            values_[size_++] = value;
    }
    [[nodiscard]] std::size_t size() const { return size_; }
    [[nodiscard]] std::optional<double> percentile(double q) const {
        if (!size_ || !std::isfinite(q) || q < 0 || q > 1) return {};
        auto sorted = values_;
        std::sort(sorted.begin(), sorted.begin() + size_);
        // Nearest rank, with the minimum at q=0.
        const auto rank = static_cast<std::size_t>(std::ceil(q * size_));
        return sorted[rank ? rank - 1 : 0];
    }
private:
    std::array<double, Capacity> values_{};
    std::size_t size_ = 0;
};

// Every fifth synthetic PDP probe is deliberately not submitted. This is
// application-level omission, not packet loss on the relay's TCP connection.
constexpr bool omit_probe(unsigned sequence) { return sequence % 5 == 4; }
constexpr unsigned probe_delay_ms(unsigned sequence) { return sequence % 2 ? 12 : 0; }

} // namespace mhf::test
