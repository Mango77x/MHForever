#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace mhf::shared {
enum class GatheringKind { none, gather, mining, bugs, carve };
struct GatheringItem {
    std::uint16_t id{}, count{};
};
struct GatheringInput {
    std::uint32_t node_index = 0xffff;
    std::uint16_t node_type{};
    std::span<const GatheringItem> inventory;
    bool exhausted = false, carving = false;
};
struct GatheringDecision {
    GatheringKind kind = GatheringKind::none;
    std::optional<std::uint16_t> tool_slot;
    bool available = false;
};
GatheringDecision decide_gathering(const GatheringInput &input);

// Whether the game itself takes a press on a spot from what the hunter is doing: standing, walking, running, crouched...
// but not thrown in the air, lying down, getting up, rolling or already gathering. The action group is the u8 at +0x298,
// the action the u8 at +0x299 and its phase the u8 at +0x1D5 (crouching down is 0 and 1, crouched is 2).
bool gathering_allowed(std::uint8_t group, std::uint8_t action, std::uint8_t phase);

// Hold to gather: while Circle stays held after a press that started gathering, carving, mining or catching bugs, the
// game is given a new press each time that action ends, until the spot is used up or Circle is let go. The game starts
// the action as it does for a press, with its own animation.
struct GatheringHold {
    bool held = false;      // Circle is held
    bool pressed = false;   // a real press this frame (not one the hold gave)
    bool available = false; // a target in reach that can be used now
    bool allowed = false;   // the game takes Circle as using it, not as an attack: the weapon is sheathed
    std::uint16_t action{}; // the hunter's action (at Pokke Farm, the action group and its step: farm_action)
};
// Pokke Farm starts a gathering by setting the hunter's action group (u8 at +0x298, 8 for the farm) and its step (u8 at
// +0x299). Mining's step is 0, as standing still is, so the hold follows both.
constexpr std::uint16_t farm_action(std::uint8_t group, std::uint8_t step) {
    return static_cast<std::uint16_t>(group | step << 8);
}
class GatheringRepeat {
public:
    // How long the press may take to start the action, and how long the hold keeps pressing once it has ended.
    static constexpr int kStartFrames = 30, kRetryFrames = 60;
    // Once a frame; true when the game should see a Circle press next frame.
    bool update(const GatheringHold &in);
    void reset() { state_ = State::idle; }

private:
    enum class State { idle, starting, acting, repeating };
    State state_ = State::idle;
    std::uint16_t before_{}, action_{};
    int frames_ = 0;
};

// Pokke Farm (the village overlay). A spot the hunter stands at is a 24-byte record with its type (u16 at +2) and its
// id among that type (u16 at +0x16); Square uses it. The farm's state in GameSys (kFarmStateSize bytes) holds how many
// spots of each kind are open and, for each spot, the items still to be gathered there (0 ends a list). Returns
// std::nullopt for a type Square does not gather from (exits, ladders, fishing, the Felyne), otherwise whether the
// spot has an item left: the game's own test before it starts gathering.
inline constexpr std::size_t kFarmStateSize = 0x180;
struct FarmList { // the lists of one spot type; 0 is no type of a spot to gather from
    enum class Open : std::uint8_t {
        always,  // the spots are there only when they can be used
        up_to,   // farm[state] is the last open spot, and each spot has a list
        level,   // farm[state] is the level (0: closed), and each level has a list
        bit_3,   // farm[state] has its bit 3 set, and there is one list
    };
    std::uint16_t type = 0;
    Open open = Open::always;
    std::uint8_t state = 0;     // which byte of the farm's state says whether the spot is open
    std::uint16_t first = 0;    // where its lists start in the farm's state: the one of spot 0, or of level 0
    std::uint16_t size = 0;     // the bytes of a list
};
using FarmLists = std::array<FarmList, 5>;
inline constexpr FarmLists kFreedomUniteFarm{{{15, FarmList::Open::up_to, 2, 0x08, 8},
                                              {16, FarmList::Open::up_to, 3, 0x30, 8},
                                              {17, FarmList::Open::level, 4, 0x48, 16},
                                              {18, FarmList::Open::level, 5, 0x7C, 12},
                                              {20, FarmList::Open::up_to, 0, 0xB4, 40}}};
inline constexpr FarmLists kFreedom2Farm{{{14, FarmList::Open::up_to, 2, 0x08, 8},
                                          {15, FarmList::Open::up_to, 3, 0x28, 8},
                                          {16, FarmList::Open::level, 4, 0x38, 16},
                                          {17, FarmList::Open::level, 5, 0x6C, 12},
                                          {19, FarmList::Open::up_to, 0, 0xA4, 40}}};
inline constexpr FarmLists kFreedomFarm{{{13, FarmList::Open::always, 0, 0x06, 8},
                                         {14, FarmList::Open::up_to, 3, 0x1E, 8},
                                         {15, FarmList::Open::level, 4, 0x2A, 12},
                                         {16, FarmList::Open::bit_3, 5, 0x5A, 10},
                                         {18, FarmList::Open::up_to, 0, 0x68, 28}}};
std::optional<bool> farm_spot_available(std::uint16_t type, std::uint16_t id, std::span<const std::uint8_t> farm,
                                        const FarmLists &lists = kFreedomUniteFarm);
} // namespace mhf::shared
