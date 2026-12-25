#include "hold_to_gather.hpp"

#include "mhf/psp/dialog.hpp"
#include "mhf/psp/host.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace mhf::shared {
namespace {

using psprecomp::GuestMemory;

constexpr std::uint32_t kCircle = 0x2000, kSquare = 0x8000;
// Struct offsets that are the same in the games (games/mhfu/host/gathering.cpp).
constexpr std::uint32_t kGameSysPlayerSlot = 0x28, kGameSysMenu = 0x10, kCockpitWindow = 0x52F;
constexpr std::uint32_t kPlayerManagerPlayers = 0x0C, kPlayerSlots = 6;
constexpr std::uint32_t kPlayerPosition = 0x200, kPlayerArea = 0x29A, kPlayerReady = 0x325;
constexpr std::uint32_t kPlayerActionGroup = 0x298, kPlayerAction = 0x299, kPlayerActionPhase = 0x1D5;
constexpr std::uint32_t kPlayerStance = 0x410;
constexpr std::uint8_t kWeaponDrawn = 0x08;
constexpr std::uint32_t kPlayerSize = 0x696, kInventorySlots = 25;
// A gathering spot: its place (3 floats) and radius, then its id, how many times it can still be used and its type.
constexpr std::uint32_t kNodeRadius = 12, kNodeId = 16, kNodeRemaining = 18, kNodeType = 20, kNodeArea = 24;
constexpr std::uint32_t kStaticNodeSize = 24, kMostStaticNodes = 512, kDynamicNodes = 20;
constexpr std::uint16_t kMiningSpot = 3, kBugSpot = 4;
// Pokke Farm.
constexpr std::uint32_t kFarmSpotSize = 24, kFarmSpotType = 2, kFarmSpotId = 0x16;
constexpr std::uint32_t kFarmControlMode = 0, kFarmControlBusy = 0x1A; // both 0 while Square is taken

struct Spot {
    std::uint16_t type = 0, remaining = 0;
};

struct Place {
    float x, y, z;
};

std::optional<Place> place_at(const GuestMemory &m, std::uint32_t address) {
    const Place p{std::bit_cast<float>(m.load32(address)), std::bit_cast<float>(m.load32(address + 4)), std::bit_cast<float>(m.load32(address + 8))};
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return std::nullopt;
    return p;
}

// The game's own test of whether the hunter is at a spot.
bool within_reach(const GuestMemory &m, const Place &hunter, std::uint32_t node) {
    const auto spot = place_at(m, node);
    const float radius = std::bit_cast<float>(m.load32(node + kNodeRadius));
    if (!spot || !std::isfinite(radius) || radius < 0) return false;
    const float dx = hunter.x - spot->x, dz = hunter.z - spot->z;
    return hunter.y >= spot->y - 200 && hunter.y < spot->y + 100 && dx * dx + dz * dz <= radius * radius;
}

// The spots the hunter can use from where they stand: the area's own, then the ones that come and go.
std::optional<Spot> spot_in_reach(psp::Runtime &rt, const psp::Context &ctx, const HoldLayout &at, std::uint32_t player) {
    const GuestMemory &m = rt.memory();
    const auto hunter = place_at(m, player + kPlayerPosition);
    if (!hunter) return std::nullopt;
    const std::uint32_t area = at.wide_area ? m.load16(player + kPlayerArea) : m.load8(player + kPlayerArea);
    std::optional<Spot> used_up;
    const std::uint32_t stage = m.load32(at.stage_manager);
    if (m.contains(stage, 0x64)) {
        psp::Context call = ctx; // the interrupted code keeps its registers
        call.gpr[4] = stage;
        call.gpr[5] = area;
        rt.call(call, at.stage_nodes);
        std::uint32_t node = call.gpr[2];
        for (std::uint32_t i = 0; i < kMostStaticNodes && m.contains(node, kStaticNodeSize); ++i, node += kStaticNodeSize) {
            if (m.load32(node) == 0xBF800000u) break; // x is -1: the end of the list
            if (!within_reach(m, *hunter, node)) continue;
            const Spot spot{m.load16(node + kNodeType), m.load16(node + kNodeRemaining)};
            if (spot.remaining != 0) return spot;
            used_up = spot; // the game takes the first in reach, unless a carcass lies there too
            break;
        }
    }
    const std::uint32_t nodes = m.load32(at.dynamic_nodes);
    if (!m.contains(nodes, 4 + kDynamicNodes * at.dynamic_node_size)) return used_up;
    for (std::uint32_t i = 0; i < kDynamicNodes; ++i) {
        const std::uint32_t node = nodes + 4 + i * at.dynamic_node_size;
        if (m.load16(node + kNodeId) == 0xFFFFu) continue;
        const std::uint32_t node_area = at.wide_area ? m.load16(node + kNodeArea) : m.load8(node + kNodeArea);
        if (node_area != area) continue;
        if (!within_reach(m, *hunter, node)) continue;
        const Spot spot{m.load16(node + kNodeType), m.load16(node + kNodeRemaining)};
        if (spot.remaining != 0) return spot;
        if (!used_up) used_up = spot;
    }
    return used_up;
}

} // namespace

std::optional<std::uint32_t> HoldToGather::player(const GuestMemory &m, std::uint32_t size) const {
    const std::uint32_t sys = m.load32(at_.game_sys), manager = m.load32(at_.player_manager);
    if (!m.contains(sys, kGameSysPlayerSlot + 1) || !m.contains(manager, kPlayerManagerPlayers + kPlayerSlots * 4)) return std::nullopt;
    const std::uint32_t slot = m.load8(sys + kGameSysPlayerSlot);
    if (slot >= kPlayerSlots) return std::nullopt;
    const std::uint32_t player = m.load32(manager + kPlayerManagerPlayers + slot * 4);
    return m.contains(player, size) ? std::optional(player) : std::nullopt;
}

