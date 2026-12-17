#include "play_menu.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <string_view>
#include <utility>

namespace mhf::ctr {
namespace {

using Kind = overlay::MenuItem::Kind;
using Key = overlay::Menu::Key;

enum Id { kResume = 1, kQuit, kQuitYes, kQuitNo, kFullscreen, kScreens, kCornerSize, kPadStick, kRestoreKeys, kRestorePad, kVolume, kIntegerScale, kScreenFilter, kResolution };
constexpr int kKeyBase = 100; // + an index into host::kKeyActions
constexpr int kPadBase = 200; // + an index into host::kPadActions (its buttons, before the stick)
constexpr std::size_t kPadButtons = 12;

// host::kKeyActions under the 3DS's names: by position, east is A, south B, north X, west Y; the stick the Circle Pad.
constexpr std::string_view kLabels[] = {"B", "A", "Y", "X", "L", "R", "Start", "Select", "D-pad Up", "D-pad Down", "D-pad Left",
                                        "D-pad Right", "Circle Pad Up", "Circle Pad Down", "Circle Pad Left", "Circle Pad Right"};
constexpr std::string_view kStickChoices[] = {"left", "right", ""};

// Keys the runtime keeps for itself (play_main.cpp): a Controls row does not take them.
bool reserved_key(const std::string& name) {
    return name == "F9" || name == "F10" || name == "F11" || name == "KeyF" || name == "KeyT" || name == "KeyP";
}

// Gives `value` to `action`; an action that had it takes what this one had. A pad button may hold several sources
// ("left_shoulder+left_trigger"): the new one is taken out of those lists (as the PSP games' menu does).
template <typename Bindings, typename Lookup>
void assign_binding(Bindings& bindings, Lookup binding_of, std::string_view action, const std::string& value, bool pad) {
    std::string* slot = binding_of(bindings, action);
    if (slot == nullptr) return;
    const std::string previous = *slot;
    if (!value.empty()) {
        const std::size_t count = pad ? kPadButtons : host::kKeyActions.size();
        for (std::size_t i = 0; i < count; ++i) {
            std::string* other = binding_of(bindings, pad ? host::kPadActions[i] : host::kKeyActions[i]);
            if (other == nullptr || other == slot) continue;
            if (!pad) {
                if (*other == value) *other = previous;
                continue;
            }
            std::string rest;
            bool found = false;
            std::size_t start = 0;
            while (start <= other->size()) {
                const std::size_t plus = other->find('+', start);
                const std::string part = other->substr(start, plus == std::string::npos ? std::string::npos : plus - start);
                if (part == value) found = true;
                else if (!part.empty()) rest += (rest.empty() ? "" : "+") + part;
                if (plus == std::string::npos) break;
                start = plus + 1;
            }
            if (found) *other = rest.empty() ? previous : rest;
        }
    }
    *slot = value;
}

// The screens' layouts in the order the launcher shows them (launcher/ui/src/format.ts, screenLayouts).
constexpr std::array<std::pair<ScreenLayout, const char*>, 5> kLayouts = {{
    {ScreenLayout::TopCorner, "Corner"},
    {ScreenLayout::TopOnly, "Top only"},
    {ScreenLayout::Stacked, "Stacked"},
    {ScreenLayout::SideBySide, "Side by side"},
    {ScreenLayout::BottomMain, "Touch first"},
}};

overlay::MenuItem item(Kind kind, int id, std::string label, int value = 0) {
    overlay::MenuItem i;
    i.kind = kind;
    i.id = id;
    i.label = std::move(label);
    i.value = value;
    return i;
}

// A note (shown wrapped, never selected): what `label` names, then `detail`.
overlay::MenuItem info(const std::string& label, const std::string& detail) { return item(Kind::Info, 0, label + ": " + detail); }

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// The controllers, read directly: the host's input() also holds the keyboard's bindings for the game, where Enter is
// Start, which the menu reads as its own keys.
struct PadNow {
    bool up{}, down{}, left{}, right{}, accept{}, back{}, prev{}, next{};
};
PadNow pads_now() {
    PadNow p;
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) {
            SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);
            if (g == nullptr) continue;
            const auto button = [g](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); };
            const float x = static_cast<float>(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX)) / 32767.0f;
            const float y = static_cast<float>(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY)) / 32767.0f;
            p.up = p.up || button(SDL_GAMEPAD_BUTTON_DPAD_UP) || y < -0.6f;
            p.down = p.down || button(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || y > 0.6f;
            p.left = p.left || button(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || x < -0.6f;
            p.right = p.right || button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || x > 0.6f;
            p.accept = p.accept || button(SDL_GAMEPAD_BUTTON_SOUTH);
            p.back = p.back || button(SDL_GAMEPAD_BUTTON_EAST) || button(SDL_GAMEPAD_BUTTON_START) || button(SDL_GAMEPAD_BUTTON_GUIDE);
            p.prev = p.prev || button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
            p.next = p.next || button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        }
        SDL_free(ids);
    }
    return p;
}

} // namespace

