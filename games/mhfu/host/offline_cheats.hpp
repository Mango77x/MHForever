#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace mhf::mhfu::debug {

enum class NetworkState { unknown, offline, online };
struct Access {
    NetworkState network = NetworkState::unknown;
    bool isolated_profile = false;
    bool network_disabled = false;
    bool native_verified = false;
    // Increment whenever the access state or loaded character changes, even if it changes back.
    std::uint64_t epoch = 0;
    bool isolated() const noexcept {
        return network == NetworkState::offline && isolated_profile && network_disabled;
    }
    bool allowed() const noexcept { return isolated() && native_verified; }
    bool operator==(const Access &) const = default;
};
enum class Destination { bag, box };
enum class RecoveryState { clean, required, unknown };
struct Request {
    Destination destination;
    std::uint16_t item;
    std::int32_t amount;
    bool operator==(const Request &) const = default;
};
// Game-thread-only port, bound to one isolated profile for its entire lifetime.
// A real adapter must enforce offline isolation, use verified native game functions,
// and never write inventory memory directly. A successful backup is a complete,
// verified, restorable snapshot. Failed backups must retain the previous snapshot.
class InventoryPort {
public:
    virtual ~InventoryPort() = default;
    virtual Access access() const = 0;
    virtual bool valid_item(Destination destination, std::uint16_t item) const = 0;
    virtual std::optional<std::int32_t> quantity(Destination destination, std::uint16_t item) const = 0;
    virtual std::optional<std::int32_t> space(Destination destination, std::uint16_t item) const = 0;
    virtual RecoveryState recovery_state() const = 0;
    virtual bool has_backup() const = 0;
    // Publish a verified snapshot for the expected epoch; preserve prior backup on failure.
    virtual bool backup(const Access &expected) = 0;
    // Persist before any mutation. Clear only after verified save or cold restore.
    virtual bool begin_recovery(const Access &expected) = 0;
    virtual bool finish_recovery(const Access &expected) = 0;
    // Recheck isolation before mutation; use the normal save path and verify persistence.
    virtual bool add_and_save(const Access &expected, Destination destination, std::uint16_t item, std::int16_t amount) = 0;
    virtual bool save_unloaded() const = 0;
    virtual bool restore(const Access &expected) = 0;
};
enum class Result { denied, invalid, unavailable, stale, backup_failed, ready, applied, recovery_required, restored };

// Policy and action orchestration only. No UI, persistent settings, or game memory access.
class OfflineCheats {
public:
    explicit OfflineCheats(InventoryPort &port) : port_(port) {}
    OfflineCheats(const OfflineCheats &) = delete;
    OfflineCheats &operator=(const OfflineCheats &) = delete;
    void set_invincible(bool enabled) {
        invincible_ = observe().allowed() && clean() && enabled;
    }
    std::int32_t filter_damage(bool local_player, std::int32_t delta) {
        observe();
        return invincible_ && local_player && delta < 0 ? 0 : delta;
    }
    Result prepare(Request request) {
        const auto access = observe();
        pending_.reset();
        if (!access.allowed() || !clean()) return Result::denied;
        if ((request.destination != Destination::bag && request.destination != Destination::box) ||
            request.item == 0 || request.amount <= 0 ||
            request.amount > std::numeric_limits<std::int16_t>::max() ||
            !port_.valid_item(request.destination, request.item)) return Result::invalid;
        const auto count = port_.quantity(request.destination, request.item);
        const auto free = port_.space(request.destination, request.item);
        if (!count || !free || *count < 0 || *free < request.amount ||
            *count > std::numeric_limits<std::int32_t>::max() - request.amount) return Result::unavailable;
        if (observe() != access) return Result::stale;
        pending_ = Pending{request, *count, access};
        return Result::ready;
    }
    void cancel() noexcept { pending_.reset(); }
    Result confirm(const Request &request) {
        const auto access = observe();
        const auto pending = pending_;
        pending_.reset();
        if (!access.allowed() || !clean()) return Result::denied;
        if (!pending || pending->access != access || pending->request != request || !matches(*pending)) return Result::stale;
        if (observe() != access) return Result::stale;
        if (!port_.backup(access) || !port_.has_backup()) return Result::backup_failed;
        if (observe() != access || !matches(*pending) || observe() != access) return Result::stale;
        if (!port_.begin_recovery(access) || port_.recovery_state() != RecoveryState::required)
            return Result::recovery_required;
        invincible_ = false;
        if (observe() != access || !matches(*pending) || observe() != access)
            return Result::recovery_required;
        if (!port_.add_and_save(access, request.destination, request.item, static_cast<std::int16_t>(request.amount)))
            return Result::recovery_required;
        if (observe() != access) return Result::recovery_required;
        const auto after = port_.quantity(request.destination, request.item);
        if (!after || *after != pending->before + request.amount || observe() != access)
            return Result::recovery_required;
        if (!port_.finish_recovery(access) || !clean() || observe() != access)
            return Result::recovery_required;
        return Result::applied;
    }
    Result restore(bool confirmed) {
        const auto access = observe();
        pending_.reset();
        if (!confirmed || !port_.has_backup() || !access.isolated() || !port_.save_unloaded() || observe() != access)
            return Result::denied;
        invincible_ = false;
        if (!port_.begin_recovery(access) || port_.recovery_state() != RecoveryState::required ||
            observe() != access || !port_.save_unloaded() || observe() != access)
            return Result::recovery_required;
        if (!port_.restore(access) || observe() != access || !port_.save_unloaded() ||
            observe() != access || !port_.finish_recovery(access) || !clean())
            return Result::recovery_required;
        return Result::restored;
    }
private:
    struct Pending { Request request; std::int32_t before; Access access; };
    Access observe() {
        const auto now = port_.access();
        if (!now.allowed() || !clean() || !last_ || *last_ != now) {
            invincible_ = false;
            pending_.reset();
        }
        last_ = now;
        return now;
    }
    bool matches(const Pending &pending) const {
        const auto &r = pending.request;
        if (port_.access() != pending.access || !port_.valid_item(r.destination, r.item)) return false;
        const auto count = port_.quantity(r.destination, r.item);
        const auto free = port_.space(r.destination, r.item);
        return count && free && *count == pending.before && *free >= r.amount;
    }
    InventoryPort &port_;
    bool clean() const { return port_.recovery_state() == RecoveryState::clean; }
    bool invincible_ = false;
    std::optional<Access> last_;
    std::optional<Pending> pending_;
};
} // namespace mhf::mhfu::debug
