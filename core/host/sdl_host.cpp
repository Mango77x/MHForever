#include "host/sdl_host.hpp"

#include "host/keymap_sdl.hpp"
#include "host/padmap_sdl.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#if defined(_WIN32)
// On a PC with integrated graphics and a graphics card, the drivers of NVIDIA and AMD look for these in the program and give
// it the card. Without them it may get the integrated graphics, and a choice made in Windows' settings is lost when the
// program's folder changes, as with a new release. Here because every game's program has this file.
extern "C" {
__declspec(dllexport) extern const unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) extern const int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

namespace mhf::host {

struct SdlHost::Impl {
    SDL_Window *window{};
    SDL_Renderer *renderer{};
    SDL_Texture *texture{};
    SDL_AudioStream *audio{};
    std::vector<SDL_Gamepad *> gamepads;
    HostOptions options;
    int audio_rate{44100};
    std::vector<KeyEvent> keys;
    std::vector<MouseEvent> mouse;
    bool mouse_events = false;
    SDL_FingerID finger{}; // the finger standing for the mouse in the menu, while finger_down
    bool finger_down{};
    bool text_input{};
    bool initialized{};
    KeyScancodes bindings = resolve_keymap(KeyBindings{});
    PadMapping pad = resolve_padmap(PadBindings{});
    bool capture = false, capture_wheel = false;
    std::vector<CapturedInput> captured;
    bool trigger_down[2] = {false, false}; // left, right: a trigger counts as pressed once, past this much of its travel
    bool relative_mouse = false;
    struct ActionInput {
        SDL_Scancode key{SDL_SCANCODE_UNKNOWN}; // a key, or a mouse button as keymap_sdl.hpp numbers them
        PadSource pad;
        bool on_pad{};
        int wheel{}; // 1 up, -1 down
    };
    static ActionInput action_input(const std::string &name);
    std::vector<ActionInput> action_inputs;
    std::vector<bool> claimed; // by action input
    int wheel_up = 0, wheel_down = 0; // steps since the last take_action_inputs()
    double mouse_x = 0.0, mouse_y = 0.0; // the held mouse's motion, added up (set_relative_mouse)
};

namespace {
bool is_bound(const KeyScancodes &k, SDL_Scancode code) {
    const SDL_Scancode all[] = {k.south, k.east, k.west, k.north, k.left_shoulder, k.right_shoulder, k.start, k.select,
                                k.up, k.down, k.left, k.right, k.stick_up, k.stick_down, k.stick_left, k.stick_right};
    return std::find(std::begin(all), std::end(all), code) != std::end(all);
}
} // namespace

SdlHost::SdlHost() : impl_(std::make_unique<Impl>()) {}

SdlHost::~SdlHost() {
    for (auto *g : impl_->gamepads) SDL_CloseGamepad(g);
    if (impl_->audio) SDL_DestroyAudioStream(impl_->audio);
    if (impl_->texture) SDL_DestroyTexture(impl_->texture);
    if (impl_->renderer) SDL_DestroyRenderer(impl_->renderer);
    if (impl_->window) SDL_DestroyWindow(impl_->window);
    if (impl_->initialized) SDL_Quit();
}

bool SdlHost::create_renderer(unsigned long long flags) {
    const auto &options = impl_->options;
    if (impl_->window == nullptr) {
        if (!SDL_CreateWindowAndRenderer(options.title, options.width * options.scale, options.height * options.scale,
                                         static_cast<SDL_WindowFlags>(flags), &impl_->window, &impl_->renderer)) {
            std::fprintf(stderr, "[host] cannot create the window: %s\n", SDL_GetError());
            return false;
        }
    } else if (impl_->renderer == nullptr) {
        impl_->renderer = SDL_CreateRenderer(impl_->window, nullptr);
        if (impl_->renderer == nullptr) {
            std::fprintf(stderr, "[host] cannot create a renderer: %s\n", SDL_GetError());
            return false;
        }
    }
    SDL_SetRenderLogicalPresentation(impl_->renderer, options.width, options.height,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(impl_->renderer, 0); // pacing comes from the emulated vblank
    impl_->texture = SDL_CreateTexture(impl_->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                       options.width, options.height);
    SDL_SetTextureScaleMode(impl_->texture, SDL_SCALEMODE_NEAREST);
    return true;
}

bool SdlHost::create_window(const HostOptions &options) {
    impl_->options = options;
    // Debugging: MHF_WINDOW_HIDDEN=1 keeps the window hidden (unattended runs that dump what it shows).
    const bool hidden = options.hidden || std::getenv("MHF_WINDOW_HIDDEN") != nullptr;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | (hidden ? SDL_WINDOW_HIDDEN : 0);
#if defined(__ANDROID__)
    flags |= SDL_WINDOW_FULLSCREEN; // SDL puts the system bars back for a window that is not
#endif
    if (!options.opengl && !options.vulkan) return create_renderer(flags);
    if (options.vulkan) {
        flags |= SDL_WINDOW_VULKAN; // the renderer makes its own instance and surface (vulkan_window)
    } else {
        flags |= SDL_WINDOW_OPENGL;
#if defined(__APPLE__)
        // The drawing thread must be able to release its Cocoa context while the main thread joins it.
        SDL_SetHint(SDL_HINT_MAC_OPENGL_ASYNC_DISPATCH, "1");
#endif
#if defined(MHF_GLES)
        // OpenGL ES (Android): the renderer's shaders are rewritten for it as they are compiled.
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, options.es_minor);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, options.gl_major);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, options.gl_minor);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    }
    // Debugging: MHF_WINDOW_SIZE=<width>x<height> opens the window at that size (a wide window, say, to see the
    // widescreen setting without a wide screen).
    int width = options.width * options.scale, height = options.height * options.scale;
    if (const char *size = std::getenv("MHF_WINDOW_SIZE")) {
        int w = 0, h = 0;
        if (std::sscanf(size, "%dx%d", &w, &h) == 2 && w >= 160 && h >= 90 && w <= 16384 && h <= 16384) {
            width = w;
            height = h;
        }
    }
    // Larger than the display, it would open over all of it, as if it were in fullscreen.
    SDL_Rect area{};
    if (options.display_share > 0 && SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &area) && area.w > 0 && area.h > 0) {
        const float fits = std::min(options.display_share * static_cast<float>(area.w) / static_cast<float>(width),
                                    options.display_share * static_cast<float>(area.h) / static_cast<float>(height));
        if (fits < 1.0f) {
            width = static_cast<int>(static_cast<float>(width) * fits);
            height = static_cast<int>(static_cast<float>(height) * fits);
        }
    }
    impl_->window = SDL_CreateWindow(options.title, width, height, flags);
    if (impl_->window == nullptr) {
        std::fprintf(stderr, "[host] cannot create the window: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

bool SdlHost::reopen_window(const HostOptions &options) {
    if (!impl_->initialized) return open(options);
    if (impl_->texture) SDL_DestroyTexture(impl_->texture);
    if (impl_->renderer) SDL_DestroyRenderer(impl_->renderer);
    if (impl_->window) SDL_DestroyWindow(impl_->window);
    impl_->texture = nullptr;
    impl_->renderer = nullptr;
    impl_->window = nullptr;
    impl_->relative_mouse = false;
    impl_->text_input = false;
    return create_window(options);
}

bool SdlHost::open(const HostOptions &options) {
#if defined(__ANDROID__)
    // Back opens the game's menu (SDLK_AC_BACK, as Escape) instead of closing the activity.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
#endif
    // Touch screens: the first finger works the menu (poll), the same on every platform, instead of the mouse events
    // SDL may or may not make from it.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "[host] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
    impl_->initialized = true;
    if (!create_window(options)) return false;

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) std::fprintf(stderr, "[host] no audio: %s\n", SDL_GetError());
    if (options.audio) {
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, options.audio_rate};
        impl_->audio_rate = options.audio_rate;
        impl_->audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (impl_->audio != nullptr) {
            SDL_ResumeAudioStreamDevice(impl_->audio);
        } else {
            std::fprintf(stderr, "[host] no audio output: %s\n", SDL_GetError());
        }
    }
    int count = 0;
    if (SDL_JoystickID *ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) {
            if (SDL_Gamepad *g = SDL_OpenGamepad(ids[i])) impl_->gamepads.push_back(g);
        }
        SDL_free(ids);
    }
    return true;
}

