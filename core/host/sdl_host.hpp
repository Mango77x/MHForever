#pragma once

// Desktop host built on SDL3: one window that shows the emulated screen, keyboard and gamepad input (any controller
// SDL knows, which includes everything Steam Input exposes), and a stereo audio stream (docs/07-launcher-ux.md).
// Console-independent: platforms map GamepadState to their own buttons.

#include "host/keymap.hpp"
#include "host/padmap.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mhf::host {

struct GamepadState {
    bool south{}, east{}, west{}, north{};      // face buttons (A/B/X/Y on Xbox layout: south = A)
    bool left_shoulder{}, right_shoulder{};
    bool start{}, select{}, guide{};
    bool up{}, down{}, left{}, right{};
    float left_x{}, left_y{};                   // -1..1
    float right_x{}, right_y{};
};

// Keyboard input for text and menus (dialogs drawn by the platform), in the order it happened.
struct KeyEvent {
    enum class Kind { Text, Enter, Escape, Backspace, Left, Right, Up, Down, PrevTab, NextTab, Chat, Wishlist } kind = Kind::Text;
    std::string text; // Kind::Text: UTF-8
    // Kind::Chat and Kind::Wishlist: the T and Y keys (by their place), while no text is typed and the player bound it to no button (its advanced
    // controls are up to the frontend).
};

// The mouse over the window's drawing area, for menus drawn by the game. Positions are fractions of the window (0..1).
struct MouseEvent {
    enum class Kind { Move, Down, Up, Wheel } kind = Kind::Move;
    float x{}, y{};
    int wheel{}; // Wheel: +1 up, -1 down
    bool touch{}; // from a finger on a touch screen (it taps when lifted and drags to scroll)
};

// A key or controller button pressed while the host is capturing input to rebind it (set_capture): a UI Events code
// ("KeyK", "ArrowLeft") for the keyboard, a gamepad name ("south", "left_trigger") for a controller.
struct CapturedInput {
    bool pad{};
    std::string name;
};

struct HostOptions {
    const char *title = "MH-Forever";
    int width = 480;   // emulated screen size
    int height = 272;
    int scale = 2;     // initial window scale
    float display_share = 0; // above 0, the window never opens larger than this share of the display's free area
    bool hidden = false; // no visible window (tests, servers)
    int audio_rate = 44100;
    bool opengl = false; // window for an OpenGL core context (the caller draws); no 2D renderer until needed
    int gl_major = 3, gl_minor = 3; // its version; with OpenGL ES (Android) it is 3.`es_minor`
    int es_minor = 0;
    bool audio = true; // off: the caller plays its sound itself
    bool vulkan = false; // window for a Vulkan surface (the caller draws, see SdlHost::vulkan_window)
};

// What a Vulkan renderer needs from the window. Vulkan's own types are left out, so the host does not need Vulkan's
// headers and nothing links against a Vulkan library: SDL loads it when the window is made.
struct VulkanWindow {
    void *get_instance_proc_addr = nullptr;       // PFN_vkGetInstanceProcAddr
    std::vector<std::string> instance_extensions; // what the instance needs for create_surface
    // Makes the window's surface: `instance` is a VkInstance, `surface` points to the VkSurfaceKHR to set.
    std::function<bool(void *instance, void *surface)> create_surface;
};

class SdlHost {
public:
    SdlHost();
    ~SdlHost();
    SdlHost(const SdlHost &) = delete;
    SdlHost &operator=(const SdlHost &) = delete;

    // Opens the window and audio. Returns false (and logs why) when SDL cannot start.
    bool open(const HostOptions &options);
    // Makes the window again for other options (a renderer that could not start on it: Vulkan falls back to OpenGL).
    // Returns false (and logs why) when it cannot; the window is then gone.
    bool reopen_window(const HostOptions &options);

    // Which physical key, and which button of a controller, stands for which button of the emulated pad. The defaults are
    // KeyBindings{} and PadBindings{}; the launcher passes the player's choices, see docs/07-launcher-ux.md section 5.
    void set_keymap(const KeyBindings &bindings);
    void set_padmap(const PadBindings &bindings);

    // Processes pending events. Returns false once the user asked to close the window.
    bool poll();

