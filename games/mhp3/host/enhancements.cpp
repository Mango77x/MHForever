#include "enhancements.hpp"

#include "../../shared/sharpness_logic.hpp"
#include "action_state.hpp"
#include "mhf/psp/dialog.hpp"
#include "mhf/psp/host.hpp"
#include "mhp3_region_data.hpp"

#include <array>
#include <bit>

namespace mhf::mhp3 {
namespace {

namespace region = psp::generated::mhp3_region_data;
using psprecomp::GuestMemory;

constexpr std::uint32_t kGameSysPlayerId = 0x26, kPlayers = 0x08, kPlayerSlots = 6;
// Player. The weapon (its type and what follows) and the fields after it are later in the HD Ver.: from the weapon's type.
constexpr std::uint32_t kPosition = 0x80;       // f32 x, y, z
constexpr std::uint32_t kArea = 0xD6;           // u8: the area of the quest's map the hunter is in
constexpr std::uint32_t kActionGroup = 0x18C, kAction = 0x18D; // u8 each: 0 and 0 while standing
constexpr std::uint16_t kCrouched = 0x1F; // in group 0
constexpr std::uint8_t kGroupMoving = 1; // walking, running and coming to a stop; gathering is in group 0, being hit in 6
constexpr std::uint32_t kWeaponFromType = 0xFFFFFFFFu;         // the weapon starts a byte before its type
constexpr std::uint32_t kMostFromType = 0x5CC - 0x479;         // s16: the most the blade holds
constexpr std::uint32_t kLeftFromType = 0x1416 - 0x479;        // s16: what is left of it, set as a quest starts
constexpr std::uint32_t kRecordBar = 8;                        // u8 in the weapon's record: its sharpness bar
constexpr std::uint32_t kBarSize = 12;
constexpr std::int16_t kBarTop = 400; // where the last colour ends, which the bars leave out
// The kinds of weapon without a blade, as the game's own test has them: the bowguns, the bow and one never worn.
constexpr bool has_blade(std::uint8_t type) { return !(type >= 9 && type <= 11) && type != 15; }

// GatherSpot: a place to gather, carve, mine or catch bugs. The game keeps one per place of the quest and sets the
// player's pointer (mh_player_gather_spot) to the one a press of Circle chooses.
constexpr std::uint32_t kSpotPosition = 0x10; // f32 x, y, z
constexpr std::uint32_t kSpotRadius = 0x24, kSpotHeight = 0x28; // f32 each
constexpr std::uint32_t kSpotArea = 0x30;     // u8
constexpr std::uint32_t kSpotUses = 0x31;     // u8: how many times it can still be used (0xFF: always)
constexpr std::uint32_t kSpotOpen = 0x32;     // u8: 0 once it is used up
constexpr std::uint32_t kSpotSize = 0x40;

constexpr std::uint32_t kCircle = 0x2000;

std::optional<std::uint32_t> local_player(const GuestMemory &m, std::uint32_t size) {
    if (!region::mh_game_sys || !region::mh_player_manager) return std::nullopt;
    const std::uint32_t sys = m.load32(*region::mh_game_sys), manager = m.load32(*region::mh_player_manager);
    if (!m.contains(sys, kGameSysPlayerId + 1) || !m.contains(manager, kPlayers + kPlayerSlots * 4)) return std::nullopt;
    const std::uint32_t slot = m.load8(sys + kGameSysPlayerId);
    if (slot >= kPlayerSlots) return std::nullopt;
    const std::uint32_t player = m.load32(manager + kPlayers + slot * 4);
    return m.contains(player, size) ? std::optional(player) : std::nullopt;
}

float load_float(const GuestMemory &m, std::uint32_t address) { return std::bit_cast<float>(m.load32(address)); }

// The game's own test of whether the hunter can use a spot from where they stand, and that it is not used up.
bool spot_available(const GuestMemory &m, std::uint32_t player, std::uint32_t spot) {
    if (spot == 0 || !m.contains(spot, kSpotSize)) return false;
    if (m.load8(spot + kSpotOpen) == 0 || m.load8(spot + kSpotUses) == 0 || m.load8(spot + kSpotArea) != m.load8(player + kArea)) return false;
    const float dx = load_float(m, player + kPosition) - load_float(m, spot + kSpotPosition);
    const float dy = load_float(m, player + kPosition + 4) - load_float(m, spot + kSpotPosition + 4);
    const float dz = load_float(m, player + kPosition + 8) - load_float(m, spot + kSpotPosition + 8);
    const float radius = load_float(m, spot + kSpotRadius), half = 0.5f * load_float(m, spot + kSpotHeight);
    return dy >= -half && dy < half && dx * dx + dz * dz <= radius * radius;
}

} // namespace

bool sharpness_mapped() {
    return region::mh_game_sys && region::mh_player_manager && region::mh_quest_menu && region::mh_player_weapon_type &&
           region::mh_weapon_record && region::mh_sharpness_bars && region::mh_pad_pressed;
}

bool hold_to_gather_mapped() {
    return region::mh_game_sys && region::mh_player_manager && region::mh_quest_menu && region::mh_player_gather_spot &&
           region::mh_pad_pressed;
}

std::optional<float> sharpness_left(psp::Runtime &rt, const psp::Context &ctx) {
    if (!sharpness_mapped()) return std::nullopt;
    const auto now = action_state(rt).now;
    if (now != host::when::kDrawn && now != host::when::kSheathed) return std::nullopt; // only in a quest, no menu open
    const std::uint32_t type_at = *region::mh_player_weapon_type;
    const auto &m = rt.memory();
    const auto player = local_player(m, type_at + kLeftFromType + 2);
    if (!player) return std::nullopt;
    const std::uint32_t type = *player + type_at;
    if (!has_blade(m.load8(type))) return std::nullopt;
    const auto most = static_cast<std::int16_t>(m.load16(type + kMostFromType));
    const auto left = static_cast<std::int16_t>(m.load16(type + kLeftFromType));
    if (most <= 0 || left < 0) return std::nullopt;
    psp::Context call = ctx; // the interrupted code keeps its registers
    call.gpr[4] = 0;
    call.gpr[5] = type + kWeaponFromType;
    rt.call(call, *region::mh_weapon_record);
    const std::uint32_t record = call.gpr[2];
    if (record == 0 || !m.contains(record, kRecordBar + 1)) return std::nullopt;
    const std::uint32_t bar = *region::mh_sharpness_bars + m.load8(record + kRecordBar) * kBarSize;
    if (!m.contains(bar, kBarSize)) return std::nullopt;
    std::array<std::int16_t, shared::kSharpnessColours> ends{};
    for (std::uint32_t i = 0; i + 1 < ends.size(); ++i) ends[i] = static_cast<std::int16_t>(m.load16(bar + i * 2));
    ends.back() = kBarTop;
    const auto level = shared::sharpness_level(shared::sharpness_bar_from_ends(ends, most), static_cast<std::uint32_t>(left));
    return level ? std::optional(shared::sharpness_steps(level->left)) : std::nullopt;
}

void HoldToGather::pad_updated(psp::Runtime &rt) {
    const bool held = (psp::controller_state(rt).buttons & kCircle) != 0, pressed = held && !held_;
    held_ = held;
    if (!on || !held || !hold_to_gather_mapped() || (input_blocked && input_blocked()) ||
        psp::current_dialog(rt).kind != psp::DialogView::Kind::None || action_state(rt).now != host::when::kSheathed) {
        repeat_.reset();
        return;
    }
    auto &m = rt.memory();
    const auto player = local_player(m, *region::mh_player_gather_spot + 4);
    if (!player) return repeat_.reset();
    // What the hunter does; standing, crouching and moving, from which a press starts gathering, are 0.
    const std::uint8_t group = m.load8(*player + kActionGroup);
    auto action = static_cast<std::uint16_t>((group << 8u) | m.load8(*player + kAction));
    if (group == kGroupMoving || action == kCrouched) action = 0;
    // The game chooses the spot when it takes the press, so the first one counts as at a spot: it is looked at when the
    // action it started has ended.
    const bool available = pressed || spot_available(m, *player, m.load32(*player + *region::mh_player_gather_spot));
    if (repeat_.update({held, pressed, available, action == 0, action})) {
        m.store32(*region::mh_pad_pressed, m.load32(*region::mh_pad_pressed) | kCircle);
    }
}

} // namespace mhf::mhp3
