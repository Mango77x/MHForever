#include "play_host.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <mutex>
#include <stdexcept>

#include "../../../games/mh3u_wiiu/action_state.hpp"
#include "guest.hpp"
#include "host/action_player.hpp"
#include "host/cores.hpp"
#include "host/game_actions.hpp"
#include "host/sdl_host.hpp"

namespace mhf::wiiu {
PlayOptions play;

namespace {
// The game's name in the menu; the window's title has it too.
constexpr const char* kGame = "Monster Hunter 3 Ultimate";
constexpr const char* kGameId = "mh3u_wiiu";  // its actions (core/host/game_actions.cpp)

#if defined(__ANDROID__)
constexpr const char* kCardKeys = "Enter: OK. Back: Cancel.";
#else
constexpr const char* kCardKeys = "Enter: OK. Esc: Cancel.";
#endif

host::SdlHost* window = nullptr;
PlayMenu* menu = nullptr;
host::ActionPlayer actions;
host::ActionOutput acted;  // what the actions press now
bool settings_changed = false, let_go_first = false, card = false;
std::string card_shown;
std::vector<host::KeyEvent> ordered;
uint64_t moved = 0;  // the mouse, which goes out of sight when it lies still
struct Finger {
    bool down = false;
    float x = 0, y = 0;  // fractions of the window
} finger;
// The mouse is the right stick with its right button held, or while the hunter has an action on one of its two buttons.
struct Look {
    bool on = false;
    double x = 0, y = 0;
    float stick[2]{};
} look;

// Where a point of the window, in fractions of it, is on the GamePad's screen: false when it is not there, unless
// `anyway`, which gives the nearest place of it.
std::atomic<int> window_width = 0, window_height = 0;
bool on_pad(float fx, float fy, float touch[2], bool anyway = false) {
    Place places[2];
    const int w = window_width, h = window_height;
    const bool under = screen_places(w, h, places) == 1;  // the television's picture lies over it
    const float x = fx * static_cast<float>(w), y = fy * static_cast<float>(h);
    const auto inside = [&](const Place& at) {
        return at.w && x >= static_cast<float>(at.x) && x < static_cast<float>(at.x + at.w) && y >= static_cast<float>(at.y) && y < static_cast<float>(at.y + at.h);
    };
    const Place& on = places[1];
    if (!on.w || (!anyway && (!inside(on) || (under && inside(places[0]))))) return false;
    touch[0] = std::clamp((x - static_cast<float>(on.x)) / static_cast<float>(on.w), 0.0f, 0.999f) * 1280;
    touch[1] = std::clamp((y - static_cast<float>(on.y)) / static_cast<float>(on.h), 0.0f, 0.999f) * 720;
    return true;
}

#if defined(__ANDROID__)
// What the app's touch controls ask the game and tell it (platforms/android/touch_pad.cpp), on their own thread.
std::atomic<bool> menu_open = false, touch_edit = false;
std::mutex touch_mutex;  // what follows
struct {
    bool down = false;
    uint64_t until = 0;  // a quick tap is seen all the same
    float at[2]{};
} tapped;
#endif

void apply(const PlaySettings& s) {
    layout = s.layout, corner_size = s.corner_size, hud_size = s.hud_size, volume = s.volume;
    own_rate = s.native_rate, shown_rate = s.native_rate ? 60 : s.fps;
#if !defined(__ANDROID__)  // always the whole screen there
    if (s.fullscreen != window->window_rect().fullscreen) window->toggle_fullscreen();
#endif
}

void show_menu() {
    int w = 0, h = 0, width = 0, height = 0;
    window->window_pixel_size(w, h);
    std::vector<uint32_t> pixels;
    float place[4]{};
    if (menu->picture(w, h, pixels, width, height, place)) gl_overlay(std::move(pixels), width, height, place, 0.55f);
    gl_show_again(w, h);
}

// The card with what is typed, for as long as the game has the console's keyboard open.
void show_card() {
    std::string text;
    const bool wanted = keyboard_text(text);
    if (wanted != card) {
        card = wanted, card_shown.clear(), window->set_text_input(wanted);
        if (!wanted) gl_overlay({}, 0, 0, nullptr, 0), let_go_first = true;
    }
    if (!wanted) return;
    int w = 0, h = 0, width = 0, height = 0;
    window->window_pixel_size(w, h);
    const std::string now = text + "\n" + std::to_string(w) + "x" + std::to_string(h);
    if (now == card_shown) return;
    card_shown = now;
    std::vector<uint32_t> pixels;
    float place[4]{};
    if (menu->notice(text + "_", kCardKeys, w, h, pixels, width, height, place)) gl_overlay(std::move(pixels), width, height, place, 0.35f);
}

void type(const std::vector<host::KeyEvent>& keys) {
    using K = host::KeyEvent::Kind;
    for (const auto& k : keys) {
        if (k.kind == K::Text) typed(k.text.c_str());
        else if (k.kind == K::Backspace) typing(Typing::Back);
        else if (k.kind == K::Enter) typing(Typing::Accept);
        else if (k.kind == K::Escape) typing(Typing::Cancel);
    }
    static bool held = true;
    const auto p = options.hidden ? host::GamepadState{} : window->controllers();
    if (!held && p.east) typing(Typing::Accept);
    if (!held && p.south) typing(Typing::Cancel);
    held = p.east || p.south;
}

// The advanced controls, by the console's own clock: a press has to last so many of its pictures.
void act(bool blocked) { acted = actions.update(*window, static_cast<uint64_t>(static_cast<double>(system_ticks()) * 1e6 / static_cast<double>(kTicksPerSecond)), false, blocked); }
bool taken(const char* input) { return actions.mapper().uses(input, actions.state()); }

// The mouse over the window: a finger on the GamePad's picture, and the pointer.
void take_mouse() {
    using K = host::MouseEvent::Kind;
    for (const auto& e : window->take_mouse_events()) {
        if (e.kind == K::Down) finger.down = !look.on;
        if (e.kind == K::Up) finger.down = false;
        if (e.kind != K::Wheel) finger.x = e.x, finger.y = e.y;
        if (e.kind != K::Wheel && !look.on) moved = SDL_GetTicks(), window->show_cursor(true);
    }
    if (moved && SDL_GetTicks() > moved + 2500) moved = 0, window->show_cursor(false);
    const bool hunting = !card && (actions.state().now & host::when::kMenu) == 0 && (taken("Mouse1") || taken("Mouse2"));
    const bool turn = !options.hidden && ((hunting && SDL_GetKeyboardFocus()) || (SDL_GetMouseFocus() && (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK) != 0));
    double x = 0, y = 0;
    if (turn != look.on) look.on = turn, window->set_relative_mouse(turn), window->mouse_motion(look.x, look.y);
    look.stick[0] = look.stick[1] = 0;
    if (!turn) return;
    window->mouse_motion(x, y);
    // At 100 %, twelve steps of the mouse in a picture are the stick pushed all the way, as in the 3DS games.
    const double full = 12.0 * 100 / std::max(play.settings.mouse_speed, 1);
    look.stick[0] = static_cast<float>(std::clamp((x - look.x) / full, -1.0, 1.0)), look.stick[1] = static_cast<float>(std::clamp((look.y - y) / full, -1.0, 1.0));
    look.x = x, look.y = y;
}

void screen_keys() {
    static bool before[2]{};
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const bool now[2] = {keys[SDL_SCANCODE_F9], keys[SDL_SCANCODE_F10]};
    if (now[0] && !before[0]) next_layout();
    if (now[1] && !before[1]) next_corner();
    before[0] = now[0], before[1] = now[1];
    if (layout != play.settings.layout) play.settings.layout = layout;
}
void measure() {
    int w = 0, h = 0;
    window->window_pixel_size(w, h), window_width = w, window_height = h;
}
bool take_events() {
    const uint64_t before = SDL_GetTicks();
    if (!window->poll()) return false;
    // The system stops the program in here while the app is behind others, or while the window is dragged.
    if (const uint64_t away = SDL_GetTicks() - before; away > 500) skip_time(away * kTicksPerSecond / 1000);
    return measure(), true;
}
}  // namespace

SDL_Window* host_open() {
    options.hidden = options.hidden || std::getenv("MHF_WINDOW_HIDDEN") != nullptr;
    window = new host::SdlHost;  // for as long as the program runs
    host::HostOptions o;
    o.title = "MHForever - Monster Hunter 3 Ultimate";
    o.width = 1280, o.height = 720, o.scale = 1, o.display_share = 0.9f;
    o.hidden = options.hidden, o.opengl = true, o.gl_major = 4, o.gl_minor = 5, o.es_minor = 2, o.audio = false;
    if (!window->open(o)) throw std::runtime_error("no window");
    window->set_keymap(play.keys), window->set_padmap(play.pad), window->set_mouse_events(true);
    const char* base = SDL_GetBasePath();
    menu = new PlayMenu(utf8_path(base ? base : "") / "fonts", kGame);
    menu->set_bindings(play.keys, play.pad), menu->set_actions(kGameId, play.actions);
    actions.set(*window, host::game_actions(kGameId), play.actions, [] { return mh3u_wiiu::action_state(l32, l8); });
    apply(play.settings), measure();
    host::use_cores(host::Cores::Fast);
    return static_cast<SDL_Window*>(window->window_handle());
}

static bool frame() {
    if (!take_events()) return false;
    if (hud_size < 100) {
        const int now = mh3u_wiiu::action_state(l32, l8).now;
        hud_shrinks = now == host::when::kSheathed || now == host::when::kDrawn;
    }
    std::vector<host::KeyEvent> keys = window->take_key_events();
    keys.insert(keys.end(), ordered.begin(), ordered.end()), ordered.clear();
    show_card(), act(card);
    if (card) return type(keys), take_mouse(), true;
    screen_keys(), take_mouse();
    static bool guide = false;
    const bool now = !options.hidden && window->controllers().guide, pressed = now && !guide;
    guide = now;
    if (!pressed && std::ranges::none_of(keys, [](const auto& k) { return k.kind == host::KeyEvent::Kind::Escape; })) return true;

    // The menu: the game's time stands still until it closes.
    hold_time(true);
    if (look.on) look.on = false, window->set_relative_mouse(false);
    window->show_cursor(true), finger = {}, look.stick[0] = look.stick[1] = 0;
    play.settings.fullscreen = window->window_rect().fullscreen;
    menu->look_at(actions.look()), menu->open(play.settings);
#if defined(__ANDROID__)
    menu_open = true;
#endif
    auto outcome = PlayMenu::Outcome::Open;
    for (keys.clear(); outcome == PlayMenu::Outcome::Open;) {
        play.settings.fullscreen = window->window_rect().fullscreen;  // F11 works in the menu too
        const PlaySettings before = play.settings;
        act(true);
        outcome = menu->step(*window, keys, play.settings);
        if (menu->take_action_change()) actions.bind(*window, menu->actions().map());
        if (!(play.settings == before)) apply(play.settings), settings_changed = true;
        if (outcome != PlayMenu::Outcome::Open) break;
        show_menu();
        SDL_Delay(16);
        controls_frame();
        if (!window->poll()) outcome = PlayMenu::Outcome::Quit;
        keys = window->take_key_events();
        keys.insert(keys.end(), ordered.begin(), ordered.end()), ordered.clear();
    }
    gl_overlay({}, 0, 0, nullptr, 0);
#if defined(__ANDROID__)
    menu_open = false;
    if (menu->take_touch_edit()) touch_edit = true;
#endif
    guide = true, let_go_first = true, moved = SDL_GetTicks();
    hold_time(false);
    return outcome != PlayMenu::Outcome::Quit;
}
bool host_frame() {
    bool more = false;
    on_host_stack([&] { more = frame(); });
    return more;
}

void host_key(const std::string& name) {
    using K = host::KeyEvent::Kind;
    static const std::pair<const char*, K> names[] = {{"up", K::Up},       {"down", K::Down},           {"left", K::Left},   {"right", K::Right}, {"enter", K::Enter},
                                                      {"escape", K::Escape}, {"backspace", K::Backspace}, {"prev", K::PrevTab}, {"next", K::NextTab}};
    for (const auto& [each, kind] : names)
        if (name == each) ordered.push_back({kind, {}});
}

static void press_actions(Pad& p) {
    p.held |= acted.buttons;
    if (acted.stick_x) p.left[0] = static_cast<float>(acted.stick_x);
    if (acted.stick_y) p.left[1] = static_cast<float>(-acted.stick_y);
    if (acted.right_x != 0) p.right[0] = acted.right_x;
    if (acted.right_y != 0) p.right[1] = -acted.right_y;
}

Pad host_pad() {
    Pad p;
    if (card) return p;
    if (options.hidden) return press_actions(p), p;  // nobody is there: a test plays, with orders
    const host::GamepadState s = window->input();
    const auto hold = [&p](bool on, uint32_t button) {
        if (on) p.held |= button;
    };
    // By place, as on the console: its A is on the right.
    hold(s.east, 0x8000), hold(s.south, 0x4000), hold(s.north, 0x2000), hold(s.west, 0x1000), hold(s.start, 8), hold(s.select, 4), hold(s.left_shoulder, 0x20), hold(s.right_shoulder, 0x10);
    hold(s.up, 0x200), hold(s.down, 0x100), hold(s.left, 0x800), hold(s.right, 0x400);
    p.left[0] = s.left_x, p.left[1] = -s.left_y, p.right[0] = s.right_x, p.right[1] = -s.right_y;
    // The buttons only this console has, on the triggers, the sticks' clicks and a few keys, unless the player bound those.
    const host::PadBindings& pad = menu->pad();
    const host::KeyBindings& bound = menu->keys();
    const auto free = [&](const char* source) { return !host::is_used(pad, source) && !taken((std::string("pad.") + source).c_str()); };
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) {
            SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);
            if (!g) continue;
            hold(free("left_trigger") && SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000, 0x80), hold(free("right_trigger") && SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000, 0x40);
            hold(free("left_stick") && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_STICK), 0x40000), hold(free("right_stick") && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_STICK), 0x20000);
        }
        SDL_free(ids);
    }
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const auto key = [&](SDL_Scancode code, const char* name) { return keys[code] && !host::is_used(bound, name) && !taken(name); };
    hold(key(SDL_SCANCODE_Z, "KeyZ"), 0x80), hold(key(SDL_SCANCODE_C, "KeyC"), 0x40), hold(key(SDL_SCANCODE_F, "KeyF"), 0x40000), hold(key(SDL_SCANCODE_T, "KeyT"), 0x20000);
    if (key(SDL_SCANCODE_KP_4, "Numpad4")) p.right[0] = -1;
    if (key(SDL_SCANCODE_KP_6, "Numpad6")) p.right[0] = 1;
    if (key(SDL_SCANCODE_KP_8, "Numpad8")) p.right[1] = 1;
    if (key(SDL_SCANCODE_KP_2, "Numpad2")) p.right[1] = -1;
    if (look.on) p.right[0] = look.stick[0], p.right[1] = look.stick[1];
    press_actions(p);
    if (let_go_first) {  // what closed the menu is no order for the game
        if (p.held) p.held = 0;
        else let_go_first = false;
    }
    if (finger.down) p.touched = on_pad(finger.x, finger.y, p.touch);
