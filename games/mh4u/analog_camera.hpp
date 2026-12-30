#pragma once

// The camera and the aim of 4 Ultimate, 4G and 3 Ultimate moved by the right stick, as far as it is pushed, and by the
// mouse, as far as it moves. The games know the Circle Pad Pro's stick, but only half of it: the camera starts slowly and
// speeds up however the stick is pushed, 3 Ultimate's tilts in six steps, and an aim turns at one speed. This moves the
// numbers themselves, between two frames, and the game's own code does the rest; none of that code is changed. It acts
// while the game's camera follows the hunter or the hunter aims, and leaves everything else (the target camera, scenes,
// menus, the villages) to the game's own stick.
//
// Found and measured in the European cartridges (4 Ultimate's with the update); docs/15-mh4u-plan.md and docs/24-mh3u.md
// have the facts:
//   - the hunter (sPlayer's) keeps where a ranged weapon aims: a direction, 65536 to the turn, and a height, -100 to 100.
//   - the camera that follows the hunter (uMhCamera, uGameCamera) has a byte for what it does (following, aiming, the
//     scope) and its own direction. 4 Ultimate's has a tilt too. 3 Ultimate's stands on one of six views (how high the eye
//     is, how far back, and how high what it looks at), whose numbers this changes for the tilts between them.
//   - the game's options say which axes the player wants the other way: 0 none, 1 up and down, 2 left and right, 3 both.

#include "addresses.hpp"
#include "guest_memory.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

namespace mhf::mh4u {

// Where a game keeps all of it, and how fast its own controls move it.
struct CameraLayout {
    std::uint32_t player;        // sPlayer's instance,
    std::uint32_t hunter;        // and in it the player's hunter
    std::uint32_t aim_turn;      // in the hunter: the aim's direction
    std::array<std::uint32_t, 2> aim_height; // and its height: two f32, or one s8 when the second is 0
    std::uint32_t camera;        // the camera's instance: its pointer,
    std::uint32_t camera_inside; // and where in that object the camera itself is, 0 when it is the object
    std::uint32_t mode;          // in the camera, the byte for what it does,
    std::uint8_t follows, aims, scope; // and its values
    // In the camera: its direction, and the one it shows, which goes after it a tenth of a second behind. Both are moved, so
    // that the picture answers at once.
    std::array<std::uint32_t, 2> turn;
    std::array<std::uint32_t, 2> tilt; // s16, the camera's tilt, the same way, or 0: it has views
    std::uint32_t level, view;   // which view, and a pointer to it
    std::uint32_t views;         // the first of the six
    std::uint32_t options;       // the instance with the options,
    std::uint32_t option_camera, option_aim, option_scope; // and in it the axes the other way in each mode
    // A sixtieth of a second of the game's own controls at their fastest.
    float turn_speed, tilt_speed, aim_speed, scope_speed, height_speed;
};

inline CameraLayout camera_layout(const Addresses& at) {
    return {at.player, 0xa98, 0xa350, {0xa37c, 0xa380}, at.camera, 0, 0xe30, 1, 2, 4, {0xe8c, 0xec4}, {0xe88, 0xec0}, 0, 0, 0,
            at.game_control, 0x6b, 0x6f, 0x6d, 513.0f, 192.5f, 201.3f, 64.0f, 1.5f};
}

struct CameraSettings {
    bool analog = false; // the right stick; the mouse always moves them
    int turn_speed = 100, tilt_speed = 100, aim_speed = 100, mouse_speed = 100; // percent
    bool operator==(const CameraSettings&) const = default;
};

class AnalogCamera {
public:
    explicit AnalogCamera(const CameraLayout& at) : at_(at) {}

    struct Input {
        float stick_x = 0, stick_y = 0; // -1 to 1, right and up
        float mouse_x = 0, mouse_y = 0; // how far it moved, in pointer units, right and down
    };
    struct Taken {
        bool stick = false, mouse = false; // the game must not see them
    };

