#pragma once

#include "gathering_art.hpp"
#include "gathering_logic.hpp"
#include "mhf/psp/runtime.hpp"
#include <functional>
#include <string>

namespace mhf::mhfu {
// Opt-in gathering assistance for mapped releases. Inspired by Lunng's Gathering Nodes mod.
// Uses the game's own interaction routine; no injected MIPS or fixed scratch
// RAM.
class Gathering {
public:
    bool indicators = false, automatic_tools = false;
    // Holding Circle keeps gathering, carving, mining or catching bugs in a quest, and holding Square keeps gathering at
    // Pokke Farm (GatheringRepeat).
    bool hold_to_gather = false;
    int language = 1; // PSP system language: Japanese, English, French, Spanish, German, Italian
    std::function<bool()> input_blocked; // frontend menu/dialog input and its release latch
    void update(psp::Runtime &rt, psp::Context &ctx);
    // Hook right after the game has read the pad (mh_pad_updated): gives it the press the hold asked for last frame in a
    // quest, and at Pokke Farm the press it needs now.
    void pad_updated(psp::Runtime &rt);
    std::string hint(psp::Runtime &rt) const;
    void set_icons(GatheringArt art) { art_ = std::move(art); }
    std::vector<overlay::HintSprite> sprites(psp::Runtime &rt) const;

private:
    struct Selection {
        std::uint32_t player;
        std::uint16_t previous, tool;
        std::uint8_t action;
    };
    std::optional<Selection> selection_;
    bool held_ = false, busy_ = false;
    GatheringRepeat repeat_;
    bool give_press_ = false;
    GatheringRepeat farm_repeat_; // the same at Pokke Farm, with Square (farm_press)
    bool farm_held_ = false;
    std::uint32_t farm_press(psp::Runtime &rt);
    std::uint32_t scratch_ = 0;
    std::uint64_t updated_ = 0;
    std::string hint_;
    std::optional<GatheringArt> art_;
    GatheringKind kind_ = GatheringKind::none;
    bool visual_active_ = false, button_ = false, unavailable_ = false;
    std::uint8_t alpha_ = 0;
};
} // namespace mhf::mhfu
