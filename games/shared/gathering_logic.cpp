#include "gathering_logic.hpp"

namespace mhf::shared {
GatheringDecision decide_gathering(const GatheringInput &in) {
    GatheringDecision out;
    if (in.node_index >= 0xffff) return out;
    out.kind = in.carving          ? GatheringKind::carve
               : in.node_type == 3 ? GatheringKind::mining
               : in.node_type == 4 ? GatheringKind::bugs
                                   : GatheringKind::gather;
    if (out.kind == GatheringKind::gather || out.kind == GatheringKind::carve) {
        out.available = !in.exhausted;
        return out;
    }
    for (std::size_t i = 0; i < in.inventory.size() && i < 25; ++i) {
        const auto &item = in.inventory[i];
        const bool tool = out.kind == GatheringKind::mining
                              ? ((item.id >= 0x90 && item.id <= 0x92) || item.id == 0x4c9)
                              : ((item.id >= 0x94 && item.id <= 0x96) || item.id == 0x4ca);
        if (tool && item.count) {
            out.tool_slot = static_cast<std::uint16_t>(i);
            break;
        }
    }
    out.available = !in.exhausted && out.tool_slot.has_value();
    return out;
}

bool gathering_allowed(std::uint8_t group, std::uint8_t action, std::uint8_t phase) {
    if (group != 0) return false;
    // The group 0 actions whose handlers reach the game's own gathering call (game_task, EU).
    switch (action) {
    case 0x08: case 0x1D: // crouching
        return phase == 2;
    case 0x00: case 0x01: case 0x03: case 0x07: case 0x12: case 0x13: case 0x1A: case 0x1F: case 0x20: case 0x22:
    case 0x24: case 0x2C: case 0x3B: case 0x3D: case 0x3F: case 0x45: case 0x46: case 0x49: case 0x74: case 0x76:
        return true;
    default:
        return false;
    }
}

bool GatheringRepeat::update(const GatheringHold &in) {
    if (!in.held) {
        state_ = State::idle;
        return false;
    }
    if (in.pressed) {
        // A real press: the action it starts (the first change of action) is the one to repeat.
        state_ = in.available && in.allowed ? State::starting : State::idle;
        before_ = in.action;
        frames_ = 0;
        return false;
    }
    switch (state_) {
    case State::idle:
        return false;
    case State::starting:
        if (in.action != before_) {
            action_ = in.action;
            state_ = State::acting;
        } else if (++frames_ > kStartFrames) {
            state_ = State::idle;
        }
        return false;
    case State::acting:
        if (in.action == action_) return false;
        state_ = State::repeating;
        frames_ = 0;
        [[fallthrough]];
    case State::repeating:
        if (in.action == action_) {
            state_ = State::acting; // the game started it again
            return false;
        }
        if (!in.available || !in.allowed || ++frames_ > kRetryFrames) {
            state_ = State::idle;
            return false;
        }
        return true;
    }
    return false;
}
std::optional<bool> farm_spot_available(std::uint16_t type, std::uint16_t id, std::span<const std::uint8_t> farm,
                                        const FarmLists &lists) {
    if (farm.size() < kFarmStateSize || type == 0) return std::nullopt;
    for (const FarmList &list : lists) {
        if (list.type != type) continue;
        const std::uint8_t state = farm[list.state];
        std::size_t which = id;
        switch (list.open) {
        case FarmList::Open::always: break;
        case FarmList::Open::up_to:
            if (state < id) return false;
            break;
        case FarmList::Open::level:
            if (state == 0) return false;
            which = state;
            break;
        case FarmList::Open::bit_3:
            if ((state & 8) == 0) return false;
            which = 0;
            break;
        }
        const std::size_t offset = list.first + which * list.size; // its first item; 0 ends a list
        return offset + 1 < farm.size() && (farm[offset] | farm[offset + 1]) != 0;
    }
    return std::nullopt;
}
} // namespace mhf::shared