std::vector<MouseEvent> SdlHost::take_mouse_events() {
    std::vector<MouseEvent> out;
    out.swap(impl_->mouse);
    return out;
}

void SdlHost::set_keymap(const KeyBindings &bindings) {
    std::vector<std::string> unknown;
    impl_->bindings = resolve_keymap(bindings, &unknown);
    for (const std::string &code : unknown) {
        std::fprintf(stderr, "[host] unknown key \"%s\": using the default for that button\n", code.c_str());
    }
}

void SdlHost::set_padmap(const PadBindings &bindings) {
    std::vector<std::string> unknown;
    impl_->pad = resolve_padmap(bindings, &unknown);
    for (const std::string &name : unknown) {
        std::fprintf(stderr, "[host] unknown controller input \"%s\": using the default for that button\n", name.c_str());
    }
}

std::string SdlHost::clipboard_text() const {
    char *text = SDL_GetClipboardText(); // never null; "" when there is no text
    std::string out = text != nullptr ? text : "";
    SDL_free(text);
    return out;
}

bool SdlHost::set_clipboard_text(const std::string &text) { return SDL_SetClipboardText(text.c_str()); }

bool SdlHost::controller_connected() { return SDL_HasGamepad(); }

void SdlHost::set_capture(bool on, bool wheel) {
    impl_->capture = on;
    impl_->capture_wheel = on && wheel;
    impl_->captured.clear();
}