    // Shows one frame. `pixels` holds width*height ABGR8888 values (R in the low byte), `stride` pixels per row.
    void present(const std::uint32_t *pixels, int width, int height, int stride);

    [[nodiscard]] GamepadState input() const;
    // The controllers alone, by their own buttons: what a menu of ours reads. In input() the keys count too, as the
    // buttons they stand for in the game, and the menu takes the keyboard by itself.
    [[nodiscard]] GamepadState controllers() const;
    [[nodiscard]] static bool controller_connected();

    // Advanced controls (host/actions.hpp): the inputs to answer for, by name; an unknown one never counts as held.
    void set_action_inputs(const std::vector<std::string> &names);
    // Whether each of them is held, in their order; for the wheel, the steps it turned since the last call.
    [[nodiscard]] std::vector<int> take_action_inputs();
    // Those that belong to an action now, in the same order: input() leaves them out until this changes.
    void claim_action_inputs(std::vector<bool> claimed);

    // Key events since the last call (collected by poll()).
    [[nodiscard]] std::vector<KeyEvent> take_key_events();
    // Mouse events since the last call, collected by poll() only while set_mouse_events(true) (left button and wheel).
    [[nodiscard]] std::vector<MouseEvent> take_mouse_events();
    void set_mouse_events(bool on);
    // While on, every new key press and controller button press is also reported by take_captured(), by name, whatever the
    // bindings are: the in-game menu uses it to learn the button a player wants to assign.
    void set_capture(bool on, bool wheel = false); // `wheel`: its steps too ("WheelUp", "WheelDown")
    // Whether one input is held now, by its name in actions.hpp ("KeyE", "Mouse1", "pad.south").
    [[nodiscard]] bool holds(const std::string &input) const;
    [[nodiscard]] std::vector<CapturedInput> take_captured();
    // The system clipboard's text ("" when it holds none), and putting text there.
    [[nodiscard]] std::string clipboard_text() const;
    bool set_clipboard_text(const std::string &text);
    // Shows or hides the mouse cursor over the window.
    void show_cursor(bool show);
    // Mouse look: while on (and the window has the focus), the mouse is held in the window with its pointer hidden, and
    // its motion adds up into mouse_motion(). The system lets it go when the window loses the focus and takes it again
    // when it comes back.
    void set_relative_mouse(bool on);
    // The mouse's motion while held, added up since the window opened (pointer units; right and down positive).
    void mouse_motion(double &x, double &y) const;
    // Debugging (MHF_INPUT_SCRIPT): says how far it has moved instead.
    void script_mouse_motion(double x, double y);
    // Text entry (IME, typed characters). While it is on, the keyboard no longer acts as a gamepad.
    void set_text_input(bool on);

    // The SDL_Window (for OpenGL contexts); nullptr before open().
    [[nodiscard]] void *window_handle() const;
    // After open() with HostOptions::vulkan: how a Vulkan renderer reaches the window. False (and logged) when there is
    // no Vulkan loader.
    bool vulkan_window(VulkanWindow &window) const;
    // Toggles borderless fullscreen.
    void toggle_fullscreen();
    // Where the window's drawing area is on the desktop (screen pixels) and whether it is fullscreen.
    struct WindowRect {
        int x{}, y{}, width{}, height{};
        bool fullscreen{};
    };
    [[nodiscard]] WindowRect window_rect() const;
    // The window's drawing area in pixels (more than window_rect() on a high-DPI display).
    void window_pixel_size(int &width, int &height) const;
    // Brings the window to the front and gives it the keyboard focus.
    void raise();

    // Queues interleaved stereo 16-bit samples for playback. Drops audio rather than growing the queue unbounded.
    void queue_audio(const std::int16_t *stereo, std::size_t frames);
    [[nodiscard]] std::size_t queued_audio_frames() const;
    // Plays what is queued a little faster or slower (1 is as it came), so that a queue can be held at a size.
    void set_audio_speed(float speed);

    struct Impl;

private:
    bool create_window(const HostOptions &options);
    [[nodiscard]] bool key_held(int scancode) const; // an SDL scancode, or a mouse button (keymap_sdl.hpp)
    bool create_renderer(unsigned long long window_flags);
    std::unique_ptr<Impl> impl_;
};

} // namespace mhf::host