PlayMenu::PlayMenu(std::filesystem::path font_directory, std::string game) : font_directory_(std::move(font_directory)), game_(std::move(game)) {}

PlayMenu::~PlayMenu() = default;

void PlayMenu::open(const PlaySettings& settings) {
    if (!renderer_) renderer_ = std::make_unique<overlay::MenuRenderer>(font_directory_);
    open_ = true;
    confirming_quit_ = false;
    dragging_ = -1;
    pointer_row_ = -1;
    layout_version_ = ~0ull;
    shown_version_ = ~0ull;
    const PadNow held = pads_now();
    pad_ = {};
    pad_.up = held.up;
    pad_.down = held.down;
    pad_.left = held.left;
    pad_.right = held.right;
    pad_.accept = pad_.back = pad_.prev = pad_.next = true; // what is held now (the guide button that opened it) waits to be let go
    opened_ms_ = now_ms();
    rebuild(settings);
}

void PlayMenu::rebuild(const PlaySettings& settings) {
    overlay::MenuView v;
    v.title = "MHForever";
    v.subtitle = game_;
    if (capture_id_ != 0) v.hint = "Press the new key or button  |  Backspace removes it  |  Esc cancels";
    else v.hint = pad_used_ ? "A choose  |  B back  |  LB RB sections" : "Arrows move  |  Enter choose  |  Q E sections  |  Esc back to the game";
    if (confirming_quit_) {
        overlay::MenuItem yes = item(Kind::Button, kQuitYes, "Quit without saving");
        yes.danger = true;
        v.tabs = {overlay::MenuTab{"Quit the game?", {item(Kind::Button, kQuitNo, "Keep playing"), yes}, "Unsaved progress will be lost."}};
        menu_.set(std::move(v));
        return;
    }

    overlay::MenuItem resume = item(Kind::Button, kResume, "Back to the game");
    resume.detail = "The game is paused while this menu is open. Esc also resumes.";
    overlay::MenuItem quit = item(Kind::Button, kQuit, "Quit the game");
    quit.detail = "Return to the launcher. Unsaved progress will be lost.";
    quit.danger = true;
    overlay::MenuTab game{"Game", {resume, quit}, game_};

    overlay::MenuItem screens = item(Kind::Choice, kScreens, "Screens");
    for (std::size_t i = 0; i < kLayouts.size(); ++i) {
        screens.options.emplace_back(kLayouts[i].second);
        if (kLayouts[i].first == settings.layout) screens.value = static_cast<int>(i);
    }
    screens.detail = "Where the touch screen goes. F9 changes it while playing, F10 moves the small screen.";
    overlay::MenuItem corner = item(Kind::Slider, kCornerSize, "Small screen size", settings.corner_size);
    corner.min = 50;
    corner.max = 150;
    corner.step = 10;
    corner.detail = "The small screen and the map and target panels during quests.";
    overlay::MenuItem fullscreen = item(Kind::Toggle, kFullscreen, "Fullscreen", settings.fullscreen ? 1 : 0);
    fullscreen.detail = "F11 also switches it.";
    overlay::MenuItem integer = item(Kind::Toggle, kIntegerScale, "Integer scaling", settings.integer_scale ? 1 : 0);
    integer.detail = "Screens at whole multiples of the 3DS's size.";
    overlay::MenuItem resolution = item(Kind::Choice, kResolution, "Internal resolution", std::clamp(settings.render, 0, kMaxRender));
    resolution.options = {"Auto"};
    for (int n = 1; n <= kMaxRender; ++n) resolution.options.push_back(std::to_string(n) + "x");
    resolution.detail = "Auto matches the display. Lower it if the game runs slowly.";
    overlay::MenuItem filter = item(Kind::Choice, kScreenFilter, "Screen filter", settings.sharp ? 1 : 0);
    filter.options = {"Smooth", "Sharp"};
    filter.detail = "How the screens are fitted to the window.";
    overlay::MenuTab video{"Video", {resolution, screens, corner, fullscreen, integer, filter}, "Changes apply immediately."};

    // The 3DS's buttons: select one, then press the new key or button (as in the PSP games' menu).
    overlay::MenuTab controls{"Controls", {item(Kind::Heading, 0, "Keyboard")}, "Select an action, then press the new key or button."};
    for (std::size_t i = 0; i < host::kKeyActions.size(); ++i) {
        const int id = kKeyBase + static_cast<int>(i);
        overlay::MenuItem row = item(Kind::Binding, id, std::string(kLabels[i]), capture_id_ == id ? 1 : 0);
        row.text = host::key_label(*host::key_binding(keys_, host::kKeyActions[i]));
        controls.items.push_back(row);
    }
    controls.items.push_back(item(Kind::Button, kRestoreKeys, "Restore keyboard defaults"));
    controls.items.push_back(item(Kind::Heading, 0, "Controller"));
    for (std::size_t i = 0; i < kPadButtons; ++i) {
        const int id = kPadBase + static_cast<int>(i);
        overlay::MenuItem row = item(Kind::Binding, id, std::string(kLabels[i]), capture_id_ == id ? 1 : 0);
        row.text = host::pad_label(*host::pad_binding(pad_bindings_, host::kPadActions[i]));
        controls.items.push_back(row);
    }
    overlay::MenuItem stick = item(Kind::Choice, kPadStick, "Circle Pad");
    stick.options = {"Left stick", "Right stick", "None"};
    for (std::size_t i = 0; i < std::size(kStickChoices); ++i) {
        if (pad_bindings_.stick == kStickChoices[i]) stick.value = static_cast<int>(i);
    }
    stick.detail = "The right stick also turns the camera.";
    controls.items.push_back(stick);
    controls.items.push_back(item(Kind::Button, kRestorePad, "Restore controller defaults"));
    controls.items.push_back(item(Kind::Heading, 0, "Also"));
    controls.items.push_back(info("Kick", "F, or click the left stick."));
    controls.items.push_back(info("Target camera", "T, or click the right stick."));
    controls.items.push_back(info("Mouse", "Left click touches the touch screen; hold the right button to turn the camera."));
    controls.items.push_back(info("Menu and pause", "Esc or the guide button opens this menu; P pauses."));
    overlay::MenuItem volume = item(Kind::Slider, kVolume, "Volume", settings.volume);
    volume.detail = "Music and sound effects together.";
    overlay::MenuTab audio{"Audio", {volume}, "Changes apply immediately."};
    v.tabs = {game, audio, video, controls};
    menu_.set(std::move(v));
}

