#include "analog_camera.hpp"

#include "mhf/psp/host.hpp"

#if defined(MHF_HAS_FRONTEND)
#include "psp_frontend.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

namespace mhf::shared {

CameraSettings camera_settings;

namespace {

namespace buttons = psp::buttons;

// The camera's fields, the same in every game.
constexpr std::uint32_t kCameraFov = 0x64;    // f32: the field of view, set from the tilt level
constexpr std::uint32_t kCameraPreset = 0x70; // u32: the preset the camera moves to
constexpr std::uint32_t kPresetSize = 0x20;   // 8 floats: the eye's offset (y, back) and the target's (y)
constexpr std::size_t kEyeY = 1, kEyeBack = 2, kTargetY = 5; // floats of a preset

// The stick tilts along a curve through the views of levels 0, 2, 3 and 4. Level 1 is a close-up: tilting through it
// would zoom in and out again, so the curve leaves it out (the d-pad still steps to it). Above the default view (level
// 2) the camera keeps that view's distance and field of view, so it only turns to look down: level 0's angle at the top.
constexpr std::array<int, 4> kTiltCurveLevels{0, 2, 3, 4};
constexpr float kStickDeadZone = 0.15f;
constexpr float kTiltPerFrame = 0.0384f; // radians at a full push (2.2 degrees): the whole range (about 62) in 28 frames
// The mouse's motion in one frame that counts as a full push of the stick, at 100% (pointer units), and the most a frame
// may count for (a fling past it turns no faster).
constexpr float kMousePixelsPerPush = 24.0f;
constexpr float kMouseMostPush = 8.0f;

// Aiming does not move the camera: the d-pad turns the hunter's aim (the camera follows it) by 576 a frame and raises
// or lowers it by 5 a frame, from -100 to 100 (measured 2026-11-11 in Freedom Unite, EU). The mouse and the right stick turn
// and raise the aim itself: a frame's motion of kMousePixelsPerPush, or a full push, counts as a frame of the d-pad.
constexpr float kAimTurnPerPush = 576.0f, kAimRaisePerPush = 5.0f;
constexpr int kAimHeightMost = 100;

bool g_mouse_known = false;                        // the mouse's motion has been read once
double g_mouse_last_x = 0.0, g_mouse_last_y = 0.0; // where its added-up motion stood at the last read
float g_mouse_dx = 0.0f, g_mouse_dy = 0.0f;        // its motion this frame, 0 when the camera does not have the pad
float g_turn_rest = 0.0f;      // the part of a mouse turn too small for this frame, carried to the next
bool g_camera_has_pad = false; // the camera got the whole pad this frame (no menu or scene has it)
bool g_camera_turns = false;   // and Left and Right too
float g_turn_push = 0.0f;      // the stick's push for this frame's turn, 0 when the stick is not turning
bool g_tilt_known = false;
int g_tilt_level = 0;        // the level the tilt last saw or set: when the game's differs, the d-pad stepped
bool g_stick_tilted = false; // the stick has tilted since that d-pad step: the curve holds the camera, not a level
float g_tilt_pitch = 0.0f;   // where on the curve, as the angle the camera looks down at
std::optional<std::uint32_t> g_tilt_preset_block; // where the curve's preset is written
std::array<float, kTiltLevels> g_fov_expected{};  // the fields of view a game's views say
std::array<float, kTiltLevels> g_fov{};           // and the ones it last set
float g_aim_turn_rest = 0.0f, g_aim_raise_rest = 0.0f;

// How far a stick axis is pushed past the dead zone, 0 to 1.
float stick_push(float axis) {
    const float push = (std::abs(axis) - kStickDeadZone) / (1.0f - kStickDeadZone);
    return std::clamp(push, 0.0f, 1.0f);
}

// The eye's offset from what it looks at, and the angle it looks down at (negative: up).
struct CameraView {
    std::array<float, kPresetSize / 4> preset{};
    float fov{};
    [[nodiscard]] float rise() const { return preset[kEyeY] - preset[kTargetY]; }
    [[nodiscard]] float pitch() const { return std::atan2(rise(), preset[kEyeBack]); }
};
using TiltCurve = std::array<CameraView, kTiltCurveLevels.size()>;

// The view on the tilt curve at `pitch` (between the first and last views' pitches): on the segment between two of
// the views, the point the camera looks down from at exactly that angle; above the default view, moved out to its
// distance.
CameraView tilt_curve_view(const TiltCurve &curve, float pitch) {
    std::size_t segment = 0;
    while (segment + 2 < curve.size() && pitch < curve[segment + 1].pitch()) ++segment;
    const CameraView &a = curve[segment], &b = curve[segment + 1];
    // rise(s) / back(s) = tan(pitch), both linear in s.
    const float slope = std::tan(pitch);
    const float back_a = a.preset[kEyeBack], back_b = b.preset[kEyeBack];
    const float denominator = (b.rise() - a.rise()) - slope * (back_b - back_a);
    const float s = denominator != 0.0f ? std::clamp((slope * back_a - a.rise()) / denominator, 0.0f, 1.0f) : 0.0f;
    CameraView view;
    for (std::size_t i = 0; i < view.preset.size(); ++i) view.preset[i] = a.preset[i] + (b.preset[i] - a.preset[i]) * s;
    view.fov = a.fov + (b.fov - a.fov) * s;
    if (pitch > curve[1].pitch()) { // above the default view: its distance and field of view
        const CameraView &level2 = curve[1];
        const float scale = std::hypot(level2.rise(), level2.preset[kEyeBack]) /
                            std::hypot(view.rise(), view.preset[kEyeBack]);
        const float rise = view.rise() * scale;
        view.preset[kEyeBack] *= scale;
        view.preset[kEyeY] = view.preset[kTargetY] + rise;
        view.fov = level2.fov;
    }
    return view;
}

// The stick's push for the aim along an axis, -1 to 1. Squared, so that a light push makes a fine correction.
float aim_push(float axis) {
    const float push = stick_push(axis);
    return std::copysign(push * push, axis);
}

// Moves the aim by a push along each axis (right and down positive, 1 as a frame of the d-pad). False when the hunter is
// not aiming.
bool move_aim(psp::Runtime &rt, std::uint32_t player, const AimLayout &aim, bool bow, float x, float y) {
    auto &memory = rt.memory();
    bool aiming = player != 0u && memory.contains(player + aim.height);
    if (aiming && aim.scope != 0u)
        aiming = memory.load8(player + aim.scope) != 0u || (bow && (psp::controller_state(rt).buttons & buttons::kRTrigger) != 0u);
    if (!aiming) {
        g_aim_turn_rest = g_aim_raise_rest = 0.0f;
        return false;
    }
    // Left turns the aim up the angle, as the d-pad's Left; a turn and a raise too small for a whole step carry over.
    const float turn = -x * kAimTurnPerPush + g_aim_turn_rest;
    // Keep a stationary axis still: rounding its carried half-step again would reverse the last step.
    const long whole_turn = x == 0.0f ? 0L : std::lround(turn);
    g_aim_turn_rest = turn - static_cast<float>(whole_turn);
    if (whole_turn != 0) {
        const auto yaw = static_cast<std::uint16_t>(memory.load16(player + aim.yaw) + static_cast<std::uint16_t>(whole_turn));
        memory.store16(player + aim.yaw, yaw);
        memory.store16(player + aim.yaw_copy, yaw);
    }
    const float raise = -y * kAimRaisePerPush + g_aim_raise_rest;
    const long whole_raise = y == 0.0f ? 0L : std::lround(raise);
    g_aim_raise_rest = raise - static_cast<float>(whole_raise);
    if (whole_raise != 0) {
        const int height = std::clamp(static_cast<int>(static_cast<std::int8_t>(memory.load8(player + aim.height))) +
                                          static_cast<int>(whole_raise), -kAimHeightMost, kAimHeightMost);
        memory.store8(player + aim.height, static_cast<std::uint8_t>(static_cast<std::int8_t>(height)));
    }
    return true;
}

} // namespace

bool camera_option(int argc, char **argv, int &i) {
    const std::string_view a = argv[i];
    const auto percent = [&](std::atomic<float> &speed, int least, int most) {
        if (i + 1 < argc) speed = static_cast<float>(std::clamp(std::stoi(argv[++i]), least, most)) / 100.0f;
    };
    if (a == "--analog-camera") camera_settings.analog = true; // enhancement, off by default
    else if (a == "--analog-camera-turn-speed") percent(camera_settings.turn_speed, 50, 200);
    else if (a == "--analog-camera-tilt-speed") percent(camera_settings.tilt_speed, 50, 200);
    else if (a == "--analog-aim-speed") percent(camera_settings.aim_speed, 20, 200);
    else if (a == "--mouse-camera") camera_settings.mouse = true; // enhancement, off by default
    else if (a == "--mouse-camera-speed") percent(camera_settings.mouse_speed, 25, 300);
    else return false;
    return true;
}

#if defined(MHF_HAS_FRONTEND)
void add_camera_options(psp::Frontend &frontend) {
    const auto percent = [](const std::atomic<float> &v) { return static_cast<int>(std::lround(v.load() * 100.0f)); };
    frontend.add_game_option({"analogCamera", "Analog camera",
                              "The right stick moves the camera and the aim of ranged weapons in proportion to how far it is pushed.",
                              false, camera_settings.analog ? 1 : 0, 0, 1, 1, "",
                              [](int v) { camera_settings.analog = v != 0; }});
    frontend.add_game_option({"analogCameraTurnSpeed", "Camera turn speed", "100% matches the D-pad.", true,
                              percent(camera_settings.turn_speed), 50, 200, 10, "analogCamera",
                              [](int v) { camera_settings.turn_speed = static_cast<float>(v) / 100.0f; }});
    frontend.add_game_option({"analogCameraTiltSpeed", "Camera tilt speed",
                              "Tilt speed at full stick deflection.",
                              true, percent(camera_settings.tilt_speed), 50, 200, 10, "analogCamera",
                              [](int v) { camera_settings.tilt_speed = static_cast<float>(v) / 100.0f; }});
    frontend.add_game_option({"analogAimSpeed", "Aim speed", "Aiming speed at full stick deflection. 100% matches the D-pad.",
                              true, percent(camera_settings.aim_speed), 20, 200, 10, "analogCamera",
                              [](int v) { camera_settings.aim_speed = static_cast<float>(v) / 100.0f; }});
#if defined(__ANDROID__) // a finger's drag arrives as the mouse's motion (platforms/android/touch_pad.cpp)
    constexpr const char *kDragCamera = "Touch camera", *kDragSpeed = "Touch sensitivity";
    constexpr const char *kDragDetail = "Dragging on the right side controls the camera and the aim of ranged weapons.";
    constexpr const char *kDragSpeedDetail = "Camera sensitivity to dragging.";
#else
    constexpr const char *kDragCamera = "Mouse camera", *kDragSpeed = "Mouse sensitivity";
    constexpr const char *kDragDetail =
        "The mouse controls the camera and the aim of ranged weapons. Press Esc to release the mouse.";
    constexpr const char *kDragSpeedDetail = "Camera sensitivity to mouse movement.";
#endif
    frontend.add_game_option({"mouseCamera", kDragCamera, kDragDetail, false,
                              camera_settings.mouse ? 1 : 0, 0, 1, 1, "",
                              [](int v) { camera_settings.mouse = v != 0; }});
    frontend.add_game_option({"mouseCameraSpeed", kDragSpeed, kDragSpeedDetail,
                              true, percent(camera_settings.mouse_speed), 25, 300, 25, "mouseCamera",
                              [](int v) { camera_settings.mouse_speed = static_cast<float>(v) / 100.0f; }});
    // The mouse is held in the window while it moves the camera.
    frontend.set_mouse_look([] { return camera_settings.mouse.load(); });
}
#endif

void camera_buttons_copied(psp::Runtime &rt, std::initializer_list<std::uint32_t> copies, bool whole, bool turns,
                           std::uint32_t player, const AimLayout *aim, bool bow) {
    const bool analog = camera_settings.analog.load(), with_mouse = camera_settings.mouse.load();
    g_camera_has_pad = (analog || with_mouse) && whole;
    g_camera_turns = g_camera_has_pad && turns;
    // The mouse's motion since the last frame. It is read every frame, so motion while a menu or a scene had the pad is
    // dropped rather than turning the camera all at once afterwards.
    const auto &pad = psp::controller_state(rt);
    const double dx = g_mouse_known ? pad.mouse_x - g_mouse_last_x : 0.0, dy = g_mouse_known ? pad.mouse_y - g_mouse_last_y : 0.0;
    g_mouse_known = true;
    g_mouse_last_x = pad.mouse_x;
    g_mouse_last_y = pad.mouse_y;
    const bool mouse = g_camera_has_pad && with_mouse;
    g_mouse_dx = mouse && turns ? static_cast<float>(dx) : 0.0f;
    g_mouse_dy = mouse ? static_cast<float>(dy) : 0.0f;
    if (g_mouse_dx == 0.0f && !mouse) g_turn_rest = 0.0f;
    // The camera does not have the pad: the hunter may be aiming, and then the mouse and the stick move the aim. The stick
    // is not the d-pad for the game meanwhile, which would move the aim as well, at full speed.
    bool stick_aims = false;
    if ((analog || with_mouse) && !whole && aim != nullptr) {
        const float speed = with_mouse ? camera_settings.mouse_speed.load() / kMousePixelsPerPush : 0.0f;
        const float stick = analog ? camera_settings.aim_speed.load() : 0.0f;
        const auto push = [&](double motion, float axis, float full) {
            return std::clamp(static_cast<float>(motion) * speed, -kMouseMostPush, kMouseMostPush) + aim_push(axis) * stick * full;
        };
        stick_aims = move_aim(rt, player, *aim, bow, push(dx, pad.right_stick_x, 1.0f),
                              push(dy, pad.right_stick_y, aim->raise / kAimRaisePerPush)) && analog;
    }
    psp::set_stick_presses_dpad(rt, !stick_aims);
    if (!g_camera_has_pad || !analog) return; // without the analog camera the stick is the d-pad, as on the PSP
    // The right stick presses the d-pad as well (menus read it), but the camera takes only the d-pad's own
    // presses: a quick push would step its tilt level.
    constexpr std::uint32_t kDpad = buttons::kUp | buttons::kDown | buttons::kLeft | buttons::kRight;
    const std::uint32_t from_stick = kDpad & ~pad.dpad_buttons;
    for (const std::uint32_t copy : copies) {
        if (rt.memory().contains(copy, 2)) rt.memory().store16(copy, static_cast<std::uint16_t>(rt.memory().load16(copy) & ~from_stick));
    }
}

std::optional<std::uint32_t> camera_turn_buttons(psp::Runtime &rt, std::uint32_t at) {
    float x = psp::controller_state(rt).right_stick_x;
    g_turn_push = g_camera_turns && camera_settings.analog.load() ? stick_push(x) * camera_settings.turn_speed.load() : 0.0f;
    if (g_turn_push == 0.0f && g_mouse_dx != 0.0f) {
        x = g_mouse_dx;
        g_turn_push = std::min(std::abs(g_mouse_dx) / kMousePixelsPerPush * camera_settings.mouse_speed.load(), kMouseMostPush);
    } else {
        g_turn_rest = 0.0f;
    }
    if (g_turn_push == 0.0f || !rt.memory().contains(at, 2)) {
        g_turn_push = 0.0f;
        return std::nullopt;
    }
    constexpr std::uint32_t kTurn = buttons::kLeft | buttons::kRight;
    const std::uint32_t held = (rt.memory().load16(at) & ~kTurn) | (x < 0.0f ? buttons::kLeft : buttons::kRight);
    rt.memory().store16(at, static_cast<std::uint16_t>(held));
    return held;
}

// A mouse turn too small for a whole step carries its rest to the next frame, so slow motion still turns.
std::uint32_t camera_turn_amount(std::uint32_t amount) {
    if (g_turn_push == 0.0f) return amount;
    float turn = static_cast<float>(static_cast<std::int32_t>(amount)) * g_turn_push;
    if (g_mouse_dx != 0.0f) {
        if ((g_turn_rest < 0.0f) != (turn < 0.0f)) g_turn_rest = 0.0f; // the other way: start afresh
        turn += g_turn_rest;
        g_turn_rest = turn - static_cast<float>(std::lround(turn));
    }
    g_turn_push = 0.0f;
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(turn)));
}

