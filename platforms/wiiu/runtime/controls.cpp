// The GamePad: a controller or the keyboard, and a script or a file of orders for the tests.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "graphics.hpp"
#include "guest.hpp"

namespace mhf::wiiu {
void gl_dump_next();
void gl_list_next();
void gl_hide(int from, int to);
void gl_without(uint32_t program);
void gl_probe(int x, int y);
namespace {
const std::map<std::string, uint32_t> kButtons = {{"home", 2}, {"minus", 4}, {"plus", 8}, {"r", 0x10}, {"l", 0x20}, {"zr", 0x40}, {"zl", 0x80}, {"down", 0x100}, {"up", 0x200},
                                                  {"right", 0x400}, {"left", 0x800}, {"y", 0x1000}, {"x", 0x2000}, {"b", 0x4000}, {"a", 0x8000}, {"rs", 0x20000}, {"ls", 0x40000}};
struct Pad {
    uint32_t held = 0;
    float left[2]{}, right[2]{};
    bool touched = false;
    float touch[2]{};
};
// An order: a button, "stick x y", "camera x y" or "touch x y", from one picture to another.
struct Order {
    int from = 0, to = 0;
    std::string what;
    float x = 0, y = 0;
    std::string text;
};
std::vector<Order> orders;
int now = 0;
std::streamoff live_at = 0;
bool script_read = false;

// "<picture> <what> [x y] [for N]"; from the live file the picture is counted from now.
void read_orders(std::istream& in, int base) {
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        Order o;
        if (!(words >> o.from >> o.what)) continue;
        if (o.what == "stick" || o.what == "camera" || o.what == "touch" || o.what == "hide" || o.what == "probe") words >> o.x >> o.y;
        if (o.what == "type" || o.what == "without") words >> o.text;
        int length = 6;
        words >> length;
        o.from += base, o.to = o.from + length;
        orders.push_back(o);
    }
}

// The system's keyboard: what is typed in the window, taken with Enter.
struct Form {
    bool shown = false, accepted = false, cancelled = false;
    std::u16string text;
    size_t most = 256;
    uint32_t guest = 0;
} form;

Pad read_pad() {
    static SDL_Gamepad* gamepad = nullptr;
    Pad p;
    if (gamepad && !SDL_GamepadConnected(gamepad)) SDL_CloseGamepad(gamepad), gamepad = nullptr;
    if (!gamepad && !options.hidden) {
        int count = 0;
        if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
            if (count) gamepad = SDL_OpenGamepad(ids[0]);
            SDL_free(ids);
        }
    }
    if (gamepad) {
        // By place, as on the console: its A is on the right.
        static const std::pair<SDL_GamepadButton, const char*> map[] = {
            {SDL_GAMEPAD_BUTTON_EAST, "a"}, {SDL_GAMEPAD_BUTTON_SOUTH, "b"}, {SDL_GAMEPAD_BUTTON_NORTH, "x"}, {SDL_GAMEPAD_BUTTON_WEST, "y"}, {SDL_GAMEPAD_BUTTON_START, "plus"},
            {SDL_GAMEPAD_BUTTON_BACK, "minus"}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "l"}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "r"}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, "ls"},
            {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "rs"}, {SDL_GAMEPAD_BUTTON_DPAD_UP, "up"}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, "down"}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, "left"},
            {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, "right"}};
        for (const auto& [button, name] : map)
            if (SDL_GetGamepadButton(gamepad, button)) p.held |= kButtons.at(name);
        const auto axis = [&](SDL_GamepadAxis a) { return static_cast<float>(SDL_GetGamepadAxis(gamepad, a)) / 32767.0f; };
        if (axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.3f) p.held |= 0x80;
        if (axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.3f) p.held |= 0x40;
        p.left[0] = axis(SDL_GAMEPAD_AXIS_LEFTX), p.left[1] = -axis(SDL_GAMEPAD_AXIS_LEFTY), p.right[0] = axis(SDL_GAMEPAD_AXIS_RIGHTX), p.right[1] = -axis(SDL_GAMEPAD_AXIS_RIGHTY);
    }
    if (!options.hidden && !form.shown) {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        static const std::pair<SDL_Scancode, const char*> map[] = {
            {SDL_SCANCODE_L, "a"}, {SDL_SCANCODE_K, "b"}, {SDL_SCANCODE_I, "x"}, {SDL_SCANCODE_J, "y"}, {SDL_SCANCODE_RETURN, "plus"}, {SDL_SCANCODE_BACKSPACE, "minus"}, {SDL_SCANCODE_Q, "l"},
            {SDL_SCANCODE_E, "r"}, {SDL_SCANCODE_1, "zl"}, {SDL_SCANCODE_3, "zr"}, {SDL_SCANCODE_UP, "up"}, {SDL_SCANCODE_DOWN, "down"}, {SDL_SCANCODE_LEFT, "left"}, {SDL_SCANCODE_RIGHT, "right"}};
        for (const auto& [key, name] : map)
            if (keys[key]) p.held |= kButtons.at(name);
        p.left[0] += static_cast<float>(keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A]), p.left[1] += static_cast<float>(keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S]);
    }
    // The mouse is a finger on the GamePad's picture.
    float x = 0, y = 0;
    int w = 0, h = 0;
    SDL_Window* window = options.hidden ? nullptr : SDL_GetMouseFocus();
    if (window && SDL_GetMouseState(&x, &y) & SDL_BUTTON_LMASK && SDL_GetWindowSize(window, &w, &h)) {
        Place places[2];
        const bool under = screen_places(w, h, places) == 1;  // the television's picture lies over it
        const Place &on = places[1], &over = places[0];
        const bool hidden = under && x >= static_cast<float>(over.x) && x < static_cast<float>(over.x + over.w) && y >= static_cast<float>(over.y) && y < static_cast<float>(over.y + over.h);
        const float across = (x - static_cast<float>(on.x)) / static_cast<float>(std::max(on.w, 1)), down = (y - static_cast<float>(on.y)) / static_cast<float>(std::max(on.h, 1));
        if (on.w && !hidden && across >= 0 && across < 1 && down >= 0 && down < 1) p.touched = true, p.touch[0] = across * 1280, p.touch[1] = down * 720;
    }
    for (const Order& o : orders) {
        if (now < o.from || now >= o.to) continue;
        if (const auto b = kButtons.find(o.what); b != kButtons.end()) p.held |= b->second;
        else if (o.what == "stick") p.left[0] = o.x, p.left[1] = o.y;
        else if (o.what == "camera") p.right[0] = o.x, p.right[1] = o.y;
        else if (o.what == "touch") p.touched = true, p.touch[0] = o.x, p.touch[1] = o.y;
    }
    const auto lean = [&](const float v[2], uint32_t left, uint32_t right, uint32_t up, uint32_t down) {
        if (v[0] < -0.5f) p.held |= left;
        if (v[0] > 0.5f) p.held |= right;
        if (v[1] > 0.5f) p.held |= up;
        if (v[1] < -0.5f) p.held |= down;
    };
    lean(p.left, 0x40000000, 0x20000000, 0x10000000, 0x08000000), lean(p.right, 0x04000000, 0x02000000, 0x01000000, 0x00800000);
    return p;
}
}  // namespace

