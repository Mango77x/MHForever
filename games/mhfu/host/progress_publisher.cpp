#include "progress_publisher.hpp"

#include <exception>
#include <limits>
#include <utility>

namespace mhf::mhfu::progress {
Publisher::Publisher(std::unique_ptr<link::Connection> connection) : connection_(std::move(connection)) {}

bool Publisher::send(Update update) {
    if (!open() || sequence_ == std::numeric_limits<std::uint32_t>::max()) return false;
    update.sequence = sequence_ + 1;
    const auto line = encode_update(update);
    if (!line) return false;
    if (!connection_->send(*line)) {
        connection_.reset();
        return false;
    }
    sequence_ = update.sequence;
    return true;
}

bool Publisher::publish(unsigned slot, bool saved, const Snapshot &snapshot) {
    return send({0, slot, saved, snapshot});
}
bool Publisher::clear() {
    return send({0, 0, false, std::nullopt});
}
AsyncPublisher::AsyncPublisher(std::unique_ptr<link::Connection> connection) {
    // Refuse to start a sender if the socket cannot be given a finite send timeout.
    if (!connection || !connection->set_send_timeout(250)) {
        stopping_ = true;
        return;
    }
    worker_ = std::thread([this, peer = std::move(connection)]() mutable { run(std::move(peer)); });
}

AsyncPublisher::~AsyncPublisher() { stop(); }

bool AsyncPublisher::enqueue(Update update) {
    // Validate before replacing a pending good update. Sizes are bounded by the wire codec.
    update.sequence = 1;
    if (!encode_update(update)) return false;
    {
        std::lock_guard lock(mutex_);
        if (stopping_) return false;
        pending_ = std::move(update);
    }
    wake_.notify_one();
    return true;
}

bool AsyncPublisher::publish(unsigned slot, bool saved, const Snapshot &snapshot) {
    if (snapshot.awards.size() > award_count || snapshot.quests.size() > quest_count ||
        snapshot.monsters.size() >= monster_slots) return false;
    return enqueue({0, slot, saved, snapshot});
}

bool AsyncPublisher::clear() { return enqueue({0, 0, false, std::nullopt}); }

void AsyncPublisher::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        pending_.reset();
    }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void AsyncPublisher::run(std::unique_ptr<link::Connection> connection) {
    try {
        Publisher publisher(std::move(connection));
        while (true) {
            std::optional<Update> update;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || pending_.has_value(); });
                if (stopping_) break;
                update = std::move(pending_);
                pending_.reset();
            }
            const bool sent = update->snapshot ? publisher.publish(update->slot, update->saved, *update->snapshot)
                                               : publisher.clear();
            if (!sent) break;
        }
    } catch (const std::exception &) {
        // Progress is optional; a worker failure must not terminate the game.
    }
    std::lock_guard lock(mutex_);
    stopping_ = true;
    pending_.reset();
}
} // namespace mhf::mhfu::progress