std::vector<CapturedInput> SdlHost::take_captured() {
    std::vector<CapturedInput> out;
    out.swap(impl_->captured);
    return out;
}

void SdlHost::show_cursor(bool show) {
    if (show) SDL_ShowCursor();
    else SDL_HideCursor();
}

void SdlHost::set_relative_mouse(bool on) {
    if (impl_->relative_mouse == on || impl_->window == nullptr) return;
    impl_->relative_mouse = on;
    SDL_SetWindowRelativeMouseMode(impl_->window, on);
}

void SdlHost::mouse_motion(double &x, double &y) const {
    x = impl_->mouse_x;
    y = impl_->mouse_y;
}

void SdlHost::script_mouse_motion(double x, double y) {
    impl_->mouse_x = x;
    impl_->mouse_y = y;
}

void SdlHost::set_mouse_events(bool on) {
    impl_->mouse_events = on;
    impl_->mouse.clear();
}

bool SdlHost::poll() {
    SDL_Event e;
    bool keep_running = true;
    const auto push_mouse = [this](MouseEvent::Kind kind, float x, float y, int wheel) {
        if (!impl_->mouse_events || impl_->window == nullptr) return;
        int w = 0, h = 0;
        SDL_GetWindowSize(impl_->window, &w, &h);
        if (w <= 0 || h <= 0) return;
        if (impl_->mouse.size() > 256) impl_->mouse.erase(impl_->mouse.begin());
        impl_->mouse.push_back({kind, x / static_cast<float>(w), y / static_cast<float>(h), wheel});
    };
    const auto push_finger = [this](MouseEvent::Kind kind, float x, float y) { // x and y: fractions of the window
        if (!impl_->mouse_events || impl_->window == nullptr) return;
        if (impl_->mouse.size() > 256) impl_->mouse.erase(impl_->mouse.begin());
        impl_->mouse.push_back({kind, x, y, 0, true});
    };
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: keep_running = false; break;
        case SDL_EVENT_KEY_DOWN:
            if (impl_->capture && !e.key.repeat) {
                const std::string code = code_for_scancode(e.key.scancode);
                if (!code.empty()) impl_->captured.push_back({false, code});
            }
            if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT) != 0)) {
                toggle_fullscreen();
                break;
            }
            if ((e.key.scancode == SDL_SCANCODE_T || e.key.scancode == SDL_SCANCODE_Y) && !e.key.repeat && !impl_->text_input &&
                (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) == 0 && !is_bound(impl_->bindings, e.key.scancode)) {
                impl_->keys.push_back({e.key.scancode == SDL_SCANCODE_T ? KeyEvent::Kind::Chat : KeyEvent::Kind::Wishlist, {}});
            }
            switch (e.key.key) {
            case SDLK_RETURN:
            case SDLK_KP_ENTER: impl_->keys.push_back({KeyEvent::Kind::Enter, {}}); break;
            case SDLK_ESCAPE:
            case SDLK_AC_BACK: // Android's Back
                if (!e.key.repeat) impl_->keys.push_back({KeyEvent::Kind::Escape, {}});
                break;
            case SDLK_BACKSPACE: impl_->keys.push_back({KeyEvent::Kind::Backspace, {}}); break;
            case SDLK_LEFT: impl_->keys.push_back({KeyEvent::Kind::Left, {}}); break;
            case SDLK_RIGHT: impl_->keys.push_back({KeyEvent::Kind::Right, {}}); break;
            case SDLK_UP: impl_->keys.push_back({KeyEvent::Kind::Up, {}}); break;
            case SDLK_DOWN: impl_->keys.push_back({KeyEvent::Kind::Down, {}}); break;
            case SDLK_Q:
            case SDLK_PAGEUP: impl_->keys.push_back({KeyEvent::Kind::PrevTab, {}}); break;
            case SDLK_E:
            case SDLK_PAGEDOWN: impl_->keys.push_back({KeyEvent::Kind::NextTab, {}}); break;
            case SDLK_TAB:
                impl_->keys.push_back({(e.key.mod & SDL_KMOD_SHIFT) != 0 ? KeyEvent::Kind::PrevTab : KeyEvent::Kind::NextTab, {}});
                break;
            default: break;
            }
            if (impl_->keys.size() > 256) impl_->keys.erase(impl_->keys.begin());
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (impl_->relative_mouse) {
                impl_->mouse_x += e.motion.xrel;
                impl_->mouse_y += e.motion.yrel;
            }
            push_mouse(MouseEvent::Kind::Move, e.motion.x, e.motion.y, 0);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && impl_->capture) { // a mouse button binds like a key
                const std::string code = code_for_mouse_button(e.button.button);
                if (!code.empty()) impl_->captured.push_back({false, code});
            }
            if (e.button.button == SDL_BUTTON_LEFT) {
                push_mouse(e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? MouseEvent::Kind::Down : MouseEvent::Kind::Up, e.button.x, e.button.y, 0);
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (impl_->capture_wheel && e.wheel.y != 0.0f) impl_->captured.push_back({false, e.wheel.y > 0.0f ? "WheelUp" : "WheelDown"});
            if (e.wheel.y != 0.0f && !impl_->action_inputs.empty()) ++(e.wheel.y > 0.0f ? impl_->wheel_up : impl_->wheel_down);
            if (e.wheel.y != 0.0f) push_mouse(MouseEvent::Kind::Wheel, e.wheel.mouse_x, e.wheel.mouse_y, e.wheel.y > 0.0f ? 1 : -1);
            break;
        case SDL_EVENT_FINGER_DOWN:
            if (!impl_->finger_down) {
                impl_->finger_down = true;
                impl_->finger = e.tfinger.fingerID;
                push_finger(MouseEvent::Kind::Down, e.tfinger.x, e.tfinger.y);
            }
            break;
        case SDL_EVENT_FINGER_MOTION:
            if (impl_->finger_down && e.tfinger.fingerID == impl_->finger) push_finger(MouseEvent::Kind::Move, e.tfinger.x, e.tfinger.y);
            break;
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            if (impl_->finger_down && e.tfinger.fingerID == impl_->finger) {
                impl_->finger_down = false;
                push_finger(MouseEvent::Kind::Up, e.tfinger.x, e.tfinger.y);
            }
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (impl_->text_input && e.text.text != nullptr) impl_->keys.push_back({KeyEvent::Kind::Text, e.text.text});
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (impl_->capture) {
                const std::string name = name_for_button(static_cast<SDL_GamepadButton>(e.gbutton.button));
                if (!name.empty() && name != "guide") impl_->captured.push_back({true, name});
            }
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
                const bool right = e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
                const bool down = e.gaxis.value > 16000;
                if (down && !impl_->trigger_down[right ? 1 : 0] && impl_->capture) {
                    impl_->captured.push_back({true, right ? "right_trigger" : "left_trigger"});
                }
                impl_->trigger_down[right ? 1 : 0] = down;
            }
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (SDL_Gamepad *g = SDL_OpenGamepad(e.gdevice.which)) impl_->gamepads.push_back(g);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            for (auto it = impl_->gamepads.begin(); it != impl_->gamepads.end(); ++it) {
                if (SDL_GetGamepadID(*it) == e.gdevice.which) {
                    SDL_CloseGamepad(*it);
                    impl_->gamepads.erase(it);
                    break;
                }
            }
            break;
        default: break;
        }
    }
    return keep_running;
}