#if defined(__ANDROID__)
    if (const std::lock_guard lock(touch_mutex); tapped.down || SDL_GetTicks() < tapped.until) p.touched = true, p.touch[0] = tapped.at[0], p.touch[1] = tapped.at[1];
#endif
    return p;
}

void host_close() {
    if (!menu || play.controls_file.empty() || (!settings_changed && !menu->bindings_changed() && !menu->actions().changed())) return;
    std::ofstream out(utf8_path(play.controls_file), std::ios::binary | std::ios::trunc);
    if (settings_changed) {
        out << "volume=" << play.settings.volume << "\n";
        out << "option.screenLayout=" << layout_name(play.settings.layout) << "\n";
        out << "option.cornerSize=" << play.settings.corner_size << "\n";
        out << "hud-size=" << play.settings.hud_size << "\n";
        out << "option.fps=" << play.settings.fps << "\n";
        out << "option.nativeFrameRate=" << (play.settings.native_rate ? "true" : "false") << "\n";
        out << "option.mouseCameraSpeed=" << play.settings.mouse_speed << "\n";
    }
    if (menu->actions().changed()) out << "actions=" << host::format_action_map(menu->actions().map()) << "\n";
    if (menu->bindings_changed()) out << "keymap=" << host::format_keymap(menu->keys()) << "\npadmap=" << host::format_padmap(menu->pad()) << "\n";
}
}  // namespace mhf::wiiu

