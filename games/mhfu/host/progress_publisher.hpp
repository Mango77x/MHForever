#pragma once

#include "hunter_progress_wire.hpp"
#include "link/link.hpp"

#include <memory>
#include <string>

namespace mhf::mhfu::progress {
inline constexpr const char *progress_environment = "MHF_PROGRESS_LINK";

// One authenticated connection, owned by a single I/O worker. connect and send
// may block: never call from a gameplay hook, render callback or guest thread.
// The runtime currently uses only the initial clear before entering the game.
class Publisher {
public:
    explicit Publisher(std::unique_ptr<link::Connection> connection);
    [[nodiscard]] bool publish(unsigned slot, bool saved, const Snapshot &snapshot);
    [[nodiscard]] bool clear();
    [[nodiscard]] bool open() const { return connection_ && connection_->open(); }
private:
    bool send(Update update);
    std::unique_ptr<link::Connection> connection_;
    std::uint32_t sequence_{};
};
} // namespace mhf::mhfu::progress
