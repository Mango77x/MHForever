#include "offline_cheats.hpp"
#include "check.hpp"

using namespace mhf::mhfu::debug;
namespace {
struct FakePort final : InventoryPort {
    Access state{NetworkState::offline, true, true, true, 1};
    int count = 2, capacity = 10, saved = -1, writes = 0, backups = 0;
    bool fail_backup = false, partial = false, fail_save = false, connect_on_backup = false;
    bool unloaded = false, fail_restore = false, missing = false;
    Access access() const override { return state; }
    bool valid_item(Destination destination, std::uint16_t item) const override {
        return (destination == Destination::bag || destination == Destination::box) && item == 1;
    }
    std::optional<std::int32_t> quantity(Destination, std::uint16_t) const override {
        return missing ? std::nullopt : std::optional<std::int32_t>{count};
    }
    std::optional<std::int32_t> space(Destination, std::uint16_t) const override { return capacity - count; }
    RecoveryState recovery = RecoveryState::clean;
    bool fail_marker = false, fail_finish = false;
    RecoveryState recovery_state() const override { return recovery; }
    bool has_backup() const override { return saved >= 0; }
    bool begin_recovery(const Access &expected) override {
        if (state != expected || fail_marker) return false;
        recovery = RecoveryState::required;
        return true;
    }
    bool finish_recovery(const Access &expected) override {
        if (state != expected || fail_finish) return false;
        recovery = RecoveryState::clean;
        return true;
    }
    bool backup(const Access &expected) override {
        if (state != expected) return false;
        ++backups;
        if (fail_backup) return false;
        saved = count;
        if (connect_on_backup) { state.network = NetworkState::online; ++state.epoch; }
        return true;
    }
    bool add_and_save(const Access &expected, Destination, std::uint16_t, std::int16_t amount) override {
        if (state != expected || recovery != RecoveryState::required) return false;
        ++writes;
        count += partial ? amount - 1 : amount;
        return !fail_save;
    }
    bool save_unloaded() const override { return unloaded; }
    bool restore(const Access &expected) override {
        if (state != expected || !unloaded || recovery != RecoveryState::required) return false;
        if (saved < 0 || fail_restore) return false;
        count = saved;
        return true;
    }
};
} // namespace
int main() {
    FakePort p;
    OfflineCheats cheats(p);
    const Request add{Destination::bag, 1, 3};
    const Request box{Destination::box, 1, 2};
    MHF_CHECK(cheats.filter_damage(true, -10) == -10);
    cheats.set_invincible(true);
    MHF_CHECK(cheats.filter_damage(true, -10) == 0);
    MHF_CHECK(cheats.filter_damage(false, -10) == -10);
    MHF_CHECK(cheats.filter_damage(true, 10) == 10);
    MHF_CHECK(cheats.filter_damage(true, 0) == 0);
    cheats.set_invincible(false);
    MHF_CHECK(cheats.filter_damage(true, -10) == -10);
    cheats.set_invincible(true);
    p.state.network = NetworkState::online;
    MHF_CHECK(cheats.filter_damage(true, -10) == -10);
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.state.network = NetworkState::offline;
    ++p.state.epoch;
    MHF_CHECK(cheats.filter_damage(true, -10) == -10);
    p.state.network_disabled = false;
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.state.network_disabled = true;
    p.state.native_verified = false;
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.state.native_verified = true;
    p.state.isolated_profile = false;
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.state.isolated_profile = true;
    p.state.network = NetworkState::unknown;
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.state.network = NetworkState::offline;
    MHF_CHECK(cheats.prepare({Destination::bag, 0, 1}) == Result::invalid);
    MHF_CHECK(cheats.prepare({Destination::bag, 2, 1}) == Result::invalid);
    MHF_CHECK(cheats.prepare({Destination::bag, 1, 0}) == Result::invalid);
    MHF_CHECK(cheats.prepare({Destination::bag, 1, -1}) == Result::invalid);
    MHF_CHECK(cheats.prepare({Destination::bag, 1, 32768}) == Result::invalid);
    MHF_CHECK(cheats.prepare({Destination::bag, 1, 9}) == Result::unavailable);
    p.missing = true;
    MHF_CHECK(cheats.prepare(add) == Result::unavailable);
    p.missing = false;
    MHF_CHECK(cheats.confirm(add) == Result::stale);
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    cheats.cancel();
    MHF_CHECK(cheats.confirm(add) == Result::stale);
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(box) == Result::stale);
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    ++p.state.epoch;
    MHF_CHECK(cheats.confirm(add) == Result::stale);
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    ++p.count;
    MHF_CHECK(cheats.confirm(add) == Result::stale);
    --p.count;
    MHF_CHECK(p.writes == 0 && p.backups == 0);
    p.fail_backup = true;
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(add) == Result::backup_failed);
    MHF_CHECK(p.writes == 0);
    p.fail_backup = false;
    p.connect_on_backup = true;
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(add) == Result::stale);
    MHF_CHECK(p.writes == 0);
    p.connect_on_backup = false;
    p.state.network = NetworkState::offline;
    ++p.state.epoch;
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(add) == Result::applied);
    MHF_CHECK(p.count == 5 && p.saved == 2 && p.writes == 1);
    MHF_CHECK(cheats.confirm(add) == Result::stale);
    MHF_CHECK(cheats.restore(true) == Result::denied);
    p.unloaded = true;
    MHF_CHECK(cheats.restore(false) == Result::denied);
    MHF_CHECK(cheats.restore(true) == Result::restored);
    MHF_CHECK(p.count == 2);
    p.unloaded = false;
    p.partial = true;
    MHF_CHECK(cheats.prepare(box) == Result::ready);
    MHF_CHECK(cheats.confirm(box) == Result::recovery_required);
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.unloaded = true;
    p.fail_restore = true;
    MHF_CHECK(cheats.restore(true) == Result::recovery_required);
    p.fail_restore = false;
    MHF_CHECK(cheats.restore(true) == Result::restored);
    MHF_CHECK(p.count == 2);
    p.unloaded = false;
    p.partial = false;
    p.fail_save = true;
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(add) == Result::recovery_required);
    MHF_CHECK(cheats.prepare(add) == Result::denied);
    p.unloaded = true;
    p.state.native_verified = false;
    MHF_CHECK(cheats.restore(true) == Result::restored);
    MHF_CHECK(p.count == 2);
    p.state.native_verified = true;
    p.unloaded = false;
    p.fail_save = false;
    p.fail_marker = true;
    const auto before = p.writes;
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(add) == Result::recovery_required);
    MHF_CHECK(p.writes == before);
    p.fail_marker = false;
    p.fail_finish = true;
    MHF_CHECK(cheats.prepare(add) == Result::ready);
    MHF_CHECK(cheats.confirm(add) == Result::recovery_required);
    OfflineCheats restarted(p);
    MHF_CHECK(restarted.prepare(add) == Result::denied);
    restarted.set_invincible(true);
    MHF_CHECK(restarted.filter_damage(true, -10) == -10);
    p.unloaded = true;
    p.fail_finish = false;
    MHF_CHECK(restarted.restore(true) == Result::restored);
    p.recovery = RecoveryState::unknown;
    MHF_CHECK(restarted.prepare(add) == Result::denied);
    return mhf::test::finish("mhfu_offline_cheats");
}
