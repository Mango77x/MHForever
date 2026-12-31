#include "wishlist.hpp"

#include "hunter_box.hpp"
#include "loadout_logic.hpp"
#include "loadouts.hpp"
#include "mhfu_region_data.hpp"
#include "../../shared/hall_chat.hpp"

#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

namespace mhf::mhfu {
namespace region = psp::generated::mhfu_region_data;
namespace {

constexpr std::uint64_t kEveryUs = 500'000;
// The equipment box's kinds, by the names the wiki gives them.
constexpr std::array<const char *, 7> kKinds = {"legs", "head", "chest", "arms", "waist", "blade", "gun"};

} // namespace

std::optional<host::Owned> read_owned(psp::Runtime &rt) {
    if constexpr (region::mh_game_sys.has_value()) {
        if (!loadouts_mapped()) return std::nullopt; // the same places, checked for the same releases
        auto &m = rt.memory();
        if (!m.contains(*region::mh_game_sys, 4)) return std::nullopt;
        const std::uint32_t sys = m.load32(*region::mh_game_sys);
        if (sys == 0 || !m.contains(sys, kGameSysWorkingPouch + kPouchSlots * 4)) return std::nullopt;
        if (m.load16(sys + kGameSysName) == 0) return std::nullopt; // the title screen: no hunter yet
        host::Owned owned;
        const auto stacks = [&](std::uint32_t at, std::uint32_t slots) {
            for (std::uint32_t i = 0; i < slots; ++i) {
                const int item = m.load16(at + i * 4), count = static_cast<std::int16_t>(m.load16(at + i * 4 + 2));
                if (item != 0 && count > 0) owned.items[item] += count;
            }
        };
        stacks(sys + kGameSysWorkingPouch, kPouchSlots);
        stacks(sys + kGameSysItemBox, kItemBoxSlots);
        for (std::uint32_t i = 0; i < kEquipmentBoxSlots; ++i) {
            const std::uint32_t at = sys + kGameSysEquipmentBox + i * 12;
            const std::uint8_t kind = m.load8(at + 1);
            if (m.load8(at) != 0 && kind < kKinds.size()) ++owned.pieces[{kKinds[kind], m.load16(at + 2)}];
        }
        return owned;
    }
    return std::nullopt;
}

bool Wishlist::refresh(psp::Runtime &rt) {
    const std::uint64_t now = rt.now_us();
    if (now < next_us_ && next_us_ - now <= kEveryUs) return false;
    next_us_ = now + kEveryUs;
    bool changed = false;
    // Without a hunter the last one and its numbers stay: the launcher goes on showing them.
    if (auto owned = read_owned(rt)) {
        std::string hunter = shared::hunter_name(rt, region::mh_game_sys.value_or(0), kGameSysName);
        if (!host::hunter_key(hunter).empty() && (hunter != hunter_ || owned != owned_)) {
            hunter_ = std::move(hunter);
            owned_ = std::move(owned);
            unwritten_ = changed = true;
        }
    }
    changed = read_wanted() || changed;
    if (unwritten_) write_owned();
    return changed;
}

bool Wishlist::read_wanted() {
    std::error_code ec;
    std::string owner = hunter_;
    auto path = folder_ / host::kWishlistHunters / host::hunter_key(owner) / host::kWishlistWantedFile;
    if (owner.empty() || !std::filesystem::is_regular_file(path, ec)) {
        owner.clear();
        path = folder_ / host::kWishlistWantedFile;
    }
    host::Wanted wanted;
    std::filesystem::file_time_type time{};
    if (std::filesystem::is_regular_file(path, ec)) {
        time = std::filesystem::last_write_time(path, ec);
        if (ec || (path == wanted_path_ && time == wanted_time_)) return false;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto read = host::parse_wanted(text);
        if (!read) return false; // being replaced: the next look has it
        wanted = std::move(*read);
    }
    wanted_path_ = path;
    wanted_time_ = time;
    if (wanted == wanted_ && owner == owner_) return false;
    wanted_ = std::move(wanted);
    owner_ = std::move(owner);
    return true;
}

void Wishlist::write_owned() {
    std::error_code ec;
    const auto folder = folder_ / host::kWishlistHunters / host::hunter_key(hunter_);
    std::filesystem::create_directories(folder, ec);
    const auto path = folder / host::kWishlistOwnedFile;
    auto temp = path;
    temp += ".tmp";
    bool written = false;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << host::format_owned(*owned_);
        out.close();
        written = static_cast<bool>(out);
    }
    if (written) {
        std::filesystem::rename(temp, path, ec); // refused while the launcher reads it: tried again at the next look
        written = !ec;
    }
    unwritten_ = !written;
    if (!written && !failed_) std::fprintf(stderr, "[wishlist] %s could not be written yet\n", path.string().c_str());
    failed_ = !written;
}

} // namespace mhf::mhfu