void SdlHost::present(const std::uint32_t *pixels, int width, int height, int stride) {
    if (impl_->renderer == nullptr && (impl_->window == nullptr || !create_renderer(0))) return;
    SDL_Rect area{0, 0, std::min(width, impl_->options.width), std::min(height, impl_->options.height)};
    SDL_UpdateTexture(impl_->texture, &area, pixels, stride * 4);
    SDL_SetRenderDrawColor(impl_->renderer, 0, 0, 0, 255);
    SDL_RenderClear(impl_->renderer);
    SDL_RenderTexture(impl_->renderer, impl_->texture, nullptr, nullptr);
    SDL_RenderPresent(impl_->renderer);
}

std::vector<KeyEvent> SdlHost::take_key_events() {
    std::vector<KeyEvent> out;
    out.swap(impl_->keys);
    return out;
}

void SdlHost::set_text_input(bool on) {
    if (impl_->window == nullptr || on == impl_->text_input) return;
    impl_->text_input = on;
    if (on) SDL_StartTextInput(impl_->window);
    else SDL_StopTextInput(impl_->window);
}

void *SdlHost::window_handle() const { return impl_->window; }

bool SdlHost::vulkan_window(VulkanWindow &window) const {
    if (impl_->window == nullptr || (SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_VULKAN) == 0) return false;
    window.get_instance_proc_addr = reinterpret_cast<void *>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (window.get_instance_proc_addr == nullptr) {
        std::fprintf(stderr, "[host] no Vulkan loader: %s\n", SDL_GetError());
        return false;
    }
    Uint32 count = 0;
    const char *const *names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (names == nullptr) {
        std::fprintf(stderr, "[host] no Vulkan surface extensions: %s\n", SDL_GetError());
        return false;
    }
    window.instance_extensions.assign(names, names + count);
    SDL_Window *sdl_window = impl_->window;
    window.create_surface = [sdl_window](void *instance, void *surface) {
        if (SDL_Vulkan_CreateSurface(sdl_window, static_cast<VkInstance>(instance), nullptr,
                                     static_cast<VkSurfaceKHR *>(surface))) {
            return true;
        }
        std::fprintf(stderr, "[host] no Vulkan surface: %s\n", SDL_GetError());
        return false;
    };
    return true;
}

