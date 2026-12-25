#pragma once

// Skip intro (--skip-intro), Fast transitions (--fast-transitions) and Fast supply box (--fast-supply-box) of the PSP
// games that share Freedom Unite's start-up screens, fades and quest camp (docs/06-mhfu-module.md section 9). Each game's region map says where they are.

#include "mhf/psp/runtime.hpp"

#include <atomic>
#include <cstdint>

namespace mhf::shared {

// The demo_task overlay runs the start-up screens one after another (the memory stick check, the violence notice, the
// company and audio logos, the opening movie, the title screen): each, when it ends, names the next screen by a record
// {0, -1, screen, 0} in the overlay's data. The region map names two of those words: the screen that follows the memory
// stick check, and the title screen as the game's own shortcut to it names it. Copying the second into the first sends
// the boot from the memory stick check straight to the title screen. The title's own wait still plays the logos and the
// movie when left alone, as the original does.
//
// The skipped screens are also where the game loads its sounds: the violence notice (Europe and North America) or the
// company logo (Japan) loads the sound effects, one set a frame, and the company logo the sound banks, one a frame, each
// by a step function of demo_sub.ovl that the screen calls every frame until it reports done. Without them the title
// screen and the menus are silent. So while the title screen runs, the host takes the same steps for it, in the same
// order; it is done within about a second. Once per start: later visits to the title (after quitting a game) come by
// the game's own shortcut, with the sounds already in.
struct IntroLayout {
    std::uint32_t first_scene{}, title_scene{};            // u32 in demo_task's data
    std::uint32_t sound_sets{}, sound_banks{}, sub{};      // demo_sub's two step functions, and the pointer they take
    [[nodiscard]] constexpr bool mapped() const { return first_scene != 0 && title_scene != 0; }
};

// Portable 3rd's screens name the next one in their code instead of in records: its host changes that one itself.
class SkipIntro {
public:
    explicit constexpr SkipIntro(const IntroLayout &layout) : at_(layout) {}
    bool on = false;
    // An overlay has just been loaded (mh_overlay_prepare). Nothing is written unless both words hold such records of
    // demo_task, so a release whose data differs keeps its intro.
    void overlay_loaded(psp::Runtime &rt) const;
    // The title screen, once a frame (mh_intro_title_screen).
    void title_screen(psp::Runtime &rt, const psp::Context &ctx);

private:
    IntroLayout at_;
    bool sounds_done_ = false;
};

// Going from one place to another (village, house, farm, kitchen, offline hall, Training School), or between a solo
// quest's zones, takes the game tens of frames on a black or "Now Loading" screen, one step of the loading a frame, at
// 30 frames a second; the files themselves are read at once. While such a screen hides everything, the frames follow
// each other without waiting: their number, so everything the game counts in frames, stays the same. The sound threads
// keep their own clock.
// The game's vblank handler starts a frame on every second vblank, and only when the main thread asked for one (the
// frame flag is 0). When every thread waits and it has, the handler is run at once as that second vblank.
struct TransitionLayout {
    std::uint32_t frame_started{};     // u8: 0 while the main thread waits for a frame
    std::uint32_t frame_vblanks{};     // u32: vblanks since the last frame started
    std::uint32_t fade_task{};         // FadeTask*: the fade over the whole screen
    std::uint32_t file_system{};       // FileSys*
    std::uint32_t loading_screen_on{}; // offset in FileSys of the u8 set while the "Now Loading" screen is drawn
    std::uint32_t fade_fields = 0x1C;  // offset in FadeTask of its state, with what follows it (Portable 3rd: 0x18)
    std::uint32_t fade_held = 3;       // the state that holds the screen covered (Portable 3rd: 4)
    [[nodiscard]] constexpr bool mapped() const {
        return frame_started != 0 && frame_vblanks != 0 && fade_task != 0 && file_system != 0 && loading_screen_on != 0;
    }
};

class FastTransitions {
public:
    explicit constexpr FastTransitions(const TransitionLayout &layout) : at_(layout) {}
    std::atomic<bool> on{false}; // the in-game menu turns it on and off while playing
    [[nodiscard]] constexpr bool mapped() const { return at_.mapped(); }
    // The scheduler's idle poll (every thread waits): true when it started a frame. Only for a mapped release.
    bool hurry(psp::Runtime &rt);

private:
    [[nodiscard]] bool covered(const psprecomp::GuestMemory &memory) const;
    void shorten_black_fade(psprecomp::GuestMemory &memory);
    void trace(psp::Runtime &rt) const;
    void log(psp::Runtime &rt, bool covered, const char *place, bool online, unsigned hurried) const;

    TransitionLayout at_;
    unsigned frames_ = 0;
    std::uint64_t last_frame_ = 0;
    std::uint32_t fade_state_ = 0; // the fade's last frame seen: the scheduler polls many times in one
    std::uint16_t fade_step_ = 0;
};

// Taking an item out of the supply box sets a cooldown in the Player (30 frames, 20 in Portable 3rd), and the box ignores
// every button until its menu's per-frame function (mh_supply_box_update) has counted it down to 0.
struct FastSupplyBox {
    std::uint32_t cooldown{};    // offset in Player, u8 (frames)
    std::atomic<bool> on{false}; // the in-game menu turns it on and off while playing
    // The hook on mh_supply_box_update, before the game counts the cooldown down.
    void update(psp::Runtime &rt, std::uint32_t player) const;
};

} // namespace mhf::shared