void PlayMenu::handle(const overlay::Menu::Event& e, PlaySettings& settings, Outcome& outcome) {
    switch (e.kind) {
    case overlay::Menu::Event::Kind::Back:
        if (confirming_quit_) {
            confirming_quit_ = false;
            rebuild(settings);
        } else {
            outcome = Outcome::Closed;
        }
        break;
    case overlay::Menu::Event::Kind::Activated:
        switch (e.id) {
        case kResume: outcome = Outcome::Closed; break;
        case kQuit:
            confirming_quit_ = true;
            rebuild(settings);
            break;
        case kQuitNo:
            confirming_quit_ = false;
            rebuild(settings);
            break;
        case kQuitYes: outcome = Outcome::Quit; break;
        case kRestoreKeys:
            keys_ = {};
            bindings_changed_ = true;
            rebuild(settings);
            break;
        case kRestorePad:
            pad_bindings_ = {};
            bindings_changed_ = true;
            rebuild(settings);
            break;
        default:
            if ((e.id >= kKeyBase && e.id < kKeyBase + static_cast<int>(host::kKeyActions.size())) ||
                (e.id >= kPadBase && e.id < kPadBase + static_cast<int>(kPadButtons))) {
                capture_id_ = e.id;
                start_capture_ = true;
                rebuild(settings);
            }
            break;
        }
        break;
    case overlay::Menu::Event::Kind::Changed:
        switch (e.id) {
        case kScreens:
            if (e.value >= 0 && e.value < static_cast<int>(kLayouts.size())) settings.layout = kLayouts[static_cast<std::size_t>(e.value)].first;
            break;
        case kCornerSize: settings.corner_size = std::clamp(e.value, 50, 150); break;
        case kVolume: settings.volume = std::clamp(e.value, 0, 100); break;
        case kFullscreen: settings.fullscreen = e.value != 0; break;
        case kIntegerScale: settings.integer_scale = e.value != 0; break;
        case kResolution: settings.render = std::clamp(e.value, 0, kMaxRender); break;
        case kScreenFilter: settings.sharp = e.value == 1; break;
        case kPadStick:
            if (e.value >= 0 && e.value < static_cast<int>(std::size(kStickChoices))) {
                pad_bindings_.stick = kStickChoices[static_cast<std::size_t>(e.value)];
                bindings_changed_ = true;
            }
            break;
        default: break;
        }
        rebuild(settings);
        break;
    case overlay::Menu::Event::Kind::Key:
    case overlay::Menu::Event::Kind::None: break;
    }
}