void SdlHost::toggle_fullscreen() {
    if (impl_->window == nullptr) return;
    const bool full = (SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(impl_->window, !full);
}

void SdlHost::raise() {
    if (impl_->window != nullptr) SDL_RaiseWindow(impl_->window);
}

SdlHost::WindowRect SdlHost::window_rect() const {
    WindowRect r;
    if (impl_->window == nullptr) return r;
    SDL_GetWindowPosition(impl_->window, &r.x, &r.y);
    SDL_GetWindowSize(impl_->window, &r.width, &r.height);
    r.fullscreen = (SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_FULLSCREEN) != 0;
    return r;
}

void SdlHost::window_pixel_size(int &width, int &height) const {
    width = height = 0;
    if (impl_->window != nullptr) SDL_GetWindowSizeInPixels(impl_->window, &width, &height);
}

bool SdlHost::key_held(int scancode) const {
    if (impl_->text_input) return false; // while text is being typed, letters are text, not buttons
    const auto code = static_cast<SDL_Scancode>(scancode);
    // A mouse button counts while the mouse is over the window (or held by it).
    if (const int button = mouse_button_of(code)) {
        return impl_->window != nullptr && SDL_GetMouseFocus() == impl_->window &&
               (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_MASK(button)) != 0;
    }
    return SDL_GetKeyboardState(nullptr)[code];
}

SdlHost::Impl::ActionInput SdlHost::Impl::action_input(const std::string &name) {
    ActionInput in;
    if (name == "WheelUp" || name == "WheelDown") in.wheel = name == "WheelUp" ? 1 : -1;
    else if (name.starts_with("pad.")) in.on_pad = pad_source(std::string_view(name).substr(4), in.pad);
    else in.key = scancode_for_code(name);
    return in;
}

void SdlHost::set_action_inputs(const std::vector<std::string> &names) {
    impl_->action_inputs.clear();
    impl_->claimed.assign(names.size(), false);
    impl_->wheel_up = impl_->wheel_down = 0;
    for (const std::string &name : names) impl_->action_inputs.push_back(Impl::action_input(name));
}

bool SdlHost::holds(const std::string &name) const {
    const Impl::ActionInput in = Impl::action_input(name);
    if (in.on_pad) return std::ranges::any_of(impl_->gamepads, [&](SDL_Gamepad *g) { return pad_pressed(g, in.pad); });
    return in.key != SDL_SCANCODE_UNKNOWN && key_held(in.key);
}

std::vector<int> SdlHost::take_action_inputs() {
    std::vector<int> held;
    held.reserve(impl_->action_inputs.size());
    for (const Impl::ActionInput &in : impl_->action_inputs) {
        if (in.wheel != 0) held.push_back(in.wheel > 0 ? impl_->wheel_up : impl_->wheel_down);
        else if (in.on_pad) held.push_back(std::ranges::any_of(impl_->gamepads, [&](SDL_Gamepad *g) { return pad_pressed(g, in.pad); }));
        else held.push_back(in.key != SDL_SCANCODE_UNKNOWN && key_held(in.key));
    }
    impl_->wheel_up = impl_->wheel_down = 0;
    return held;
}

void SdlHost::claim_action_inputs(std::vector<bool> claimed) { impl_->claimed = std::move(claimed); }

GamepadState SdlHost::input() const {
    GamepadState s;
    const KeyScancodes &k = impl_->bindings; // the player's bindings (docs/07-launcher-ux.md section 5)
    const auto taken = [&](auto &&same) { // it belongs to an action (host/actions.hpp)
        for (std::size_t i = 0; i < impl_->action_inputs.size() && i < impl_->claimed.size(); ++i) {
            if (impl_->claimed[i] && same(impl_->action_inputs[i])) return true;
        }
        return false;
    };
    const auto held = [&](SDL_Scancode code) {
        return key_held(code) && !taken([&](const Impl::ActionInput &in) { return in.key == code; });
    };
    const auto pad_held = [&](SDL_Gamepad *g, const PadSources &sources) {
        for (int i = 0; i < sources.count; ++i) {
            const PadSource &source = sources.list[static_cast<std::size_t>(i)];
            if (pad_pressed(g, source) && !taken([&](const Impl::ActionInput &in) { return in.on_pad && in.pad == source; })) return true;
        }
        return false;
    };
    s.south = held(k.south);
    s.east = held(k.east);
    s.west = held(k.west);
    s.north = held(k.north);
    s.left_shoulder = held(k.left_shoulder);
    s.right_shoulder = held(k.right_shoulder);
    s.start = held(k.start);
    s.select = held(k.select);
    s.up = held(k.up);
    s.down = held(k.down);
    s.left = held(k.left);
    s.right = held(k.right);
    s.left_x = (held(k.stick_right) ? 1.0f : 0.0f) - (held(k.stick_left) ? 1.0f : 0.0f);
    s.left_y = (held(k.stick_down) ? 1.0f : 0.0f) - (held(k.stick_up) ? 1.0f : 0.0f);
    for (auto *g : impl_->gamepads) {
        const PadMapping &p = impl_->pad; // the player's bindings, in the order of kPadActions
        s.south |= pad_held(g, p.buttons[0]);
        s.east |= pad_held(g, p.buttons[1]);
        s.west |= pad_held(g, p.buttons[2]);
        s.north |= pad_held(g, p.buttons[3]);
        s.left_shoulder |= pad_held(g, p.buttons[4]);
        s.right_shoulder |= pad_held(g, p.buttons[5]);
        s.start |= pad_held(g, p.buttons[6]);
        s.select |= pad_held(g, p.buttons[7]);
        s.guide |= SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_GUIDE);
        s.up |= pad_held(g, p.buttons[8]);
        s.down |= pad_held(g, p.buttons[9]);
        s.left |= pad_held(g, p.buttons[10]);
        s.right |= pad_held(g, p.buttons[11]);
        auto axis = [g](SDL_GamepadAxis a) { return static_cast<float>(SDL_GetGamepadAxis(g, a)) / 32767.0f; };
        if (p.stick_x != SDL_GAMEPAD_AXIS_INVALID) {
            const float lx = axis(p.stick_x), ly = axis(p.stick_y);
            if (std::fabs(lx) > std::fabs(s.left_x)) s.left_x = lx;
            if (std::fabs(ly) > std::fabs(s.left_y)) s.left_y = ly;
        }
        const float rx = axis(SDL_GAMEPAD_AXIS_RIGHTX), ry = axis(SDL_GAMEPAD_AXIS_RIGHTY);
        if (std::fabs(rx) > std::fabs(s.right_x)) s.right_x = rx;
        if (std::fabs(ry) > std::fabs(s.right_y)) s.right_y = ry;
    }
    return s;
}