    // Moves the camera or the aim for `frames` sixtieths of a second of the game's time. Never throws.
    Taken step(ctr::GuestMemory& memory, const CameraSettings& settings, const Input& input, float frames) {
        try {
            const std::uint32_t player = memory.read32(at_.player);
            const std::uint32_t hunter = player != 0 ? memory.read32(player + at_.hunter) : 0;
            const std::uint32_t object = memory.read32(at_.camera);
            const std::uint32_t camera = object != 0 && at_.camera_inside != 0 ? memory.read32(object + at_.camera_inside) : object;
            const std::uint32_t options = memory.read32(at_.options);
            if (hunter == 0 || camera == 0 || options == 0) {
                release(memory);
                return {};
            }
            const std::uint8_t mode = memory.read8(camera + at_.mode);
            const bool scope = mode == at_.scope;
            if (mode == at_.follows) {
                move_camera(memory, camera, memory.read8(options + at_.option_camera), settings, input, frames);
            } else if (scope || mode == at_.aims) {
                move_aim(memory, hunter, memory.read8(options + (scope ? at_.option_scope : at_.option_aim)), scope, settings, input, frames);
            } else {
                rest_ = {};
                return {};
            }
            return {settings.analog, true};
        } catch (const ctr::GuestFault&) {
            return {};
        }
    }

    // Gives back the view this changed, for a camera left to the game.
    void release(ctr::GuestMemory& memory) noexcept {
        if (!original_) return;
        try {
            memory.write(changed_, original_->data(), sizeof(View));
        } catch (const ctr::GuestFault&) {
        }
        original_.reset();
        pitch_.reset();
    }

    static constexpr int kViews = 6;
    using View = std::array<float, 10>; // a view as the game has it: the first is not a number, and none of these
    static constexpr std::size_t kEye = 1, kBack = 2, kLooksAt = 5;

    // The angle a view looks down at, in radians.
    static float pitch_of(const View& v) { return std::atan2(v[kEye] - v[kLooksAt], v[kBack]); }

    // The view for an angle between the first view's and the last's. Between two views, the way from one to the other;
    // above the second, its distance from the hunter, for the first is much nearer and would zoom in.
    static View view_at(const std::array<View, kViews>& views, float pitch) {
        std::size_t i = 0;
        while (i + 2 < views.size() && pitch < pitch_of(views[i + 1])) ++i;
        const View &a = views[i], &b = views[i + 1];
        const float from = pitch_of(a), to = pitch_of(b);
        const float s = from != to ? std::clamp((pitch - from) / (to - from), 0.0f, 1.0f) : 0.0f;
        View out = a;
        for (std::size_t n = 1; n < out.size(); ++n) out[n] = a[n] + (b[n] - a[n]) * s;
        if (i == 0) {
            const float distance = std::hypot(b[kEye] - b[kLooksAt], b[kBack]);
            out[kEye] = out[kLooksAt] + distance * std::sin(pitch);
            out[kBack] = distance * std::cos(pitch);
        }
        return out;
    }

private:
    static constexpr float kDeadZone = 0.15f;
    // What a unit of the mouse's motion is worth at 100%: the same angles as in the PSP games (games/shared/analog_camera.cpp).
    static constexpr float kMouseTurn = 24.0f, kMouseTilt = 16.7f, kMouseHeight = 0.2f;
    static constexpr float kScopeMouse = 1.0f / 3.0f; // the scope shows a third of the view: the mouse goes as far on the screen
    static constexpr int kTiltLeast = -12032, kTiltMost = 10240; // where 4 Ultimate stops it

    // How far an axis is pushed past the dead zone, -1 to 1.
    static float push(float axis) {
        return std::copysign(std::clamp((std::fabs(axis) - kDeadZone) / (1.0f - kDeadZone), 0.0f, 1.0f), axis);
    }
    // The aim's: squared, so that a light push makes a fine correction.
    static float aim_push(float axis) {
        const float p = push(axis);
        return p * std::fabs(p);
    }
    static float percent(int value) { return static_cast<float>(value) / 100.0f; }

    // The whole part of `by`, keeping the rest for the next frame, so that a slow motion still moves.
    static int whole(float by, float& rest) {
        const float sum = by + rest;
        const float n = std::trunc(sum);
        rest = sum - n;
        return static_cast<int>(n);
    }

    static void turn(ctr::GuestMemory& memory, std::uint32_t at, int by) {
        if (by != 0) memory.write16(at, static_cast<std::uint16_t>(memory.read16(at) + by));
    }