void controls_frame() {
    ++now;
    if (!script_read && !options.script.empty()) {
        std::ifstream in(utf8_path(options.script));
        read_orders(in, 0), script_read = true;
    }
    if (!options.live.empty()) {
        std::ifstream in(utf8_path(options.live), std::ios::binary);
        in.seekg(0, std::ios::end);
        if (in.tellg() > live_at) {
            const auto end = in.tellg();
            in.seekg(live_at);
            read_orders(in, now), live_at = end;
        }
    }
    for (const Order& o : orders) {
        if (o.from != now) continue;
        if (o.what == "shot") gl_dump_next();
        if (o.what == "type" && form.shown) form.text.assign(o.text.begin(), o.text.end()), form.accepted = true;
        if (o.what == "draws") gl_list_next();
        if (o.what == "hide") gl_hide(static_cast<int>(o.x), static_cast<int>(o.y));
        if (o.what == "without") gl_without(static_cast<uint32_t>(std::strtoul(o.text.c_str(), nullptr, 16)));
        if (o.what == "probe") gl_probe(static_cast<int>(o.x), static_cast<int>(o.y));
        if (o.what == "profile") profile(5);
        if (o.what == "quit") stop(0);
        if (o.what == "layout") next_layout();
        if (o.what == "corner") next_corner();
        if (o.what == "threads") print_threads(), std::fflush(stdout);
    }
    std::erase_if(orders, [](const Order& o) { return o.to < now; });
}