TiltViews table_views(std::uint32_t table) {
    TiltViews views;
    for (int level = 0; level < kTiltLevels; ++level) {
        const auto l = static_cast<std::size_t>(level);
        views.presets[l] = table + (level == 0 ? 5u : static_cast<std::uint32_t>(level)) * kPresetSize;
        views.fov[l] = level == 0 ? kFovLevel0 : kFovOther;
    }
    return views;
}

// The d-pad still steps the level, and the camera goes to that level's own view until the stick tilts again.
bool camera_tilt(psp::Runtime &rt, std::uint32_t camera, std::uint32_t level_at, const TiltViews &views, bool reversed) {
    const bool analog = camera_settings.analog.load();
    if (!analog && !camera_settings.mouse.load()) { // off (the in-game menu): the game's own views; on again, the tilt starts afresh
        g_tilt_known = false;
        return false;
    }
    auto &memory = rt.memory();
    if (!memory.contains(camera + kCameraFov, kCameraPreset + 4u - kCameraFov) || !memory.contains(level_at)) return false;
    const int level = memory.load8(level_at);
    // A camera with a fixed preset of its own is not tilted.
    if (level >= kTiltLevels || memory.load32(camera + kCameraPreset) != views.presets[static_cast<std::size_t>(level)]) return false;

    // The field of view the game has just set for its level (it sets it every time, right before this): FUComplete's
    // and Freedom DX's field of view options rewrite the ones of several levels (issue #105), so the curve takes the
    // game's, not ours: a level's is also that of the levels that share it.
    if (views.fov != g_fov_expected) g_fov = g_fov_expected = views.fov;
    const float game_fov = std::bit_cast<float>(memory.load32(camera + kCameraFov));
    if (std::isfinite(game_fov) && game_fov > 0.0f) {
        for (std::size_t l = 0; l < g_fov.size(); ++l) {
            if (views.fov[l] == views.fov[static_cast<std::size_t>(level)]) g_fov[l] = game_fov;
        }
    }
    std::array<CameraView, kTiltLevels> levels;
    for (std::size_t l = 0; l < levels.size(); ++l) {
        if (!memory.contains(views.presets[l], kPresetSize)) return false;
        for (std::size_t i = 0; i < levels[l].preset.size(); ++i)
            levels[l].preset[i] = std::bit_cast<float>(memory.load32(views.presets[l] + static_cast<std::uint32_t>(i) * 4u));
        levels[l].fov = g_fov[l];
    }
    TiltCurve curve;
    for (std::size_t i = 0; i < curve.size(); ++i) {
        curve[i] = levels[static_cast<std::size_t>(kTiltCurveLevels[i])];
        // The curve needs each view to look down less than the one before (the game's do); otherwise leave the levels.
        if (curve[i].preset[kEyeBack] <= 0.0f || (i > 0 && curve[i].pitch() >= curve[i - 1].pitch())) return false;
    }

    if (!g_tilt_known || level != g_tilt_level) { // the first frame, or the d-pad stepped
        g_tilt_known = true;
        g_tilt_level = level;
        g_stick_tilted = false;
        g_tilt_pitch = levels[static_cast<std::size_t>(level)].pitch();
    }
    float y = psp::controller_state(rt).right_stick_y;
    float push = g_camera_has_pad && analog ? stick_push(y) * camera_settings.tilt_speed.load() : 0.0f;
    if (push == 0.0f && g_mouse_dy != 0.0f) { // the mouse, when the stick is not tilting: up looks up, as the stick
        y = g_mouse_dy;
        push = std::min(std::abs(g_mouse_dy) / kMousePixelsPerPush * camera_settings.mouse_speed.load(), kMouseMostPush);
    }
    if (push > 0.0f) {
        // Up raises the level (the camera looks from lower down), as the d-pad does, unless the setting reverses it.
        const float raise = (y < 0.0f) != reversed ? push : -push;
        g_tilt_pitch = std::clamp(g_tilt_pitch - raise * kTiltPerFrame, curve.back().pitch(), curve.front().pitch());
        g_stick_tilted = true;
        std::size_t nearest = 0;
        for (std::size_t l = 1; l < levels.size(); ++l) {
            if (std::abs(levels[l].pitch() - g_tilt_pitch) < std::abs(levels[nearest].pitch() - g_tilt_pitch)) nearest = l;
        }
        g_tilt_level = static_cast<int>(nearest);
        memory.store8(level_at, static_cast<std::uint8_t>(nearest));
    }
    if (!g_stick_tilted) return false; // the game's own view of the level

    if (!g_tilt_preset_block) g_tilt_preset_block = rt.allocate_kernel_block("analog camera preset", kPresetSize);
    if (!g_tilt_preset_block) return false;
    const float pitch = std::clamp(g_tilt_pitch, curve.back().pitch(), curve.front().pitch()); // areas differ
    const CameraView view = tilt_curve_view(curve, pitch);
    for (std::size_t i = 0; i < view.preset.size(); ++i) {
        memory.store32(*g_tilt_preset_block + static_cast<std::uint32_t>(i) * 4u,
                       std::bit_cast<std::uint32_t>(view.preset[i]));
    }
    memory.store32(camera + kCameraPreset, *g_tilt_preset_block);
    memory.store32(camera + kCameraFov, std::bit_cast<std::uint32_t>(view.fov)); // the game's wider one, if set, follows
    return true;
}

} // namespace mhf::shared
