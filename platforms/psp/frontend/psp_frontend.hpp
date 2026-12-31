#pragma once

// Connects a PSP runtime to the desktop host: shows the displayed framebuffer, feeds controller input and plays the
// mixed audio. Used by the game executables and the homebrew runner when a window is wanted.

#include "mhf/psp/runtime.hpp"
#include "overlay/song_panel.hpp"
#include "texture_filter.hpp"

// host/keymap.hpp and host/padmap.hpp are not included here on purpose: the PSP runtime and the homebrew runners include this
// header without the SDL host's include directories. The keyboard and controller bindings travel as templates instead.
#include <functional>
#include <cstdint>
#include <memory>
#include <array>
#include <utility>
#include <vector>
#include <optional>
#include <span>
#include <string>

namespace mhf::host { // core/host/actions.hpp, for the same reason only named here
struct ActionInfo;
struct ActionBindings;
struct ActionState;
} // namespace mhf::host

namespace mhf::psp {

class Frontend {
public:
    Frontend();
    ~Frontend();

    // The GPU renderer open() uses with `gpu`: "gl" (OpenGL, the default) or "vulkan" (opt-in and experimental until it matches
    // OpenGL, issue #216; the GE's core drawing, see vk_backend.hpp). Before open(). False for any other name. Vulkan
    // falls back to OpenGL where it cannot start, also in a build without it.
    bool set_renderer(const std::string &name);

    // Opens the window (hidden = no visible window, for tests). Returns false when no display is available.
    // With `gpu`, the GE draws through OpenGL at `render_scale` times the PSP resolution (software rendering is the
    // fallback when OpenGL 3.3 is missing); with the Vulkan renderer the software renderer's picture is shown
    // through it. `fullscreen` starts in borderless fullscreen; `texture_filter` is the
    // texture filtering mode (Auto, Linear or Nearest) and `target_fps` the output rate: multiples of the game's 30 fps up to 180, made with in-between pictures.
    bool open(const char *title, bool hidden = false, int scale = 2, bool gpu = true, int render_scale = 4,
              bool fullscreen = false, TextureFilter texture_filter = TextureFilter::Auto, int target_fps = 30);

    // The same, with the keyboard and controller bindings the game was given (host::KeyBindings, host::PadBindings). A
    // template, so this header never has to know those types; the frontend instantiates it for the game.
    template <typename KeyBindings, typename PadBindings>
    bool open(const char *title, bool hidden, int scale, bool gpu, int render_scale, bool fullscreen,
              TextureFilter texture_filter, int target_fps, const KeyBindings &keys, const PadBindings &pad) {
        const bool shown = open(title, hidden, scale, gpu, render_scale, fullscreen, texture_filter, target_fps);
        set_bindings(keys, pad);
        return shown;
    }

