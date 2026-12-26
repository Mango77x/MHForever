#include "fast_start.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace mhf::shared {
namespace {

// A next-screen record of `overlay` around the screen word at `address`.
bool scene_record_at(psprecomp::GuestMemory &memory, const psp::Program &overlay, std::uint32_t address) {
    const std::uint32_t screen = memory.load32(address);
    return memory.load32(address - 8) == 0u && memory.load32(address - 4) == 0xFFFFFFFFu && memory.load32(address + 4) == 0u &&
           screen >= overlay.code_start && screen < overlay.code_end;
}

// FadeTask, from TransitionLayout::fade_fields on:
constexpr std::uint32_t kFadeState = 0x00;  // u32: 1 fading back, 2 fading to the colour, fade_held covered
constexpr std::uint32_t kFadeFrames = 0x08; // u16: how many frames the fade takes
constexpr std::uint32_t kFadeStep = 0x0A;   // u16: the frames done
constexpr std::uint32_t kFadeColour = 0x10; // u8 r, g, b, alpha
constexpr std::uint16_t kFadeStepsSkipped = 3;
constexpr unsigned kFastTransitionFrames = 150; // at most for one screen (5 s of the game's time): never run away
// Some loadings (the kitchen, the farm, the hall) first wait for the music to stop, about half a second on the sound
// threads' own clock. Frames that follow each other at once used up the whole allowance there, and the loading itself
// then went at 30 a second: in the village the frames keep a few milliseconds apart, with room for that wait.
constexpr unsigned kFastVillageFrames = 600;
constexpr unsigned kFastVillageAtOnce = 40; // the house's doors take 34: they never wait for the music
constexpr std::uint64_t kFastVillageFrameUs = 3000;

} // namespace

void SkipIntro::overlay_loaded(psp::Runtime &rt) const {
    if (!on || !at_.mapped()) return;
    const psp::Program *overlay = rt.active_overlay_at(at_.first_scene);
    if (overlay == nullptr || !std::string_view(overlay->name).ends_with("_ovl_demo_task")) return;
    psprecomp::GuestMemory &memory = rt.memory();
    if (!scene_record_at(memory, *overlay, at_.first_scene) || !scene_record_at(memory, *overlay, at_.title_scene)) {
        std::fprintf(stderr, "[game] --skip-intro: the start-up screens are not where the region map says, ignored\n");
        return;
    }
    memory.store32(at_.first_scene, memory.load32(at_.title_scene));
}

void SkipIntro::title_screen(psp::Runtime &rt, const psp::Context &ctx) {
    if (!on || sounds_done_ || at_.sound_sets == 0 || at_.sound_banks == 0 || at_.sub == 0) return;
    const psp::Program *sub = rt.active_overlay_at(at_.sound_banks);
    if (sub == nullptr || !std::string_view(sub->name).ends_with("_ovl_demo_sub")) return;
    const std::uint32_t object = rt.memory().load32(at_.sub);
    if (object == 0 || !rt.memory().contains(object)) return;
    constexpr std::uint8_t kSetsLoaded = 0x02, kBanksLoaded = 0x04; // the flags the two steps set when done
    const std::uint8_t flags = rt.memory().load8(object);
    if ((flags & kBanksLoaded) != 0) {
        sounds_done_ = true;
        return;
    }
    psp::Context call = ctx;
    call.gpr[4] = object;
    rt.call(call, (flags & kSetsLoaded) != 0 ? at_.sound_banks : at_.sound_sets);
}

// The screen shows nothing of the game: black, or "Now Loading".
bool FastTransitions::covered(const psprecomp::GuestMemory &memory) const {
    const std::uint32_t files = memory.load32(at_.file_system);
    if (files != 0 && memory.contains(files + at_.loading_screen_on) && memory.load8(files + at_.loading_screen_on) != 0) return true;
    const std::uint32_t task = memory.load32(at_.fade_task), fade = task + at_.fade_fields;
    return task != 0 && memory.contains(fade + kFadeColour + 3) && memory.load32(fade + kFadeState) == at_.fade_held &&
           memory.load32(fade + kFadeColour) == 0xFF000000u;
}

// The fades to black (FadeTask state 2) and back (1) take 16 frames each, all of the wait of "Select destination" in the
// village. The hunter already answers the stick behind them, so the game must keep its speed: the fade's own step count
// moves on instead, and it ends in a quarter of the frames. The last step is left to the game, which ends the fade.
void FastTransitions::shorten_black_fade(psprecomp::GuestMemory &memory) {
    const std::uint32_t task = memory.load32(at_.fade_task), fade = task + at_.fade_fields;
    if (task == 0 || !memory.contains(fade + kFadeColour + 3)) return;
    const std::uint32_t state = memory.load32(fade + kFadeState);
    if ((state != 1 && state != 2) || (memory.load32(fade + kFadeColour) & 0x00FFFFFFu) != 0) {
        fade_state_ = 0;
        return;
    }
    const std::uint16_t frames = memory.load16(fade + kFadeFrames), step = memory.load16(fade + kFadeStep);
    if (state == fade_state_ && step == fade_step_) return;
    fade_state_ = state;
    fade_step_ = step;
    if (frames < 2 || step == 0 || step + 1 >= frames) return;
    fade_step_ = static_cast<std::uint16_t>(std::min<unsigned>(step + kFadeStepsSkipped, frames - 1u));
    memory.store16(fade + kFadeStep, fade_step_);
}

