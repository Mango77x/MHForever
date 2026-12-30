#pragma once

// The analog camera (--analog-camera) and the mouse camera (--mouse-camera) of the PSP games, which share one camera:
// Freedom, Freedom 2, Freedom Unite and Portable 3rd.
//
// The game turns its camera with the d-pad by a fixed amount per frame and tilts it in five steps (a level 0-4 that
// picks one of five presets: where the eye sits and what it looks at). Each game's region map has call patches inside
// that d-pad code, so the right stick turns and tilts the camera by how far it is pushed exactly where the d-pad works.
// With --mouse-camera the mouse turns and tilts it the same way, its motion in a frame standing for a push; either works
// without the other. Both move the aim of a ranged weapon too. The game's hooks (its host/main.cpp) know the registers and
// say here what the game is doing.

#include "mhf/psp/runtime.hpp"

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <optional>

namespace mhf::psp {
class Frontend;
}

namespace mhf::shared {

inline constexpr int kTiltLevels = 5;

// The options. The in-game menu may change them while playing.
struct CameraSettings {
    std::atomic<bool> analog{false};
    std::atomic<float> turn_speed{1.0f};  // a full push turns this many times as fast as the d-pad
    std::atomic<float> tilt_speed{1.0f};
    std::atomic<float> aim_speed{1.0f};   // and moves the aim of a ranged weapon this many times as fast
    std::atomic<bool> mouse{false};       // the mouse turns and tilts it, with or without `analog`
    std::atomic<float> mouse_speed{1.0f};
};
extern CameraSettings camera_settings;

// Reads a command line option of the camera at argv[i], with its value; false when it is another option.
bool camera_option(int argc, char **argv, int &i);
// The camera's options in the in-game menu, and the mouse held in the window while it moves the camera.
void add_camera_options(psp::Frontend &frontend);

// The hunter of this machine while they aim a bow or a bowgun: the d-pad then moves the aim, not the camera, and the
// mouse and the right stick do the same. Offsets in the game's Player.
struct AimLayout {
    std::uint32_t yaw{};      // u16: where the hunter faces and aims
    std::uint32_t yaw_copy{}; // u16: its copy, kept equal while aiming
    std::uint32_t scope{};    // u8: not 0 while the hunter looks through a bowgun's scope. 0 here: the game's own aiming code
                              // is hooked, and `player` is given only while they aim
    std::uint32_t height{};   // s8: the aim's height, -100 (down) to 100 (up)
    float raise{5.0f};        // how much a frame of the d-pad adds to the height, for a full push of the stick
};

// The camera has copied this frame's buttons from the pad (held and pressed, u16 at each of `copies`). `whole`: it took
// them all. Otherwise a menu or a scene has the pad, or the hunter is aiming (`player` and `aim`, when the game knows
// them), and the stick leaves the camera alone too. `turns`: false when the game keeps Left and Right for itself. `bow`:
// the hunter has a bow out and no menu open; with R held the bow then aims.
void camera_buttons_copied(psp::Runtime &rt, std::initializer_list<std::uint32_t> copies, bool whole, bool turns = true,
                           std::uint32_t player = 0, const AimLayout *aim = nullptr, bool bow = false);

// Before the camera tests whether Left or Right is held (u16 at `buttons`): the stick, or else the mouse, holds one of
// them down. The buttons then held, when that changed them.
std::optional<std::uint32_t> camera_turn_buttons(psp::Runtime &rt, std::uint32_t buttons);

// The game has chosen this frame's turn (its sign set by the game's camera setting): the push scales it.
std::uint32_t camera_turn_amount(std::uint32_t amount);

// The views the five tilt levels stand for: where each preset is, and the field of view the game gives it.
struct TiltViews {
    std::array<std::uint32_t, kTiltLevels> presets{};
    std::array<float, kTiltLevels> fov{};
};
inline constexpr float kFovLevel0 = std::bit_cast<float>(0x3F75BE0Bu); // 55 degrees: what the games set at level 0
inline constexpr float kFovOther = std::bit_cast<float>(0x3F5F66F3u);  // 50 degrees: and at levels 1-4
// Freedom's, Freedom 2's and Freedom Unite's: level 0 the sixth preset of the table the camera uses (the area's own, or
// the default), levels 1-4 its second to fifth.
TiltViews table_views(std::uint32_t table);

// The camera has picked its preset (u32 at camera + 0x70) and field of view (f32 at camera + 0x64) from the tilt level
// (u8 at `level`). The stick moves the camera along a curve through the levels' views, and the level follows to the
// nearest one. `reversed`: the game's camera setting reverses the tilt. True when the camera's field of view changed.
bool camera_tilt(psp::Runtime &rt, std::uint32_t camera, std::uint32_t level, const TiltViews &views, bool reversed);

} // namespace mhf::shared