    // Where the bindings changed in the in-game menu are written ("keymap=...\npadmap=...\n"), for the launcher to keep.
    // Empty (the default): changes last for the session.
    void set_controls_file(const std::string &path);
    // Friends in the Online tab (docs/14-rooms-and-friends.md section 4.3): the launcher keeps `friends` current while the
    // game runs; what the player does with them (invite, dismiss an invite) goes to `actions`.
    void set_friends_files(const std::string &friends, const std::string &actions);
    // A notice over the game, from any thread: a card in the top right corner with a small line, a title, a line under
    // it and a square picture (`icon`: `icon_size` x `icon_size` premultiplied RGBA, R in the low byte; none: a dot).
    // Notices wait their turn and each shows for a few seconds while the game has the input (no menu or system dialog).
    // Only the OpenGL renderer draws them, as the friends' notices. RetroAchievements' unlocks use it.
    struct OverlayNotice {
        std::string eyebrow, title, detail;
        int icon_size = 0;
        std::vector<std::uint32_t> icon;
        int seconds = 5;
    };
    void post_notice(OverlayNotice notice);
    // A small indicator in the same corner (under the card when one is up): a picture, a short bold text ("3/10") and a
    // name. It stays until set again or hidden (std::nullopt), for a few seconds at most. From any thread.
    struct OverlayIndicator {
        std::string text, name;
        int icon_size = 0;
        std::vector<std::uint32_t> icon;
    };
    void set_indicator(std::optional<OverlayIndicator> indicator);
    // Plays a short sound over the game's own (interleaved stereo 16-bit at 44.1 kHz, the mixer's rate), at the sound
    // effects volume; several can play at once. From any thread. RetroAchievements' unlock chime uses it.
    void play_sound(std::shared_ptr<const std::vector<std::int16_t>> stereo);
    // A texture pack (frontend/texture_pack.hpp): its folder, and the release being played ("ULES01213"), which
    // chooses the pack's ini; `mipmaps` makes mip levels for its images that ship none, and `anisotropy` (1: off, 2, 4,
    // 8 or 16) filters them (gl_backend.hpp, LiveSettings). Before attach(). The Video tab of the in-game menu then
    // turns the pack on and off.
    void set_texture_pack(const std::string &folder, const std::string &game_id, bool mipmaps = false, int anisotropy = 16);
    // How many centimetres one unit of the game's 3D world is (LiveSettings), 1 when not said. Before attach().
    void set_world_scale(float centimetres);
    // What a game knows about its textures, for the projected shadows (LiveSettings). Before attach().
    void set_shadow_textures(std::vector<std::uint64_t> air, std::vector<std::uint64_t> solid, std::vector<std::uint64_t> cave);
    void set_shadow_cave_zones(std::vector<std::string> zones);
    void set_shadow_haze_textures(std::vector<std::uint64_t> textures); // the shadows are worked out before these
    void set_shadow_zone_suns(std::vector<std::pair<std::string, std::array<float, 3>>> suns); // zone: height in degrees, darkness (< 0: 0.4), turn in degrees
    void set_shadow_zones(std::vector<std::string> names, std::vector<std::pair<std::uint32_t, int>> textures);
    // The quest HUD's size in percent, 50..100 (gl_backend.hpp, LiveSettings). The Video tab of the in-game menu
    // changes it while playing.
    void set_hud(int size);
    // Widescreen (gl_backend.hpp, LiveSettings): the 3D fills a window wider than the PSP's screen, 2D keeps its shape.
    // Before attach(); the Video tab turns it on and off while playing.
    void set_widescreen(bool on);
    // SMAA 1x anti-aliasing (gl_backend.hpp, LiveSettings): smooths jagged 3D edges without blurring textures.
    // Before attach(); the Video tab turns it on and off while playing.
    void set_smaa(bool on);
    // The fps counter in the top right corner (gl_backend.hpp, LiveSettings): the Video tab offers it once this is
    // called, before attach(), and turns it on and off while playing.
    void set_fps_counter(bool on);
    // The shape the game should draw its 3D at (width over height), 0 while widescreen does not apply. Read by the
    // game program's camera hooks.
    [[nodiscard]] float game_aspect() const;
    // The projected shadows as the launcher keeps them (gl_backend.hpp, LiveSettings): on, whole map, quality 0..2,
    // darkness 0..100. The Video tab changes them while playing, and the controls file keeps them for the launcher.
    void set_shadows(bool on, bool whole_map, int quality, int darkness);
    // Turns the hunting horn's songs on (an enhancement, off unless called) at the place the player chose; the in-game menu
    // changes the place or lets the player drag them anywhere, and the controls file keeps the new
    // spot for the launcher.
    void set_song_spot(overlay::SongSpot spot);
    // The songs can be shown at all (the game maps them): the in-game menu then turns them on and off, and the controls file
    // keeps the choice (`horn-songs`). Without a call, set_song_spot turns them on with no switch.
    void offer_songs(bool on, overlay::SongSpot spot);