void PlayMenu::end_capture(host::SdlHost& host, const PlaySettings& settings) {
    capture_id_ = 0;
    host.set_capture(false);
    // What is held now (the button just assigned) must not act in the menu.
    pad_.accept = pad_.back = pad_.prev = pad_.next = pad_.up = pad_.down = pad_.left = pad_.right = true;
    rebuild(settings);
}

// What the player pressed while a Controls row waited for it: a keyboard row takes a key, a controller row a button.
void PlayMenu::handle_capture(host::SdlHost& host, const PlaySettings& settings) {
    const bool pad_row = capture_id_ >= kPadBase;
    const auto index = static_cast<std::size_t>(capture_id_ - (pad_row ? kPadBase : kKeyBase));
    for (const host::CapturedInput& c : host.take_captured()) {
        if (!c.pad && c.name == "Escape") {
            end_capture(host, settings);
            return;
        }
        if (c.pad != pad_row) continue;
        if (!c.pad && reserved_key(c.name)) continue;
        if (c.pad && c.name == "guide") continue; // it opens this menu
        std::string value = c.name;
        if (!c.pad && (c.name == "Backspace" || c.name == "Delete")) value.clear();
        if (pad_row) {
            assign_binding(pad_bindings_, [](host::PadBindings& b, std::string_view a) { return host::pad_binding(b, a); }, host::kPadActions[index], value, true);
        } else {
            assign_binding(keys_, [](host::KeyBindings& b, std::string_view a) { return host::key_binding(b, a); }, host::kKeyActions[index], value, false);
        }
        bindings_changed_ = true;
        host.set_keymap(keys_);
        host.set_padmap(pad_bindings_);
        end_capture(host, settings);
        return;
    }
}