    void move_camera(ctr::GuestMemory& memory, std::uint32_t camera, std::uint8_t reversed, const CameraSettings& s, const Input& in, float frames) {
        const float stick = s.analog ? frames : 0.0f;
        const float mouse = percent(s.mouse_speed);
        const float right = push(in.stick_x) * stick * at_.turn_speed * percent(s.turn_speed) + in.mouse_x * mouse * kMouseTurn;
        const float up = push(in.stick_y) * stick * at_.tilt_speed * percent(s.tilt_speed) - in.mouse_y * mouse * kMouseTilt;
        const int by = whole((reversed & 2) != 0 ? right : -right, rest_[0]);
        for (const std::uint32_t at : at_.turn) turn(memory, camera + at, by);
        const float raise = (reversed & 1) != 0 ? -up : up;
        if (at_.tilt[0] != 0) {
            const int now = static_cast<std::int16_t>(memory.read16(camera + at_.tilt[0]));
            const int next = std::clamp(now + whole(raise, rest_[1]), std::min(now, kTiltLeast), std::max(now, kTiltMost));
            for (const std::uint32_t at : at_.tilt) turn(memory, camera + at, next - now);
        } else {
            tilt_views(memory, camera, raise);
        }
    }

    // 3 Ultimate: the view the camera stands on becomes the one at the angle asked for. The game's own steps go on from it:
    // it takes another view, and this one is given back.
    void tilt_views(ctr::GuestMemory& memory, std::uint32_t camera, float raise) {
        const std::uint32_t level = memory.read32(camera + at_.level);
        if (level >= kViews) return release(memory);
        const std::uint32_t address = at_.views + level * static_cast<std::uint32_t>(sizeof(View));
        if (memory.read32(camera + at_.view) != address) return release(memory);
        if (changed_ != address) release(memory);
        if (raise == 0.0f) return;
        std::array<View, kViews> views;
        memory.read(at_.views, views.data(), sizeof views);
        if (original_) views[level] = *original_;
        else original_ = views[level];
        changed_ = address;
        const float most = pitch_of(views.front()), least = pitch_of(views.back());
        const float now = pitch_ ? *pitch_ : pitch_of(views[level]);
        pitch_ = std::clamp(now - raise * 2.0f * 3.14159265f / 65536.0f, least, most); // up looks up, from lower down
        View next = view_at(views, *pitch_);
        next[0] = views[level][0];
        memory.write(address, next.data(), sizeof next);
    }

    void move_aim(ctr::GuestMemory& memory, std::uint32_t hunter, std::uint8_t reversed, bool scope, const CameraSettings& s, const Input& in, float frames) {
        const float stick = s.analog ? frames * percent(s.aim_speed) : 0.0f;
        const float mouse = percent(s.mouse_speed) * (scope ? kScopeMouse : 1.0f);
        const float right = aim_push(in.stick_x) * stick * (scope ? at_.scope_speed : at_.aim_speed) + in.mouse_x * mouse * kMouseTurn;
        const float up = aim_push(in.stick_y) * stick * at_.height_speed - in.mouse_y * mouse * kMouseHeight;
        turn(memory, hunter + at_.aim_turn, whole((reversed & 2) != 0 ? right : -right, rest_[0]));
        const float raise = (reversed & 1) != 0 ? -up : up;
        if (at_.aim_height[1] != 0) {
            if (raise == 0.0f) return;
            const float now = std::bit_cast<float>(memory.read32(hunter + at_.aim_height[0]));
            const float next = std::clamp(now + raise, -100.0f, 100.0f);
            for (const std::uint32_t at : at_.aim_height) memory.write32(hunter + at, std::bit_cast<std::uint32_t>(next));
        } else if (const int by = whole(raise, rest_[1]); by != 0) {
            const int now = static_cast<std::int8_t>(memory.read8(hunter + at_.aim_height[0]));
            memory.write8(hunter + at_.aim_height[0], static_cast<std::uint8_t>(std::clamp(now + by, -100, 100)));
        }
    }

    CameraLayout at_;
    std::array<float, 2> rest_{};
    // 3 Ultimate's view that this changed: where, and as the game had it; and the angle it is at.
    std::uint32_t changed_ = 0;
    std::optional<View> original_;
    std::optional<float> pitch_;
};

} // namespace mhf::mh4u