    // An option of the game the in-game menu changes while playing (an enhancement whose hook reads it every time). The
    // controls file keeps its value for the launcher as "option.<setting>=true|false" (a switch) or "=<number>" (a
    // slider, or the place of a choice), where <setting> is the launcher's name for it.
    struct GameOption {
        std::string setting; // "fastSupplyBox"
        std::string label, detail;
        bool slider = false; // a switch (value 0 or 1) or a slider (min..max by step, in percent)
        int value = 0, min = 0, max = 1, step = 1;
        std::string shown_with; // the setting of a switch that must be on for this row to show ("analogCamera")
        std::function<void(int)> changed; // runs on the game's thread when the player changes it
        // A choice instead of a switch or slider: `value` is one of these values, shown by its name. Named choices keep
        // the same stored values even if their display order changes.
        struct Choice { int value; std::string label; };
        std::vector<Choice> choices{};
        int choice_index() const {
            for (std::size_t i = 0; i < choices.size(); ++i)
                if (choices[i].value == value) return static_cast<int>(i);
            return 0;
        }
        int choice_value(int index) const {
            const auto i = static_cast<std::size_t>(index);
            return i < choices.size() ? choices[i].value : value;
        }
        bool opengl_only = false;         // only the OpenGL renderer draws it: shown as unavailable with Vulkan's
        std::string section{};            // the part of the menu's Enhancements it is in, as in the launcher: "Hunting"
        std::string unit = "%";           // after a slider's number
        int decimals = 0;                 // how many of that number's digits go after its point
        // An option of a mod (docs/23-mods.md): it has the Mods tab, and only what the player changes there is saved, as
        // "mod-option.<name>=<value><tab><mod>".
        std::string mod{}, mod_option{};
        bool touched = false;
    };
    void add_game_option(GameOption option);
    void add_enhancement(std::string section, GameOption option);
    // The Gathering Hall's chat over the ad hoc server (docs/08-multiplayer.md): the T key, or the Online tab, writes a
    // message; what the others write shows in the corner. Called again to turn it on and off while playing.
    void offer_hall_chat(bool on);
    // The hunting horn's songs (overlay/song_panel.hpp), from the `extra` poll: shown at their place while the game draws
    // its quest HUD and no menu, system dialog or notice is up; std::nullopt (no horn, not in a quest) hides them. Only
    // the GPU renderers find the quest HUD, so the software renderer never shows them.
    void set_song_panel(std::optional<overlay::SongPanel> panel);
    // The wishlist (host/wishlist.hpp): its key shows and hides it, over the village and the quests. offer_wishlist() before
    // attach(); set_wishlist() from the `extra` poll, and wishlist_shown() says when that is worth reading.
    void offer_wishlist();
    [[nodiscard]] bool wishlist_shown() const;
    void set_wishlist(overlay::SongPanel::Wishlist list);
    // A short game-provided action prompt; hidden with the quest HUD and while menus are open.
    void set_game_hint(std::string hint, std::vector<overlay::HintSprite> sprites = {});
    // The sharpness gauge, from the `extra` poll: how much of the current colour is left (0..1). The OpenGL renderer
    // darkens the worn part of the blade the game draws (LiveSettings::sharpness_left); std::nullopt leaves it as drawn.
    void set_sharpness(std::optional<float> left);
    [[nodiscard]] bool game_input_blocked() const;
    // Mouse look: while `wanted` says so and the game has the input (no menu, system dialog or song placing), the mouse
    // is held in the window and its motion reaches the game's hooks (ControllerState::mouse_x and mouse_y). Asked on the
    // game's thread at every poll.
    void set_mouse_look(std::function<bool()> wanted);
    // Advanced controls (core/host/actions.hpp): the game's id in the launcher (game_actions.hpp), the player's bindings
    // and the situation the game is in, asked on its thread at every poll. The menu's Controls tab changes them. No
    // bindings: the simple ones alone.
    void set_actions(std::string_view game, const std::vector<host::ActionBindings> &bindings,
                     std::function<host::ActionState()> state);

    // Installs the runtime's host hook. `extra` runs on every poll too (frame dumps, time limits...).
    void attach(Runtime &rt, std::function<void()> extra = {});

    struct Impl;

private:
    // Which physical key and which controller button stand for which pad button; defined in the frontend, which does know
    // host::KeyBindings and host::PadBindings.
    template <typename KeyBindings, typename PadBindings>
    void set_bindings(const KeyBindings &keys, const PadBindings &pad);

    std::unique_ptr<Impl> impl_;
};

} // namespace mhf::psp
