#include "progress_publisher.hpp"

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
} // namespace mhf::mhfu::progress