void HoldToGather::pad_updated(psp::Runtime &rt, const psp::Context &ctx) {
    const std::uint32_t held = psp::controller_state(rt).buttons & (kCircle | kSquare);
    const std::uint32_t pressed = held & ~held_;
    held_ = held;
    std::uint32_t press = 0;
    // Any frame the hold cannot follow (a menu, a scene, the button let go, away from a quest or the farm) ends it.
    const bool free = on && held != 0 && !(input_blocked && input_blocked()) &&
                      psp::current_dialog(rt).kind == psp::DialogView::Kind::None;
    if (free && at_.quest_mapped() && rt.overlay_active("_ovl_game_task")) {
        press = quest_press(rt, ctx, held, pressed);
    } else {
        gather_.reset();
        tool_.reset();
    }
    if (free && at_.farm_mapped() && rt.overlay_active("_ovl_lobby_task")) {
        press |= farm_press(rt, held, pressed);
    } else {
        farm_.reset();
    }
    GuestMemory &m = rt.memory();
    if (press != 0 && m.contains(at_.pad_pressed, 4)) m.store32(at_.pad_pressed, m.load32(at_.pad_pressed) | press);
}

std::uint32_t HoldToGather::quest_press(psp::Runtime &rt, const psp::Context &ctx, std::uint32_t held, std::uint32_t pressed) {
    const GuestMemory &m = rt.memory();
    const auto end = [this] {
        gather_.reset();
        tool_.reset();
        return 0u;
    };
    if (!circle && (held & kSquare) == 0) return end();
    const auto hunter = player(m, kPlayerSize);
    if (!hunter) return end();
    const std::uint32_t sys = m.load32(at_.game_sys), cockpit = m.load32(at_.cockpit);
    if (!m.contains(cockpit, at_.cockpit_menu + 1) || !m.contains(cockpit, kCockpitWindow + 1) ||
        m.load8(sys + kGameSysMenu) != 0 || m.load8(cockpit + at_.cockpit_menu) != 0) {
        return end();
    }
    // A message ("... obtained"), an action that is not over or a spot that is not seen for a moment pauses the hold
    // rather than ending it: between two carves or two strikes of the pickaxe the hunter passes through them.
    if (m.load8(cockpit + kCockpitWindow) != 0 || m.load8(*hunter + kPlayerReady) > 1) return 0;
    const auto spot = spot_in_reach(rt, ctx, at_, *hunter);
    if (!spot) return 0;
    const bool takes_tool = spot->type == kMiningSpot || spot->type == kBugSpot;
    const std::uint32_t button = takes_tool ? kSquare : kCircle;
    if (!takes_tool && !circle) return end();
    bool available = spot->remaining != 0;
    if (takes_tool) {
        const std::uint32_t slot = m.load16(*hunter + at_.selected_item), item = sys + at_.inventory + slot * 4;
        const auto &tools = spot->type == kMiningSpot ? at_.pickaxes : at_.bug_nets;
        available = available && slot < kInventorySlots && m.contains(item, 4) && m.load16(item + 2) != 0 &&
                    std::ranges::find(tools, m.load16(item)) != tools.end();
    }
    const std::uint8_t action = m.load8(*hunter + kPlayerAction);
    const bool sheathed = (m.load8(*hunter + kPlayerStance) & kWeaponDrawn) == 0;
    const bool ready = gathering_allowed(m.load8(*hunter + kPlayerActionGroup), action, m.load8(*hunter + kPlayerActionPhase));
    // Between two repeats the hunter is not ready yet, which only pauses the hold; the first press must count.
    const bool first = (pressed & button) != 0;
    GatheringRepeat &repeat = takes_tool ? tool_ : gather_;
    (takes_tool ? gather_ : tool_).reset();
    return repeat.update({(held & button) != 0, first, available, sheathed && (ready || !first), action}) ? button : 0;
}

// Pokke Farm: Square at a spot gathers one item; holding Square presses it again each time the hunter is done, until the
// spot has nothing left.
std::uint32_t HoldToGather::farm_press(psp::Runtime &rt, std::uint32_t held, std::uint32_t pressed) {
    const GuestMemory &m = rt.memory();
    const auto end = [this] {
        farm_.reset();
        return 0u;
    };
    const auto hunter = player(m, at_.farm_spot + 4);
    const std::uint32_t sys = m.load32(at_.game_sys), control = m.load32(at_.farm_control);
    if (!hunter || !m.contains(sys, at_.farm + static_cast<std::uint32_t>(kFarmStateSize)) || !m.contains(control, kFarmControlBusy + 2)) return end();
    const std::uint32_t spot = m.load32(*hunter + at_.farm_spot);
    if (!m.contains(spot, kFarmSpotSize)) return end();
    std::array<std::uint8_t, kFarmStateSize> farm{};
    for (std::size_t i = 0; i < farm.size(); ++i) farm[i] = m.load8(sys + at_.farm + static_cast<std::uint32_t>(i));
    const auto available = farm_spot_available(m.load16(spot + kFarmSpotType), m.load16(spot + kFarmSpotId), farm, at_.farm_lists);
    if (!available) return end();
    // The game takes Square only while the village is free (no gathering under way, no menu or message).
    const bool free = m.load32(control + kFarmControlMode) == 0 && m.load16(control + kFarmControlBusy) == 0;
    const bool repeat = farm_.update({(held & kSquare) != 0, (pressed & kSquare) != 0, *available, true,
                                      farm_action(m.load8(*hunter + kPlayerActionGroup), m.load8(*hunter + kPlayerAction))});
    return repeat && free ? kSquare : 0;
}

} // namespace mhf::shared
