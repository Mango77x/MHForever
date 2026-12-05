#pragma once

#include "json.hpp"
#include "hunter_progress_wire.hpp"
#include "link/link.hpp"

#include <memory>
#include <optional>
#include <string>

namespace mhf::launcher {

// Owns one already authenticated per-launch connection from link::Server::accept.
// The owner must use a dedicated worker (not a game/render/UI thread) and call
// close() on launch exit or disc change. No reconnect, persistence or network
// setup is performed here. Only the EU candidate layout is permitted.
class ProgressSession {
public:
    explicit ProgressSession(std::unique_ptr<link::Connection> authenticated,
                             std::string disc_id, mhfu::progress::Layout layout);
    [[nodiscard]] std::optional<Json> poll(int timeout_ms = 0);
    // Always returns a clear event for the UI, including on explicit teardown.
    [[nodiscard]] Json close();
    [[nodiscard]] bool open() const { return connection_ != nullptr; }
private:
    [[nodiscard]] Json event() const;
    std::string disc_id_;
    mhfu::progress::Receiver receiver_;
    std::unique_ptr<link::Connection> connection_;
};

} // namespace mhf::launcher