GamepadState SdlHost::controllers() const {
    GamepadState s;
    for (auto *g : impl_->gamepads) {
        const auto button = [g](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); };
        s.south |= button(SDL_GAMEPAD_BUTTON_SOUTH);
        s.east |= button(SDL_GAMEPAD_BUTTON_EAST);
        s.west |= button(SDL_GAMEPAD_BUTTON_WEST);
        s.north |= button(SDL_GAMEPAD_BUTTON_NORTH);
        s.left_shoulder |= button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        s.right_shoulder |= button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        s.start |= button(SDL_GAMEPAD_BUTTON_START);
        s.select |= button(SDL_GAMEPAD_BUTTON_BACK);
        s.guide |= button(SDL_GAMEPAD_BUTTON_GUIDE);
        s.up |= button(SDL_GAMEPAD_BUTTON_DPAD_UP);
        s.down |= button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        s.left |= button(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        s.right |= button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        const auto axis = [g](SDL_GamepadAxis a) { return static_cast<float>(SDL_GetGamepadAxis(g, a)) / 32767.0f; };
        const float x = axis(SDL_GAMEPAD_AXIS_LEFTX), y = axis(SDL_GAMEPAD_AXIS_LEFTY);
        if (std::fabs(x) > std::fabs(s.left_x)) s.left_x = x;
        if (std::fabs(y) > std::fabs(s.left_y)) s.left_y = y;
    }
    return s;
}

void SdlHost::queue_audio(const std::int16_t *stereo, std::size_t frames) {
    if (impl_->audio == nullptr) return;
    // Keep at most ~200 ms queued; beyond that the emulation is ahead of the device and old audio would only add lag.
    if (queued_audio_frames() > static_cast<std::size_t>(impl_->audio_rate / 5)) return;
    SDL_PutAudioStreamData(impl_->audio, stereo, static_cast<int>(frames * 4));
}

void SdlHost::set_audio_speed(float speed) {
    if (impl_->audio != nullptr) SDL_SetAudioStreamFrequencyRatio(impl_->audio, speed);
}

std::size_t SdlHost::queued_audio_frames() const {
    if (impl_->audio == nullptr) return 0;
    const int bytes = SDL_GetAudioStreamQueued(impl_->audio);
    return bytes > 0 ? static_cast<std::size_t>(bytes) / 4u : 0u;
}

} // namespace mhf::host
