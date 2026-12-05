#include "progress_session.hpp"

#include <algorithm>
#include <utility>

namespace mhf::launcher {
namespace progress = mhf::mhfu::progress;

namespace {
Json numeric_array(const std::vector<unsigned> &values) {
    Json::Array result;
    result.reserve(values.size());
    for (const auto value : values) result.emplace_back(static_cast<std::int64_t>(value));
    return Json(std::move(result));
}
} // namespace

ProgressSession::ProgressSession(std::unique_ptr<link::Connection> authenticated,
                                 std::string disc_id, progress::Layout layout)
    : disc_id_(std::move(disc_id)), receiver_(layout) {
    if (disc_id_ == "ULES01213" && layout == progress::Layout::Eu101Candidate)
        connection_ = std::move(authenticated);
}

Json ProgressSession::event() const {
    Json result;
    result["type"] = "hunterProgress";
    result["discId"] = disc_id_;
    result["progress"] = nullptr;
    const auto &current = receiver_.current();
    if (!current || !current->snapshot) return result;
    const auto &s = *current->snapshot;
    Json hunter;
    hunter["slot"] = static_cast<std::int64_t>(current->slot);
    hunter["hunterRank"] = static_cast<std::int64_t>(s.hunter_rank);
    hunter["playSeconds"] = static_cast<std::int64_t>(s.play_seconds);
    hunter["awards"] = numeric_array(s.awards);
    hunter["quests"] = numeric_array(s.quests);
    Json::Array monsters;
    monsters.reserve(s.monsters.size());
    for (const auto &m : s.monsters) {
        Json row;
        row["id"] = static_cast<std::int64_t>(m.id);
        row["kills"] = static_cast<int>(m.kills);
        row["captures"] = static_cast<int>(m.captures);
        row["minSize"] = static_cast<int>(m.min_size);
        row["maxSize"] = static_cast<int>(m.max_size);
        monsters.push_back(std::move(row));
    }
    hunter["monsters"] = Json(std::move(monsters));
    Json payload;
    payload["saved"] = current->saved;
    payload["hunter"] = std::move(hunter);
    result["progress"] = std::move(payload);
    return result;
}

std::optional<Json> ProgressSession::poll(int timeout_ms) {
    if (!connection_) return std::nullopt;
    // Coalesce bursts: at most 16 complete lines per call. Never queue a
    // separate WebView notification for each packet or let a replay win.
    bool changed = false;
    for (unsigned i = 0; i < 16; ++i) {
        const auto line = connection_->receive(i == 0 ? std::clamp(timeout_ms, 0, 1000) : 0);
        if (!line) break;
        if (receiver_.accept(*line)) changed = true;
    }
    if (!connection_->open()) return close();
    if (changed) return event();
    return std::nullopt;
}

Json ProgressSession::close() {
    receiver_.close();
    connection_.reset();
    return event();
}

} // namespace mhf::launcher