// How long each covered screen lasted, in real time, for game.log: "[transition] quest 0.42 s, 38 frames hurried".
void FastTransitions::log(psp::Runtime &rt, bool is_covered, const char *place, bool online, unsigned hurried) const {
    using Clock = std::chrono::steady_clock;
    static std::optional<Clock::time_point> since;
    static const char *where = "";
    static bool with_others = false;
    static unsigned hurried_frames = 0;
    if (is_covered) {
        if (!since) {
            since = Clock::now();
            hurried_frames = 0;
        }
        where = place;
        with_others = online;
        hurried_frames = std::max(hurried_frames, hurried);
    } else if (since) {
        const double seconds = std::chrono::duration<double>(Clock::now() - *since).count();
        since.reset();
        std::fprintf(stderr, "[transition] t=%.2f s, %s%s: covered %.2f s, %u frames hurried (option %s)\n",
                     static_cast<double>(rt.now_us()) / 1e6, where, with_others ? " online" : "", seconds, hurried_frames,
                     on.load() ? "on" : "off");
    }
}

// MHF_TRANSITION_TRACE (research): the fade's state each time it changes.
void FastTransitions::trace(psp::Runtime &rt) const {
    static const bool wanted = std::getenv("MHF_TRANSITION_TRACE") != nullptr;
    if (!wanted) return;
    static std::array<std::uint32_t, 8> last{};
    const psprecomp::GuestMemory &memory = rt.memory();
    const std::uint32_t task = memory.load32(at_.fade_task), files = memory.load32(at_.file_system), fade = task + at_.fade_fields;
    std::array<std::uint32_t, 8> now{};
    if (task != 0 && memory.contains(fade + 0x24)) for (std::uint32_t i = 0; i < 6; ++i) now[i] = memory.load32(fade + 4 * i);
    if (files != 0 && memory.contains(files + at_.loading_screen_on)) now[6] = memory.load8(files + at_.loading_screen_on);
    if (now == last) return;
    last = now;
    std::fprintf(stderr, "[fade] t=%.3f %08X %08X %08X %08X %08X %08X loading %u\n",
                 static_cast<double>(rt.now_us()) / 1e6, now[0], now[1], now[2], now[3], now[4], now[5], now[6]);
}

bool FastTransitions::hurry(psp::Runtime &rt) {
    psprecomp::GuestMemory &memory = rt.memory();
    trace(rt);
    const bool village = rt.overlay_active("_ovl_lobby_task") || rt.overlay_active("_ovl_arcade_task"); // or the Training School
    if (!covered(memory)) {
        if (village && on.load() && !rt.adhoc_in_hall()) shorten_black_fade(memory);
        log(rt, false, "", false, 0);
        frames_ = 0;
        return false;
    }
    const bool quest = !village && rt.overlay_active("_ovl_game_task");
    const bool online = rt.adhoc_in_hall();
    log(rt, true, village ? "village" : quest ? "quest" : "other", online, frames_);
    if (!on.load()) return false;
    // Other players see this one's frames: never with them.
    if ((!village && !quest) || online) {
        frames_ = 0;
        return false;
    }
    if (frames_ >= (quest ? kFastTransitionFrames : kFastVillageFrames)) return false;
    // Each frame also waits for a vblank of its own, after its drawing.
    if (memory.load8(at_.frame_started) != 0) return rt.wake_vblank_waiters();
    const std::uint64_t now = rt.now_us();
    if (!quest && frames_ >= kFastVillageAtOnce && now - last_frame_ < kFastVillageFrameUs) return false;
    last_frame_ = now;
    ++frames_;
    memory.store32(at_.frame_vblanks, 1);
    rt.run_vblank_handlers();
    return memory.load8(at_.frame_started) != 0;
}

void FastSupplyBox::update(psp::Runtime &rt, std::uint32_t player) const {
    constexpr std::uint8_t kFrames = 2; // what is left of it: the box takes the next button 2 frames later
    const std::uint32_t at = player + cooldown;
    if (on.load() && rt.memory().contains(at) && rt.memory().load8(at) > kFrames) rt.memory().store8(at, kFrames);
}

} // namespace mhf::shared
