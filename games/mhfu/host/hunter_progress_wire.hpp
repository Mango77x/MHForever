#pragma once

#include "hunter_progress.hpp"

#include <string>
#include <string_view>

namespace mhf::mhfu::progress {

// One versioned line for a future authenticated per-launch local link.
// No raw game memory, names, credentials or file paths cross this boundary.
inline constexpr std::size_t max_progress_line = 8192;

struct Update {
    std::uint32_t sequence{}; // Starts at 1 for each new launch; no wrap.
    unsigned slot{};          // 1..3, or 0 for an explicit invalidation.
    bool saved{};             // True only after a verified successful save.
    std::optional<Snapshot> snapshot;
    bool operator==(const Update &) const = default;
};

[[nodiscard]] std::optional<std::string> encode_update(const Update &update);
[[nodiscard]] std::optional<Update> decode_update(std::string_view line);

// One instance per authenticated game connection. The owner must close it
// on disconnect, game exit, or a switch of disc/session. No global cache.
class Receiver {
public:
    explicit Receiver(Layout layout) : layout_(layout) {}
    [[nodiscard]] bool accept(std::string_view line);
    void close();
    [[nodiscard]] const std::optional<Update> &current() const { return current_; }
private:
    Layout layout_;
    std::uint32_t last_sequence_{};
    bool closed_{};
    std::optional<Update> current_;
};

} // namespace mhf::mhfu::progress