PlayMenu::Outcome PlayMenu::step(host::SdlHost& host, const std::vector<host::KeyEvent>& key_events, PlaySettings& settings) {
    Outcome outcome = Outcome::Open;
    if (start_capture_) {
        start_capture_ = false;
        (void)host.take_captured();
        host.set_capture(true);
    }
    if (capture_id_ != 0) { // nothing else acts until a key or a button comes, or a click elsewhere gives up
        handle_capture(host, settings);
        for (const host::MouseEvent& m : host.take_mouse_events()) {
            if (m.kind == host::MouseEvent::Kind::Down && capture_id_ != 0) end_capture(host, settings);
        }
        return outcome;
    }
    const host::PadBindings pad_before = pad_bindings_;
    const host::KeyBindings keys_before = keys_;
    std::vector<Key> keys;
    for (const host::KeyEvent& k : key_events) {
        using K = host::KeyEvent::Kind;
        switch (k.kind) {
        case K::Up: keys.push_back(Key::Up); break;
        case K::Down: keys.push_back(Key::Down); break;
        case K::Left: keys.push_back(Key::Left); break;
        case K::Right: keys.push_back(Key::Right); break;
        case K::Enter: keys.push_back(Key::Accept); break;
        case K::Escape:
        case K::Backspace: keys.push_back(Key::Back); break;
        case K::PrevTab: keys.push_back(Key::PrevTab); break;
        case K::NextTab: keys.push_back(Key::NextTab); break;
        case K::Text: break;
        }
    }
    const std::size_t from_keyboard = keys.size();

    // The controllers: a press acts once, a held direction repeats.
    const PadNow p = pads_now();
    const std::uint64_t now = now_ms();
    const bool dir[4] = {p.up, p.down, p.left, p.right};
    bool* held[4] = {&pad_.up, &pad_.down, &pad_.left, &pad_.right};
    constexpr Key kDirs[4] = {Key::Up, Key::Down, Key::Left, Key::Right};
    for (int i = 0; i < 4; ++i) {
        if (dir[i] && !*held[i]) {
            keys.push_back(kDirs[i]);
            pad_.repeat_at_ms[i] = now + 350;
        } else if (dir[i] && now >= pad_.repeat_at_ms[i]) {
            keys.push_back(kDirs[i]);
            pad_.repeat_at_ms[i] = now + 70;
        }
        *held[i] = dir[i];
    }
    if (p.accept && !pad_.accept) keys.push_back(Key::Accept);
    if (p.back && !pad_.back) keys.push_back(Key::Back);
    if (p.prev && !pad_.prev) keys.push_back(Key::PrevTab);
    if (p.next && !pad_.next) keys.push_back(Key::NextTab);
    pad_.accept = p.accept;
    pad_.back = p.back;
    pad_.prev = p.prev;
    pad_.next = p.next;
    if (keys.size() > from_keyboard && !pad_used_) {
        pad_used_ = true;
        rebuild(settings);
    } else if (from_keyboard > 0 && pad_used_) {
        pad_used_ = false;
        rebuild(settings);
    }
    for (const Key key : keys) {
        handle(menu_.press(key), settings, outcome);
        if (outcome != Outcome::Open) break;
    }

    // The mouse: hover selects, a click acts, a held button drags a slider, the wheel scrolls or moves a slider. Its events
    // come in fractions of the window; the menu's canvas is 480x272 where picture() placed it.
    const auto mouse = host.take_mouse_events();
    if (outcome == Outcome::Open && !mouse.empty() && renderer_) {
        if (menu_.view().version != layout_version_) {
            layout_ = renderer_->layout(menu_.view());
            layout_version_ = menu_.view().version;
            menu_.sync_scroll(layout_.scroll);
        }
        for (const host::MouseEvent& m : mouse) {
            const float x = (m.x - place_[0]) / std::max(place_[2] - place_[0], 1e-6f) * 480.0f;
            const float y = (m.y - place_[1]) / std::max(place_[3] - place_[1], 1e-6f) * 272.0f;
            using Hit = overlay::MenuLayout::Hit;
            const Hit hit = layout_.hit(x, y);
            if (m.kind == host::MouseEvent::Kind::Move) {
                menu_.set_pointer(true);
                pointer_row_ = hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Option ? hit.index : -1;
                if (dragging_ >= 0 && dragging_ < static_cast<int>(layout_.bars.size())) {
                    const auto& bar = layout_.bars[static_cast<std::size_t>(dragging_)];
                    if (bar.w > 0) handle(menu_.drag_slider(dragging_, (x - bar.x) / bar.w), settings, outcome);
                } else if (hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Option) {
                    menu_.hover_row(hit.index);
                }
            } else if (m.kind == host::MouseEvent::Kind::Down) {
                menu_.set_pointer(true);
                switch (hit.kind) {
                case Hit::Kind::Resume:
                case Hit::Kind::Close:
                    if (confirming_quit_) {
                        confirming_quit_ = false;
                        rebuild(settings);
                    } else {
                        outcome = Outcome::Closed;
                    }
                    break;
                case Hit::Kind::Tab: menu_.click_tab(hit.index); break;
                case Hit::Kind::Option: handle(menu_.click_option(hit.index, hit.sub), settings, outcome); break;
                case Hit::Kind::Row:
                    handle(menu_.click_row(hit.index, hit.along, hit.on_bar), settings, outcome);
                    if (hit.on_bar) dragging_ = hit.index;
                    break;
                default: break;
                }
            } else if (m.kind == host::MouseEvent::Kind::Up) {
                dragging_ = -1;
            } else if (m.kind == host::MouseEvent::Kind::Wheel) {
                handle(menu_.scroll(m.wheel, pointer_row_, layout_), settings, outcome);
                layout_ = renderer_->layout(menu_.view()); // the next notch scrolls from here
                layout_version_ = menu_.view().version;
            }
            if (outcome != Outcome::Open) break;
        }
        layout_version_ = ~0ull; // the rows may have moved
    }
    if (!(pad_bindings_ == pad_before)) host.set_padmap(pad_bindings_); // the stick's choice, or the defaults restored
    if (!(keys_ == keys_before)) host.set_keymap(keys_);
    if (outcome != Outcome::Open) open_ = false;
    return outcome;
}

