// PSP-style controls for Monster Hunter Dos (option "--psp-controls").
//
// The game attacks with the right stick. The later games on PSP attack with Triangle and Circle, so with the option on
// the hunter's own copy of the pad is rewritten just before the game hands it to the hunter: the buttons become the
// stick direction that weapon uses for the same move, and the right stick turns the camera like the D-pad. Menus read
// the pad elsewhere and are not touched.
//
// Triangle, Circle, both together   the weapon's three moves (table below)
// Select                            kick; R3 opens the chat and L3 changes the map, which Triangle and Select did
// Square                            puts the weapon away; with Sword and Shield, R1 + Square uses an item
// Triangle, Great Sword put away    draws it with a slash at once; held, the slash is charged
// L2 held                           the item bar: Square and Circle choose there, and a gunner's Triangle and Cross
//
// With "--analog-camera" as well, the right stick turns the camera as fast as it is pushed and tilts it smoothly
// between the game's highest and lowest views, inside the game's own D-pad camera code; while the hunter aims a bow or a
// bowgun it moves the aim in the same way. With "--mouse-camera" the mouse does both, whatever the other two say. The
// options and their speeds, in percent, are the ones Freedom Unite has.
#include "controls.hpp"

#include "hooks.hpp"

#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_pad.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace
{
    // The game's button and stick words.
    enum : uint16_t
    {
        PadUp = 0x2000, PadDown = 0x1000, PadLeft = 0x800, PadRight = 0x400,
        Square = 0x200, Triangle = 0x100, R1 = 0x80, Cross = 0x40, Circle = 0x20, L2 = 0x4, L3 = 0x2, R3 = 0x1, Select = 0x4000,
        StickLeft = 0x800,                                                // left stick, in the stick word
        AimUp = 0x20, AimDown = 0x10, AimLeft = 0x8, AimRight = 0x4, AimAll = 0x3C, // right stick, in the stick word
    };

    // This frame's copies of the first pad, which the hunter's input is made from.
    constexpr uint32_t kButtons = 0x6AE0A0, kSticks = 0x6AE098, kAimAngle = 0x6AE092, kAimPush = 0x6AE08A;
    constexpr uint32_t kPadPressed = 0x6AE0B4;
    // What they are made from: the first pad's own report (its right stick's x and y, u8), and the game's angle and push.
    constexpr uint32_t kReportStick = 0x24BDC4, kPadAngle = 0x6AE0C2, kPadPush = 0x6AE0C6;
    constexpr uint32_t kHunters = 0x5F89D0, kHunterSize = 0x970, kWeapon = 0x2, kGunner = 0x3, kWeaponDrawn = 0x12;

    constexpr uint32_t kReadPads = 0x36CD10;   // makes the copies above, once a frame
    constexpr uint32_t kHunterInput = 0x3AC6C0; // (hunter) copies them into the hunter
    constexpr uint32_t kChatKey = 0x36B830;     // asks for the keyboard's chat key, right before Triangle is looked at
    constexpr uint32_t kMapButton = 0x3479C0;   // (pressed, held) changes the map with Select
    constexpr uint32_t kQuestChat = 0x33EBF4, kVillageChat = 0x33EFEC;

    enum Move : uint8_t { None, Up, Down, Left, Right, Click };
    struct WeaponMoves { Move triangle, circle, both, select; };
    // By the game's weapon number.
    constexpr WeaponMoves kMoves[] = {
        {Down, Left, Right, Click},  // Great Sword: overhead slash (hold to charge), side slash, rising slash, kick
        {Down, Click, Up, Up},       // Heavy Bowgun: reload, fire, melee
        {Up, Down, Up, None},        // Hammer: pound, side swing
        {Up, Down, Click, None},     // Lance: middle thrust, high thrust, charge
        {Up, Right, Down, None},     // Sword and Shield: slashes, round slash, lunge
        {Down, Click, Up, Up},       // Light Bowgun
        {Up, Right, Down, Left},     // Dual Blades: slashes, spin, lunge
        {Up, Click, Down, None},     // Long Sword: overhead slash, thrust, fade slash
        {Left, Down, Up, None},      // Hunting Horn: swing, handle poke, slam
        {Up, Click, Down, None},     // Gunlance: thrust, shell, rising slash
        {Down, Up, Click, None},     // Bow: draw the string (hold), melee, coating
    };
    enum : uint8_t { GreatSword = 0, SwordAndShield = 4, DualBlades = 6, Gunlance = 9, Bow = 10 };

    // What the hunter is doing: a group, a number in it and three steps the game counts from 0.
    constexpr uint32_t kActionGroup = 0x14, kAction = 0x15, kActionSteps = 0x5;
    // The Great Sword's two attacks out of the sheath: stick up slashes at once, stick down charges first.
    constexpr uint8_t kAttacks = 1, kDrawSlash = 0x0D, kDrawCharge = 0x14;
    constexpr int kDrawHeldFor = 5; // game frames (30 a second) after which Triangle is held, not tapped
    constexpr uint32_t kStartMotion = 0x3B0430; // (hunter, motion, blend, first frame)
    constexpr uint32_t kDrawChargeMotion = 0x597, kMotionFrame = 0x15C;

    uint16_t read16(const uint8_t *rdram, uint32_t a) { uint16_t v; std::memcpy(&v, rdram + a, 2); return v; }
    void write16(uint8_t *rdram, uint32_t a, uint16_t v) { std::memcpy(rdram + a, &v, 2); }

    // Which of Triangle, Circle or both counts right now. A press waits one frame for the other button, unless only one
    // can count; it then lasts until its buttons are let go, and letting go of one never starts the other again.
    struct Attack
    {
        uint16_t previous = 0, waiting = 0, active = 0;
        uint16_t next(uint16_t held, bool onlyOne)
        {
            const uint16_t pressed = held & ~previous;
            previous = held;
            if (waiting)
            {
                active = waiting | pressed;
                waiting = 0;
                return active;
            }
            if (pressed == (Triangle | Circle) || (pressed && onlyOne))
                return active = pressed;
            if (pressed)
            {
                waiting = pressed;
                return active = 0;
            }
            if ((held & active) != active)
                active = 0;
            return active;
        }
    } g_attack;

    // The analog camera. Offsets are in the camera's follow state, which the game keeps in s3 while it works on it.
    constexpr uint32_t kCameraFloor = 0x31BF80, kCameraFloorCaller = 0x31ACD0; // first call after its buttons are copied
    constexpr uint32_t kCameraRotate = 0x336C00, kCameraRotateCaller = 0x31B2F4; // turns the chosen view's eye around
    constexpr uint32_t kTargetTurn = 0x68, kCameraHeld = 0x6C, kCameraPressed = 0x6E, kView = 0x70;
    constexpr uint32_t kViewTable = 0x3C, kChosenView = 0x40, kLookAtY = 0x34, kEyeY = 0x174, kEyeBack = 0x178;
    constexpr uint32_t kHunterY = 0xB0, kCameraSetting = 0x6ADCBF;
    // The camera has a copy of its own of the pad as it is (the hunter's translated one never gets to it), empty while
    // the game keeps the pad from it. This function gives the follow state its buttons, or none while the hunter aims.
    constexpr uint32_t kCameraInput = 0x31BC80;
    constexpr uint32_t kCopyHeld = 0x65E, kCopyPressed = 0x660, kCopyAngle = 0x664, kCopyPush = 0x666, kFollow = 0x3B0;
    constexpr uint16_t kStickMark = PadLeft | PadRight; // both at once: "the stick is pushed"; the game turns by nothing
    constexpr float kTurnPerFrame = 0x47E;              // the D-pad's own speed
    constexpr float kTiltPerFrame = 0.0384f;            // radians, as in Freedom Unite
    constexpr float kDeadZone = 0.15f;

    using mhf::mhdos::control_settings;
    using mhf::mhdos::Hook;
    using mhf::mhdos::read32;
    std::array<float, 2> g_stick{}; // the right stick for the camera, this frame
    // The mouse's motion this frame, as pushes of a stick (right and up): kMousePerPush pointer units are a full one, and a
    // fling counts as kMouseMost at the most. As in the PSP games.
    constexpr float kMousePerPush = 24.0f, kMouseMost = 8.0f;
    std::array<float, 2> g_mouse{};
    double g_mouseX = 0, g_mouseY = 0; // where its added-up motion stood at the last read
    uint16_t g_dpad = 0;            // or the D-pad it stands for, without the analog camera
    float g_tilt = 0.0f, g_pitch = 0.0f, g_turnRest = 0.0f;
    bool g_tilted = false;
    int g_view = -1;

    float readFloat(const uint8_t *rdram, uint32_t a) { float v; std::memcpy(&v, rdram + a, 4); return v; }
    void writeFloat(uint8_t *rdram, uint32_t a, float v) { std::memcpy(rdram + a, &v, 4); }
    bool inRam(uint32_t a, uint32_t size) { return a >= 0x100000u && a < 0x2000000u - size; }

    // How far the right stick is pushed past the dead zone along x (right) and y (up), -1 to 1, from a copy of the pad.
    std::array<float, 2> rightStick(const uint8_t *rdram, uint32_t angleAt, uint32_t pushAt)
    {
        const float push = read16(rdram, pushAt) / 127.0f;
        const float angle = read16(rdram, angleAt) * (6.2831853f / 65536.0f);
        const auto axis = [](float v)
        { return std::copysign(std::clamp((std::abs(v) - kDeadZone) / (1.0f - kDeadZone), 0.0f, 1.0f), v); };
        return {axis(push * std::cos(angle)), axis(push * std::sin(angle))};
    }

    bool stickIsAnalog() { return control_settings.psp_controls && control_settings.analog_camera; }

    // The game takes a push of less than about 40% for none. The analog camera and the aim want the light ones too, so the
    // pad gets back what its report says, before the game hands it to the camera and the hunter.
    void restoreLightPush(uint8_t *rdram)
    {
        if (!stickIsAnalog() || read16(rdram, kPadPush) != 0)
            return;
        const float x = rdram[kReportStick] - 128.0f, y = 128.0f - rdram[kReportStick + 1];
        const float push = std::hypot(x, y);
        if (push < kDeadZone * 127.0f || push > 80.0f) // more is not a light push: no controller there
            return;
        write16(rdram, kPadAngle, static_cast<uint16_t>(static_cast<int>(std::atan2(y, x) * (65536.0f / 6.2831853f))));
        write16(rdram, kPadPush, static_cast<uint16_t>(push));
    }

    void readMouse()
    {
        const double x = control_settings.mouse_x, y = control_settings.mouse_y;
        const float speed = control_settings.mouse ? control_settings.mouse_speed / 100.0f / kMousePerPush : 0.0f;
        const auto push = [speed](double motion) { return std::clamp(static_cast<float>(motion) * speed, -kMouseMost, kMouseMost); };
        g_mouse = {push(x - g_mouseX), push(g_mouseY - y)};
        g_mouseX = x;
        g_mouseY = y;
    }

    // Before the camera takes its buttons: the stick is the D-pad or, for the analog camera and the mouse, a mark.
    void stickToCamera(uint8_t *rdram, uint32_t camera)
    {
        g_stick = control_settings.psp_controls ? rightStick(rdram, camera + kCopyAngle, camera + kCopyPush) : std::array<float, 2>{};
        const uint16_t held = read16(rdram, camera + kCopyHeld);
        const bool analog = stickIsAnalog(), moved = g_mouse[0] != 0.0f || g_mouse[1] != 0.0f;
        if (moved || (analog && (g_stick[0] != 0.0f || g_stick[1] != 0.0f)))
        {
            write16(rdram, camera + kCopyHeld, held | kStickMark);
            g_dpad = 0;
            return;
        }
        if (analog)
            return;
        const auto [x, y] = g_stick;
        uint16_t dpad = 0;
        if (std::max(std::abs(x), std::abs(y)) > 0.4f) // the stronger direction, and the other when it is a diagonal
        {
            if (std::abs(x) > 0.5f * std::abs(y)) dpad |= x > 0 ? PadRight : PadLeft;
            if (std::abs(y) > 0.5f * std::abs(x)) dpad |= y > 0 ? PadUp : PadDown;
        }
        write16(rdram, camera + kCopyHeld, held | dpad);
        write16(rdram, camera + kCopyPressed, read16(rdram, camera + kCopyPressed) | (dpad & ~g_dpad));
        g_dpad = dpad;
    }

    // The camera has its buttons: with the mark still there, the stick is the camera's.
    void turnCamera(uint8_t *rdram, uint32_t camera)
    {
        g_tilt = 0.0f;
        const uint16_t held = read16(rdram, camera + kCameraHeld);
        const float stick = stickIsAnalog() ? 1.0f / 100.0f : 0.0f;
        float x = g_stick[0] * control_settings.turn_speed * stick + g_mouse[0];
        float y = g_stick[1] * control_settings.tilt_speed * stick + g_mouse[1];
        if ((held & kStickMark) != kStickMark || (x == 0.0f && y == 0.0f))
            return;
        const uint8_t setting = rdram[kCameraSetting]; // the game's camera setting: 1 reverses the tilt, 2 both
        if (setting != 0) y = -y;
        if (setting == 2) x = -x;
        // The mark stays while turning: it keeps the game from following the hunter, as the D-pad does.
        if (x == 0.0f)
            write16(rdram, camera + kCameraHeld, static_cast<uint16_t>(held & ~kStickMark));
        const float turn = -x * kTurnPerFrame + g_turnRest;
        g_turnRest = x != 0.0f ? turn - std::trunc(turn) : 0.0f;
        write16(rdram, camera + kTargetTurn, static_cast<uint16_t>(read16(rdram, camera + kTargetTurn) + static_cast<int>(turn)));
        g_tilt = y * kTiltPerFrame;
    }

    // A view: where the eye is around what it looks at.
    struct View { float pitch, distance, lookAtY; };

    // The game has picked one of its four views. The stick moves along a curve through them; the view number follows to
    // the nearest one, and stepping it with the D-pad goes to that view. View 0 is a close-up: only its angle is used,
    // from the next view's distance, so that tilting never zooms.
    void tiltCamera(uint8_t *rdram, uint32_t camera, uint32_t hunter, uint32_t stack)
    {
        constexpr uint32_t kViewSize = 0x20;
        const uint32_t table = read32(rdram, camera + kViewTable) + kViewSize;
        const int view = rdram[camera + kView];
        const uint32_t chosen = read32(rdram, camera + kChosenView);
        if (view > 3 || !inRam(table, 4 * kViewSize) || chosen != table + view * kViewSize ||
            readFloat(rdram, stack + kEyeY) != readFloat(rdram, chosen + 4) ||
            readFloat(rdram, stack + kEyeBack) != readFloat(rdram, chosen + 8))
            return; // a view of its own (aiming, being carried...)

        std::array<View, 4> views;
        for (uint32_t i = 0; i < 4; ++i)
        {
            const uint32_t at = table + i * kViewSize;
            const float lookAt = readFloat(rdram, at + 16), rise = readFloat(rdram, at + 4) - lookAt, back = readFloat(rdram, at + 8);
            views[i] = {std::atan2(rise, back), std::hypot(rise, back), lookAt};
        }
        auto curve = views;
        curve[0] = {views[0].pitch, views[1].distance, views[1].lookAtY};
        for (int i = 1; i < 4; ++i)
            if (!(curve[i].pitch < curve[i - 1].pitch))
                return;

        if (view != g_view) // the first frame, or the D-pad stepped
        {
            g_view = view;
            g_tilted = false;
            g_pitch = views[view].pitch;
        }
        if (g_tilt != 0.0f)
        {
            g_pitch = std::clamp(g_pitch - g_tilt, curve[3].pitch, curve[0].pitch);
            g_tilted = true;
            int nearest = 0;
            for (int i = 1; i < 4; ++i)
                if (std::abs(curve[i].pitch - g_pitch) < std::abs(curve[nearest].pitch - g_pitch))
                    nearest = i;
            g_view = nearest;
            rdram[camera + kView] = static_cast<uint8_t>(nearest);
        }
        if (!g_tilted)
            return;
        const float pitch = std::clamp(g_pitch, curve[3].pitch, curve[0].pitch); // places differ
        int i = 0;
        while (i < 2 && pitch < curve[i + 1].pitch)
            ++i;
        const float t = (curve[i].pitch - pitch) / (curve[i].pitch - curve[i + 1].pitch);
        const float distance = std::lerp(curve[i].distance, curve[i + 1].distance, t);
        const float lookAt = std::lerp(curve[i].lookAtY, curve[i + 1].lookAtY, t);
        writeFloat(rdram, stack + kEyeY, lookAt + distance * std::sin(pitch));
        writeFloat(rdram, stack + kEyeBack, distance * std::cos(pitch));
        writeFloat(rdram, camera + kLookAtY, readFloat(rdram, hunter + kHunterY) + lookAt);
    }

    // The hunter's aim, a scope's or a bow's. The D-pad turns it (and the hunter) by 576 a frame and raises it by 5, from
    // -100 to 100; the same numbers as in the PSP games, in the hunter of this one.
    constexpr uint32_t kYaw = 0xE, kYawCopy = 0xA4, kAimHeight = 0x821; // u16, u16, s8
    constexpr uint32_t kAiming = 0x6AF; // counts down to 0 from 10, where each frame of aiming puts it
    constexpr float kAimTurn = 576.0f, kAimRaise = 5.0f;
    constexpr int kAimHighest = 100;
    float g_aimTurnRest = 0.0f, g_aimRaiseRest = 0.0f; // the part of a move too small for this frame

    // Moves the aim by a push along x (right) and y (up), 1 as a frame of the D-pad.
    void moveAim(uint8_t *rdram, uint32_t hunter, float x, float y)
    {
        const float turn = -x * kAimTurn + g_aimTurnRest, raise = y * kAimRaise + g_aimRaiseRest;
        const long wholeTurn = x == 0.0f ? 0 : std::lround(turn), wholeRaise = y == 0.0f ? 0 : std::lround(raise);
        g_aimTurnRest = x == 0.0f ? 0.0f : turn - static_cast<float>(wholeTurn);
        g_aimRaiseRest = y == 0.0f ? 0.0f : raise - static_cast<float>(wholeRaise);
        if (wholeTurn != 0)
        {
            const uint16_t yaw = static_cast<uint16_t>(read16(rdram, hunter + kYaw) + wholeTurn);
            write16(rdram, hunter + kYaw, yaw);
            write16(rdram, hunter + kYawCopy, yaw);
        }
        if (wholeRaise != 0)
        {
            const int height = static_cast<int8_t>(rdram[hunter + kAimHeight]) + static_cast<int>(wholeRaise);
            rdram[hunter + kAimHeight] = static_cast<uint8_t>(std::clamp(height, -kAimHighest, kAimHighest));
        }
    }

    // While the hunter aims, the mouse and the analog stick move the aim. True when the stick does, which is then not the
    // D-pad as well. A bow aims for as long as R1 is held with it out, and kAiming is not for it.
    bool aimWithStick(uint8_t *rdram, uint32_t hunter, bool r1)
    {
        const bool bow = r1 && rdram[hunter + kWeapon] == Bow && rdram[hunter + kWeaponDrawn] != 0;
        if (rdram[hunter + kAiming] == 0 && !bow)
        {
            g_aimTurnRest = g_aimRaiseRest = 0.0f;
            return false;
        }
        const bool analog = stickIsAnalog();
        auto [x, y] = analog ? rightStick(rdram, kAimAngle, kAimPush) : std::array<float, 2>{};
        const float speed = control_settings.aim_speed / 100.0f; // of the push squared: a light one makes a fine correction
        moveAim(rdram, hunter, x * std::abs(x) * speed + g_mouse[0], y * std::abs(y) * speed + g_mouse[1]);
        return analog;
    }

    bool g_newFrame = false;
    // The advanced controls' own chat and map buttons: L1 and L2 among the hunter's, which has no use for them.
    uint16_t g_actionHeld = 0, g_actionPressed = 0;
    // Sword and Shield moves that need the shield lowered first: R1 is let go and the button tapped for a moment.
    int g_lowerShield = 0;
    uint16_t g_lowerFor = 0, g_lastButtons = 0;
    int g_chargeFrom = 0;      // the frame of its motion the drawing charge starts at, for the time already spent
    int g_drawHeld = 0;        // frames Triangle has been held since it drew the Great Sword, 0 when that is over
    uint16_t g_chosenWith = 0; // held since the item bar took them: no attack, even once L2 is let go

    // The hunter's copy of the right stick: one direction, or none.
    void pushRightStick(uint8_t *rdram, uint16_t aim)
    {
        const uint16_t angle = aim == AimUp ? 0x3F49 : aim == AimDown ? 0xBF49 : aim == AimLeft ? 0x7F49 : 0;
        write16(rdram, kSticks, static_cast<uint16_t>((read16(rdram, kSticks) & ~AimAll) | aim));
        write16(rdram, kAimAngle, angle);
        write16(rdram, kAimPush, aim ? 0x7F : 0);
    }

    // Triangle draws the Great Sword with the slash that comes at once. Still held a moment later, the slash becomes the
    // charged one, so that a tap never waits and holding charges as it does with the sword out.
    Move drawGreatSword(uint8_t *rdram, uint32_t hunter, bool drawn, bool held)
    {
        const bool slashing = drawn && rdram[hunter + kActionGroup] == kAttacks && rdram[hunter + kAction] == kDrawSlash;
        if (!held || (drawn && !slashing))
        {
            g_drawHeld = 0;
            return None;
        }
        if (!drawn)
        {
            g_chargeFrom = 0;
            g_drawHeld = 1;
            return Up;
        }
        if (g_drawHeld == 0 || ++g_drawHeld <= kDrawHeldFor)
            return g_drawHeld ? Up : None;
        g_drawHeld = 0;
        rdram[hunter + kAction] = kDrawCharge;
        std::memset(rdram + hunter + kActionSteps, 0, 3);
        g_chargeFrom = std::clamp(static_cast<int>(readFloat(rdram, hunter + kMotionFrame)) + 2, 0, 2 * kDrawHeldFor + 2); // two a game frame
        return Down;
    }

    void translate(uint8_t *rdram, uint32_t hunter, bool stickAims)
    {
        const uint16_t pad = read16(rdram, kButtons), sticks = read16(rdram, kSticks);
        const uint8_t weapon = rdram[hunter + kWeapon];
        const bool drawn = rdram[hunter + kWeaponDrawn] != 0;
        // What the item bar takes, for the game to read as it is.
        const uint16_t bar = g_chosenWith | (!(pad & L2) ? 0 : rdram[hunter + kGunner] == 1 ? Square | Circle | Triangle | Cross : Square | Circle);
        g_chosenWith = bar & pad;
        const uint16_t pressed = pad & ~g_lastButtons & ~bar;
        g_lastButtons = pad;

        uint16_t out = pad & ~(Triangle | Select | R3 | L3);
        // Where the hunter aims with the D-pad, the right stick does too.
        if (!stickAims)
        {
            if (sticks & AimUp) out |= PadUp;
            if (sticks & AimDown) out |= PadDown;
            if (sticks & AimLeft) out |= PadLeft;
            if (sticks & AimRight) out |= PadRight;
        }

        const bool guard = (pad & R1) != 0;
        const uint16_t attack = g_attack.next(pad & ~bar & (drawn ? Triangle | Circle : Triangle), !drawn);
        Move move = None;
        if (weapon < std::size(kMoves))
        {
            const WeaponMoves &w = kMoves[weapon];
            if (attack == (Triangle | Circle)) move = w.both;
            else if (attack == Triangle) move = w.triangle;
            else if (attack == Circle) move = w.circle;
            else if (pad & Select) move = drawn ? w.select : Click;

            if (weapon == GreatSword)
            {
                const Move draw = drawGreatSword(rdram, hunter, drawn, attack == Triangle);
                if (draw != None) move = draw;
            }
            if (drawn)
            {
                out &= ~Circle;
                if (weapon == DualBlades && attack == Circle && (sticks & StickLeft)) move = Left;
                if (weapon == Gunlance && guard && attack) // behind the shield: thrust, reload, Wyvern's Fire
                    move = attack == Triangle ? Up : attack == Circle ? Down : Click;
                if (weapon == SwordAndShield)
                {
                    if (guard && attack == Circle) move = Up; // shield slash
                    if (guard && (pressed & (Square | Triangle)))
                    {
                        g_lowerShield = 20;
                        g_lowerFor = pressed & (Square | Triangle);
                    }
                    if (out & Square)
                        out = static_cast<uint16_t>((out & ~Square) | (guard ? 0 : Circle));
                    if (g_lowerShield > 0)
                    {
                        out &= ~(R1 | Circle);
                        move = None;
                        if (--g_lowerShield & 2)
                        {
                            if (g_lowerFor & Square) out |= Square;
                            else move = Click; // rising slash
                        }
                    }
                }
            }
            else
                g_lowerShield = 0;
        }

        uint16_t aim = 0;
        switch (move)
        {
        case Up: aim = AimUp; break;
        case Down: aim = AimDown; break;
        case Left: aim = AimLeft; break;
        case Right: aim = AimRight; break;
        case Click: out |= R3; break;
        case None: break;
        }
        write16(rdram, kButtons, static_cast<uint16_t>((out & ~bar) | (pad & bar)));
        pushRightStick(rdram, aim);
    }

    // The advanced controls' buttons, as if the hunter's copy of the pad had them: the game's own controls.
    void press(uint8_t *rdram, uint16_t held)
    {
        using B = PSPadBackend;
        constexpr struct { uint16_t button, word; } kWords[] = {
            {B::Triangle, Triangle}, {B::Circle, Circle}, {B::Cross, Cross}, {B::Square, Square},
            {B::R1, R1}, {B::L3, L3}, {B::R3, R3}, {B::Select, Select},
        };
        uint16_t out = read16(rdram, kButtons);
        for (const auto &w : kWords)
            if (held & w.button) out |= w.word;
        write16(rdram, kButtons, out);
        const uint16_t aim = held & B::Up ? AimUp : held & B::Down ? AimDown : held & B::Left ? AimLeft : held & B::Right ? AimRight : 0;
        if (aim != 0)
            pushRightStick(rdram, aim);
    }

    void readPads(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_newFrame = true;
        const uint16_t held = control_settings.hunter_buttons;
        g_actionPressed = held & ~g_actionHeld;
        g_actionHeld = held;
        readMouse();
        restoreLightPush(rdram);
        Hook<kReadPads>::original(rdram, ctx, runtime);
    }

    void hunterInput(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (g_newFrame && getRegU32(ctx, 4) == 0u) // the first hunter is the one at this console
        {
            g_newFrame = false;
            const bool r1 = (read16(rdram, kButtons) & R1) != 0 || (g_actionHeld & PSPadBackend::R1) != 0;
            const bool stickAims = aimWithStick(rdram, kHunters, r1);
            if (control_settings.psp_controls)
                translate(rdram, kHunters, stickAims);
            if (g_actionHeld != 0)
                press(rdram, g_actionHeld);
        }
        Hook<kHunterInput>::original(rdram, ctx, runtime);
    }

    void startMotion(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (g_chargeFrom != 0 && getRegU32(ctx, 4) == kHunters && getRegU32(ctx, 5) == kDrawChargeMotion)
        {
            SET_GPR_U32(ctx, 7, static_cast<uint32_t>(g_chargeFrom));
            g_chargeFrom = 0;
        }
        Hook<kStartMotion>::original(rdram, ctx, runtime);
    }

    // The two callers keep the newly pressed buttons in a register and look at Triangle next.
    void chatKey(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t caller = getRegU32(ctx, 31);
        if (caller == kQuestChat || caller == kVillageChat)
        {
            const int reg = caller == kQuestChat ? 18 : 16;
            uint32_t pressed = getRegU32(ctx, reg);
            if (control_settings.psp_controls)
                pressed = (pressed & ~static_cast<uint32_t>(Triangle)) | ((read16(rdram, kPadPressed) & R3) ? Triangle : 0u);
            if (g_actionPressed & PSPadBackend::L1)
                pressed |= Triangle;
            SET_GPR_U32(ctx, reg, pressed);
        }
        Hook<kChatKey>::original(rdram, ctx, runtime);
    }

    void mapButton(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t pressed = getRegU32(ctx, 4);
        if (control_settings.psp_controls)
            pressed = (pressed & ~static_cast<uint32_t>(Select)) | ((pressed & L3) ? Select : 0u);
        if (g_actionPressed & PSPadBackend::L2)
            pressed |= Select;
        SET_GPR_U32(ctx, 4, pressed);
        Hook<kMapButton>::original(rdram, ctx, runtime);
    }

    void cameraInput(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t camera = getRegU32(ctx, 4);
        if ((control_settings.psp_controls || control_settings.mouse) && getRegU32(ctx, 5) == camera + kFollow) // its start; a call the game goes on with later has other registers
            stickToCamera(rdram, camera);
        Hook<kCameraInput>::original(rdram, ctx, runtime);
    }

    void cameraFloor(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if ((stickIsAnalog() || control_settings.mouse) && getRegU32(ctx, 31) == kCameraFloorCaller)
            turnCamera(rdram, getRegU32(ctx, 4));
        Hook<kCameraFloor>::original(rdram, ctx, runtime);
    }

    void cameraRotate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if ((stickIsAnalog() || control_settings.mouse) && getRegU32(ctx, 31) == kCameraRotateCaller)
            tiltCamera(rdram, getRegU32(ctx, 19), getRegU32(ctx, 18), getRegU32(ctx, 29));
        Hook<kCameraRotate>::original(rdram, ctx, runtime);
    }

    // Always in place: with the settings off every one of them only calls the game's own function.
    void apply(PS2Runtime &runtime)
    {
        Hook<kReadPads>::install(runtime, readPads);
        Hook<kHunterInput>::install(runtime, hunterInput);
        Hook<kStartMotion>::install(runtime, startMotion);
        Hook<kChatKey>::install(runtime, chatKey);
        Hook<kMapButton>::install(runtime, mapButton);
        Hook<kCameraInput>::install(runtime, cameraInput);
        Hook<kCameraFloor>::install(runtime, cameraFloor);
        Hook<kCameraRotate>::install(runtime, cameraRotate);
    }
}

PS2_REGISTER_GAME_OVERRIDE("Monster Hunter Dos: PSP-style controls", "SLPM_662.80", 0, 0, apply)
