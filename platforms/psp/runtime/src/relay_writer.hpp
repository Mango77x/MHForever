#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace mhf::psp::adhoc {

// Keep the suffix of at most one aemu TCP frame. Positive means accepted, zero means
// backpressure, negative means disconnect. The write callback never waits for space.
class RelayWriter {
public:
    std::size_t remaining() const { return frame_.size() - offset_; }

    template<class Write>
    int drain(Write write) {
        if (!remaining()) return 1;
        const int n = write(frame_.data() + offset_, remaining());
        if (n >= 0) {
            offset_ += static_cast<std::size_t>(n);
            if (remaining()) return 0;
        }
        reset();
        return n < 0 ? -1 : 1;
    }

    template<class Header, class Write>
    int send(const Header &header, std::span<const std::uint8_t> data, Write write) {
        const int prior = drain(write);
        if (prior <= 0) return prior;
        frame_.resize(sizeof(header) + data.size());
        std::memcpy(frame_.data(), &header, sizeof(header));
        std::memcpy(frame_.data() + sizeof(header), data.data(), data.size());
        const int result = drain(write);
        if (result != 0) return result;
        if (offset_) return 1; // accepted; the OS owns a prefix and we own the suffix
        reset();
        return 0; // the guest may safely retry with its own buffer
    }

private:
    void reset() { offset_ = 0; frame_.clear(); }
    std::vector<std::uint8_t> frame_;
    std::size_t offset_ = 0;
};
} // namespace mhf::psp::adhoc