bool PlayMenu::picture(int window_width, int window_height, std::vector<std::uint32_t>& pixels, int& width, int& height, float place[4]) {
    if (!open_ || !renderer_ || window_width <= 0 || window_height <= 0) return false;
    // As large as the window allows at the canvas's shape, so that it is never stretched (its text would blur).
    width = std::min(window_width, static_cast<int>(std::lround(static_cast<float>(window_height) * 480.0f / 272.0f)));
    height = static_cast<int>(std::lround(static_cast<float>(width) * 272.0f / 480.0f));
    if (menu_.view().version == shown_version_ && width == shown_width_ && height == shown_height_) return false;
    shown_version_ = menu_.view().version;
    shown_width_ = width;
    shown_height_ = height;
    renderer_->render(menu_.view(), width, height, pixels, false);
    place_[0] = (static_cast<float>(window_width - width) * 0.5f) / static_cast<float>(window_width);
    place_[1] = (static_cast<float>(window_height - height) * 0.5f) / static_cast<float>(window_height);
    place_[2] = 1.0f - place_[0];
    place_[3] = 1.0f - place_[1];
    std::copy(std::begin(place_), std::end(place_), place);
    return true;
}

bool PlayMenu::notice(const std::string& title, const std::string& detail, int window_width, int window_height, std::vector<std::uint32_t>& pixels,
                      int& width, int& height, float place[4]) {
    if (window_width <= 0 || window_height <= 0) return false;
    if (!renderer_) renderer_ = std::make_unique<overlay::MenuRenderer>(font_directory_);
    width = std::min(window_width, static_cast<int>(std::lround(static_cast<float>(window_height) * 480.0f / 272.0f)));
    height = static_cast<int>(std::lround(static_cast<float>(width) * 272.0f / 480.0f));
    std::vector<std::uint32_t> canvas;
    if (!renderer_->render_notice(title, detail, width, height, canvas)) return false;
    // The renderer puts the card in the canvas's top right corner: cut it out (its shadow too) and centre it.
    int left = width, right = -1, top = height, bottom = -1;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if ((canvas[static_cast<std::size_t>(y) * width + x] >> 24) == 0) continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < left || bottom < top) return false;
    const int card_width = right - left + 1;
    const int card_height = bottom - top + 1;
    pixels.resize(static_cast<std::size_t>(card_width) * card_height);
    for (int y = 0; y < card_height; ++y) {
        std::copy_n(canvas.begin() + static_cast<std::ptrdiff_t>(top + y) * width + left, card_width, pixels.begin() + static_cast<std::ptrdiff_t>(y) * card_width);
    }
    const float x0 = static_cast<float>(window_width - card_width) * 0.5f;
    place[0] = x0 / static_cast<float>(window_width);
    place[1] = static_cast<float>(top) / static_cast<float>(window_height);
    place[2] = (x0 + static_cast<float>(card_width)) / static_cast<float>(window_width);
    place[3] = static_cast<float>(top + card_height) / static_cast<float>(window_height);
    width = card_width;
    height = card_height;
    return true;
}

} // namespace mhf::ctr
