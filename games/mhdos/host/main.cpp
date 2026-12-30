// Monster Hunter 2 (Dos) on the PlayStation 2 platform (docs/22-mhdos.md): the game's name, its settings and what the
// runtime has to know about it. Its fixes are in overrides.cpp, its controls in controls.cpp
// and its wide view in widescreen.cpp; the recompiled code is
// made on the developer's machine and never committed.

#include "action_state.hpp"
#include "controls.hpp"
#include "player.hpp"
#include "widescreen.hpp"

#include "ps2_runtime.h"
#include "runtime/ps2_changed_code.h"

#include <utility>

Ps2Code ps2GameCode(); // with the recompiled code

int main(int argc, char** argv) {
    using mhf::mhdos::control_settings;
    mhf::ps2::Game game;
    game.name = "Monster Hunter Dos";
    game.options = {
        {"pspControls", "psp-controls", "PSP controls", "Attack with Triangle and Circle. The right stick turns the camera.",
         false, 0, 0, 1, 1, "", [](int v) { control_settings.psp_controls = v != 0; }},
        {"analogCamera", "analog-camera", "Analog camera",
         "The right stick moves the camera and the aim of ranged weapons in proportion to how far it is pushed.",
         false, 0, 0, 1, 1, "pspControls", [](int v) { control_settings.analog_camera = v != 0; }},
        {"analogCameraTurnSpeed", "analog-camera-turn-speed", "Camera turn speed", "100% matches the D-pad.",
         true, 100, 50, 200, 10, "analogCamera", [](int v) { control_settings.turn_speed = v; }},
        {"analogCameraTiltSpeed", "analog-camera-tilt-speed", "Camera tilt speed", "Tilt speed at full stick deflection.",
         true, 100, 50, 200, 10, "analogCamera", [](int v) { control_settings.tilt_speed = v; }},
        {"analogAimSpeed", "analog-aim-speed", "Aim speed", "Aiming speed at full stick deflection. 100% matches the D-pad.",
         true, 100, 20, 200, 10, "analogCamera", [](int v) { control_settings.aim_speed = v; }},
#if !defined(__ANDROID__) // a drag on the screen is the right stick there
        {"mouseCamera", "mouse-camera", "Mouse camera",
         "The mouse controls the camera and the aim of ranged weapons. Press Esc to release the mouse.",
         false, 0, 0, 1, 1, "", [](int v) { control_settings.mouse = v != 0; }},
        {"mouseCameraSpeed", "mouse-camera-speed", "Mouse sensitivity", "Camera sensitivity to mouse movement.",
         true, 100, 25, 300, 25, "mouseCamera", [](int v) { control_settings.mouse_speed = v; }},
#endif
    };
    game.widen = mhf::mhdos::set_wide;
    game.actions = "mhdos";
    game.action_state = mhf::mhdos::action_state;
    game.hunter_buttons = [](std::uint16_t held) { control_settings.hunter_buttons = held; };
    game.wants_mouse = [] { return control_settings.mouse.load(); };
    game.mouse_moved = [](double x, double y) {
        control_settings.mouse_x = x;
        control_settings.mouse_y = y;
    };
    game.code = ps2GameCode();
    game.prepare = [](PS2Runtime& runtime) {
        runtime.setSkippedIopModules({"usbd", "usbkb.irx"}); // the USB keyboard's drivers wait for hardware that is not there
        runtime.setMoviesSkipped(true);
    };
    return mhf::ps2::play(argc, argv, std::move(game));
}
