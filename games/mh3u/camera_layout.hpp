#pragma once

// Where Monster Hunter 3 Ultimate keeps its camera and a ranged weapon's aim, for games/mh4u/analog_camera.hpp: the same in
// both cartridges.

#include "../mh4u/analog_camera.hpp"
#include "addresses.hpp"

namespace mhf::mh3u {

inline constexpr mh4u::CameraLayout kCameraLayout{
    kCartridge.player, 0x20, 0xed8, {0x1bd7, 0}, 0x00c3b9cc, 0x14, 0x846, 0xff, 2, 1, {0x26c, 0x274}, {0, 0}, 0x280, 0x284, 0x00c3ba80,
    0x00c3b978, 0x230, 0x235, 0x236, 569.0f, 192.5f, 384.0f, 400.0f, 2.0f};

} // namespace mhf::mh3u
