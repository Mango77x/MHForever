#pragma once

// PSP-style controls and the analog camera (controls.cpp). The settings may change while the game runs, from any thread.

#include <atomic>
#include <cstdint>

class PS2Runtime;

namespace mhf::mhdos {

struct ControlSettings {
    std::atomic<bool> psp_controls{false};
    std::atomic<bool> analog_camera{false}; // with psp_controls only: the right stick attacks otherwise
    std::atomic<int> turn_speed{100}, tilt_speed{100}, aim_speed{100}; // percent
    std::atomic<bool> mouse{false}; // the mouse turns the camera and moves the aim, with or without the two above
    std::atomic<int> mouse_speed{100};
    std::atomic<double> mouse_x{0}, mouse_y{0}; // its motion, added up (ps2::Game::mouse_moved)
    // The advanced controls' buttons for the hunter alone, whatever the settings above say (ps2::Game::hunter_buttons):
    // the controller's bits (PSPadBackend), where the D-pad stands for the right stick.
    std::atomic<std::uint16_t> hunter_buttons{0};
};

inline ControlSettings control_settings;

} // namespace mhf::mhdos