#if defined(__ANDROID__)
// The touch controls (platforms/android/touch_pad.cpp) have the buttons of this console, leave the GamePad's screen to it, step
// aside while the menu takes the touches, and are edited when the menu asks for it.
#define MHF_FOR_APP extern "C" __attribute__((visibility("default")))
MHF_FOR_APP bool mhf_android_wiiu_pad() { return true; }
MHF_FOR_APP bool mhf_android_menu_open() { return mhf::wiiu::menu_open; }
MHF_FOR_APP bool mhf_android_take_touch_edit() { return mhf::wiiu::touch_edit.exchange(false); }
// A point of the window, in fractions of it from its top left: whether the GamePad's screen is there.
MHF_FOR_APP bool mhf_android_touch_screen_at(float x, float y) {
    float at[2];
    return mhf::wiiu::on_pad(x, y, at);
}
// The finger that touches it now: where, or no longer (`down` false).
MHF_FOR_APP void mhf_android_touch_screen(float x, float y, bool down) {
    const std::lock_guard lock(mhf::wiiu::touch_mutex);
    auto& t = mhf::wiiu::tapped;
    if (down) {
        if (!mhf::wiiu::on_pad(x, y, t.at, true)) return;
        if (!t.down) t.until = SDL_GetTicks() + 70;
    }
    t.down = down;
}
#endif
