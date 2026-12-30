#pragma once

// What the host (window, input, audio) exchanges with the PSP runtime.

#include "mhf/psp/runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace mhf::psp {

namespace gpu {
class Backend;
} // namespace gpu

// Framebuffer the guest asked the display to scan out (sceDisplaySetFrameBuf).
struct DisplayState {
    std::uint32_t framebuffer{};   // guest address, 0 = display off
    std::uint32_t stride{512};     // pixels per line
    std::uint32_t pixel_format{3}; // 0 = 565, 1 = 5551, 2 = 4444, 3 = 8888
    std::uint64_t frames{};        // number of SetFrameBuf calls
};

// PSP button bits (sceCtrl).
namespace buttons {
inline constexpr std::uint32_t kSelect = 0x000001u;
inline constexpr std::uint32_t kStart = 0x000008u;
inline constexpr std::uint32_t kUp = 0x000010u;
inline constexpr std::uint32_t kRight = 0x000020u;
inline constexpr std::uint32_t kDown = 0x000040u;
inline constexpr std::uint32_t kLeft = 0x000080u;
inline constexpr std::uint32_t kLTrigger = 0x000100u;
inline constexpr std::uint32_t kRTrigger = 0x000200u;
inline constexpr std::uint32_t kTriangle = 0x001000u;
inline constexpr std::uint32_t kCircle = 0x002000u;
inline constexpr std::uint32_t kCross = 0x004000u;
inline constexpr std::uint32_t kSquare = 0x008000u;
inline constexpr std::uint32_t kHome = 0x010000u;
} // namespace buttons

struct ControllerState {
    std::uint32_t buttons{};
    // Of the d-pad directions in `buttons`, the ones held on the d-pad itself; the others come from the host's right
    // stick, which presses the d-pad too (host hooks that read the stick can tell them apart).
    std::uint32_t dpad_buttons{};
    std::uint8_t lx{128};
    std::uint8_t ly{128};
    // The host's right stick, which the PSP does not have (only host hooks read it, and a game with
    // RuntimeOptions::second_stick): -1 full left or up, 0 centred, 1 full right or down.
    float right_stick_x{};
    float right_stick_y{};
    // The host's mouse, while it is held for mouse look: its motion added up (pointer units, right and down positive).
    // Host hooks take the difference between two reads.
    double mouse_x{};
    double mouse_y{};
};

[[nodiscard]] const DisplayState &display_state(Runtime &rt);
void set_controller_state(Runtime &rt, const ControllerState &state);
[[nodiscard]] const ControllerState &controller_state(Runtime &rt);
// Whether the host's right stick presses the d-pad for the game, as it does unless told otherwise. A host hook that moves
// something with the stick itself turns it off meanwhile; a game with a second stick of its own then finds it centred.
void set_stick_presses_dpad(Runtime &rt, bool on);

// Mixes up to `frames` stereo frames of what the game has output on its audio channels into `out` (interleaved
// 16-bit, 44.1 kHz) and returns `frames`. Channels are jitter-buffered (see hle_media.cpp).
std::size_t mix_audio(Runtime &rt, std::int16_t *out, std::size_t frames);

// Hardware rendering: the factory runs once on the GE thread (where the backend then lives) before the first display
// list. Returning nullptr keeps the software renderer. While a backend is active it also presents the displayed
// framebuffer (sceDisplaySetFrameBuf). Returns whether a backend is currently active.
void set_gpu_backend_factory(Runtime &rt, std::function<std::unique_ptr<gpu::Backend>()> factory);
[[nodiscard]] bool gpu_backend_active(Runtime &rt);
// Stops display-list processing and destroys the backend (before its window goes away).
void stop_gpu_backend(Runtime &rt);
// Wakes the drawing thread if it is asleep waiting for work: call it after changing something the backend looks at when
// it decides when to wake up (the in-game menu asking for a continuous redraw).
void wake_gpu_backend(Runtime &rt);

// Duration of one PSP video frame (59.94 Hz) in microseconds.
inline constexpr std::uint64_t kVblankPeriodUs = 16683u;

} // namespace mhf::psp