void typed(const char* text) {
    if (!form.shown) return;
    for (const char16_t letter : utf8_path(text).u16string())
        if (form.text.size() < form.most) form.text += letter;
}
bool typing_key(int key) {
    if (!form.shown) return false;
    if (key == SDLK_BACKSPACE && !form.text.empty()) form.text.pop_back();
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER) form.accepted = !form.text.empty();
    if (key == SDLK_ESCAPE) form.cancelled = true;
    return true;
}
static void show_form(bool shown) {
    form.shown = shown;
    int count = 0;
    if (SDL_Window** windows = SDL_GetWindows(&count)) {
        for (int i = 0; i < count; ++i) shown ? SDL_StartTextInput(windows[i]) : SDL_StopTextInput(windows[i]);
        SDL_free(windows);
    }
}
WIIU_FUNCTION(SwkbdCreate__3RplFPUcQ3_2nn5swkbd10RegionTypeUiP8FSClient) { c->r[3] = 1; }
WIIU_FUNCTION(SwkbdAppearInputForm__3RplFRCQ3_2nn5swkbd9AppearArg) {
    form.text.clear(), form.accepted = form.cancelled = false, show_form(true);
    std::printf("the keyboard:");
    for (uint32_t i = 0; i < 0x40; ++i) std::printf("%s%08x", i % 16 ? " " : "\n  ", l32(c->r[3] + 4 * i));
    std::printf("\n");
    c->r[3] = 1;
}
WIIU_FUNCTION(SwkbdDisappearInputForm__3RplFv) { show_form(false), c->r[3] = 1; }
WIIU_FUNCTION(SwkbdGetStateInputForm__3RplFv) { c->r[3] = form.shown ? 2 : 0; }
WIIU_FUNCTION(SwkbdIsDecideOkButton__3RplFPb) {
    c->r[3] = form.shown && form.accepted;
}
WIIU_FUNCTION(SwkbdIsDecideCancelButton__3RplFPb) { c->r[3] = form.shown && form.cancelled; }
WIIU_FUNCTION(SwkbdGetInputFormString__3RplFv) {
    if (!form.guest) form.guest = guest_allocate(0x400);
    std::memset(P(form.guest), 0, 0x400);
    for (uint32_t i = 0; i < form.text.size(); ++i) s16(form.guest + 2 * i, form.text[i]);
    c->r[3] = form.guest;
}

WIIU_RETURNS(VPADInit, 0)
WIIU_FUNCTION(VPADRead) {
    static uint32_t before = 0;
    const uint32_t out = c->r[4], count = c->r[5], error = c->r[6];
    if (c->r[3] || !count) {
        if (error) s32(error, static_cast<uint32_t>(-2));
        return void(c->r[3] = 0);
    }
    const Pad p = read_pad();
    std::memset(P(out), 0, 0xac);
    s32(out, p.held), s32(out + 4, p.held & ~before), s32(out + 8, before & ~p.held), before = p.held;
    for (uint32_t i = 0; i < 2; ++i) sfs(out + 0xc + 4 * i, std::clamp(p.left[i], -1.0f, 1.0f)), sfs(out + 0x14 + 4 * i, std::clamp(p.right[i], -1.0f, 1.0f));
    sfs(out + 0x20, -1.0), sfs(out + 0x28, 1.0), sfs(out + 0x30, 1.0);  // lying still
    for (uint32_t i = 0; i < 3; ++i) sfs(out + 0x6c + 16 * i, 1.0);
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t t = out + 0x52 + 8 * i;
        s16(t, static_cast<uint32_t>(p.touch[0])), s16(t + 2, static_cast<uint32_t>(p.touch[1])), s16(t + 4, p.touched), s16(t + 6, p.touched ? 0 : 3);
    }
    s8(out + 0xa1, 0xc0);  // the battery is full
    if (error) s32(error, 0);
    c->r[3] = 1;
}
WIIU_FUNCTION(VPADGetTPCalibratedPoint) { std::memmove(P(c->r[4]), P(c->r[5]), 8); }  // already in 1280x720
WIIU_FUNCTION(WPADProbe) {
    if (c->r[4]) s32(c->r[4], 253);
    c->r[3] = static_cast<uint32_t>(-1);  // no Wii Remote
}
WIIU_FUNCTION(KPADReadEx) {
    if (c->r[6]) s32(c->r[6], static_cast<uint32_t>(-2));
    c->r[3] = 0;
}
}  // namespace mhf::wiiu
