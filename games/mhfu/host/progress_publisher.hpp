#pragma once

#include "hunter_progress_wire.hpp"
#include "link/link.hpp"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <string>

namespace mhf::mhfu::progress {
inline constexpr const char *progress_environment = "MHF_PROGRESS_LINK";

// One authenticated connection, owned by a single I/O worker. connect and send
// may block: never call from a gameplay hook, render callback or guest thread.
// The runtime currently publishes only the initial clear.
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
// Latest-state mailbox. At most one unsent update plus one in flight.
// No socket I/O under the mailbox lock; no unbounded history or retry queue.
// A clear supersedes pending snapshots; a later snapshot supersedes a clear.
// This is live presentation, not a durable record of save confirmations.
class AsyncPublisher {
public:
    explicit AsyncPublisher(std::unique_ptr<link::Connection> connection);
    ~AsyncPublisher();
    AsyncPublisher(const AsyncPublisher &) = delete;
    AsyncPublisher &operator=(const AsyncPublisher &) = delete;
    [[nodiscard]] bool publish(unsigned slot, bool saved, const Snapshot &snapshot);
    [[nodiscard]] bool clear();
    // Discard pending state and join the sender. Disconnect invalidates the UI.
    void stop();
private:
    bool enqueue(Update update);
    void run(std::unique_ptr<link::Connection> connection);
    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Update> pending_;
    bool stopping_{false};
    std::thread worker_;
};
} // namespace mhf::mhfu::progress
