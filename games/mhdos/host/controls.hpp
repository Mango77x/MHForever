#pragma once

// PSP-style controls and the analog camera (controls.cpp). The settings may change while the game runs, from any thread.

#include <atomic>

class PS2Runtime;

namespace mhf::mhdos {

struct ControlSettings {
    std::atomic<bool> psp_controls{false};
    std::atomic<bool> analog_camera{false}; // with psp_controls only: the right stick attacks otherwise
    std::atomic<int> turn_speed{100}, tilt_speed{100}; // percent
};

inline ControlSettings control_settings;

} // namespace mhf::mhdos
