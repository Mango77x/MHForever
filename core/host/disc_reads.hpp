// Where the game reads its disc, for the drawing thread to know what is being loaded (texture_use.hpp). A run of reads,
// each going on where the one before ended, counts once.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace mhf::host {

class DiscReads {
public:
    // Nothing is kept until someone asks for it.
    void listen(bool on) {
        std::lock_guard lock(mutex_);
        on_ = on;
        runs_.clear();
        ends_.fill(~0ull);
    }
    // On the game's thread, at every read: the byte of the disc it begins at.
    void note(std::uint64_t offset, std::uint64_t size) {
        if (!on_.load(std::memory_order_relaxed)) return;
        std::lock_guard lock(mutex_);
        // Several files are read in turns, music among them: any of the last runs may go on.
        if (const auto run = std::find(ends_.begin(), ends_.end(), offset); run != ends_.end()) {
            *run = offset + size;
            return;
        }
        ends_[next_++ % ends_.size()] = offset + size;
        if (runs_.size() < kMost) runs_.push_back(static_cast<std::uint32_t>(offset / 2048u));
    }
    // The sectors of the runs begun since the last call.
    std::vector<std::uint32_t> take() {
        std::lock_guard lock(mutex_);
        return std::exchange(runs_, {});
    }

private:
    static constexpr std::size_t kMost = 4096;
    std::atomic<bool> on_{false};
    std::mutex mutex_;
    std::vector<std::uint32_t> runs_;
    std::array<std::uint64_t, 8> ends_{};
    std::size_t next_ = 0;
};

inline DiscReads &disc_reads() {
    static DiscReads reads;
    return reads;
}

} // namespace mhf::host
