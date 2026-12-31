#include "host/game_menu.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <utility>

namespace mhf::host {
namespace {

using Kind = overlay::MenuItem::Kind;
using Key = overlay::Menu::Key;

enum Id { kResume = 1, kQuit, kQuitYes, kQuitNo, kPadStick, kRestoreKeys, kRestorePad, kTouchEdit };
constexpr int kKeyBase = 40; // + an index into kKeyActions
constexpr int kPadBase = 70; // + an index into kPadActions (its buttons, before the stick)
constexpr std::size_t kPadButtons = 12;
#if defined(__ANDROID__)
constexpr const char* kCloses = "Back";
#else
constexpr const char* kCloses = "Esc";
#endif
constexpr std::string_view kStickChoices[] = {"left", "right", ""};

// Gives `value` to `action`; an action that had it takes what this one had. A pad button may hold several sources
// ("left_shoulder+left_trigger"): the new one is taken out of those lists (as the PSP games' menu does).
template <typename Bindings, typename Lookup>
void assign_binding(Bindings& bindings, Lookup binding_of, std::string_view action, const std::string& value, bool pad) {
    std::string* slot = binding_of(bindings, action);
    if (slot == nullptr) return;
    const std::string previous = *slot;
    if (!value.empty()) {
        const std::size_t count = pad ? kPadButtons : kKeyActions.size();
        for (std::size_t i = 0; i < count; ++i) {
            std::string* other = binding_of(bindings, pad ? kPadActions[i] : kKeyActions[i]);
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

overlay::MenuItem GameMenu::item(Kind kind, int id, std::string label, int value) {
    overlay::MenuItem i;
    i.kind = kind;
    i.id = id;
    i.label = std::move(label);
    i.value = value;
    return i;
}

GameMenu::GameMenu(std::filesystem::path font_directory, std::string game) : font_directory_(std::move(font_directory)), game_(std::move(game)) {}

GameMenu::~GameMenu() = default;

void GameMenu::show() {
    if (!renderer_) renderer_ = std::make_unique<overlay::MenuRenderer>(font_directory_);
    menu_.measure_with(renderer_.get());
    menu_.let_go();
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
    rebuild();
}

void GameMenu::rebuild() {
    overlay::MenuView v;
    v.title = "MHForever";
    v.subtitle = ActionMenu::short_name(game_);
    if (actions_.capturing()) v.hint = "Press the keys or buttons, together if you like  |  Esc cancels";
    else if (actions_.typing()) v.hint = "Type a part of its name  |  Enter goes back to the list  |  Esc clears it";
    else if (capture_id_ != 0) v.hint = "Press the new key or button  |  Backspace removes it  |  Esc cancels";
    else v.hint = pad_used_ ? "A choose  |  B back  |  LB RB sections" : "Arrows move  |  Enter choose  |  Q E sections  |  Esc back to the game";
    if (confirming_quit_) {
        overlay::MenuItem yes = item(Kind::Button, kQuitYes, "Quit without saving");
        yes.danger = true;
        v.tabs = {overlay::MenuTab{"Quit the game?", {item(Kind::Button, kQuitNo, "Keep playing"), yes}, "Unsaved progress will be lost."}};
        menu_.set(std::move(v));
        return;
    }
    overlay::MenuItem resume = item(Kind::Button, kResume, "Back to the game");
    resume.detail = std::string("The game is paused while this menu is open. ") + kCloses + " also resumes.";
    overlay::MenuItem quit = item(Kind::Button, kQuit, "Quit the game");
    quit.detail = "Return to the launcher. Unsaved progress will be lost.";
    quit.danger = true;
    resume.text = "Resume";
    quit.text = "Quit";
    std::vector<overlay::MenuItem> game{resume};
#if defined(__ANDROID__)
    game.push_back(item(Kind::Button, kTouchEdit, "Edit touch controls"));
    game.back().detail = "Move, resize, lock and add on-screen buttons.";
    game.back().text = "Edit";
#endif
    game.push_back(quit);
    v.tabs = {settings_section("Game", game)};
    for (overlay::MenuTab& tab : sections()) v.tabs.push_back(std::move(tab));
    menu_.set(std::move(v));
}

overlay::MenuTab GameMenu::settings_section(const char* name, const std::vector<Item>& rows) const {
    overlay::MenuTab tab{name, {}, ""};
    tab.page = overlay::settings_page(name, ActionMenu::short_name(game_), rows);
    return tab;
}

overlay::MenuTab GameMenu::controls_section() const {
    ActionMenu::Simple simple;
    simple.game = game_;
    simple.keys = &keys_;
    simple.pad = &pad_bindings_;
    simple.key_base = kKeyBase;
    simple.pad_base = kPadBase;
    simple.restore_keys = kRestoreKeys;
    simple.restore_pad = kRestorePad;
    simple.stick = kPadStick;
    simple.asking = capture_id_;
    simple.pad_connected = pad_connected_;
    simple.camera = camera();
    overlay::MenuTab controls{"Controls", {}, ""};
    controls.page = actions_.page(simple);
    return controls;
}

void GameMenu::handle(const overlay::Menu::Event& e, Outcome& outcome) {
    if (ActionMenu::owns(e.id) && (e.kind == overlay::Menu::Event::Kind::Activated || e.kind == overlay::Menu::Event::Kind::Changed)) {
        actions_.handle(e, camera());
        if (const auto chosen = actions_.take_camera()) set_camera(*chosen);
        rebuild();
        return;
    }
    switch (e.kind) {
    case overlay::Menu::Event::Kind::Back:
        if (confirming_quit_) {
            confirming_quit_ = false;
            rebuild();
        } else {
            outcome = Outcome::Closed;
        }
        break;
    case overlay::Menu::Event::Kind::Activated:
        switch (e.id) {
        case kResume: outcome = Outcome::Closed; break;
        case kTouchEdit: // the app shows its editor over the game (TouchEditor.java)
            touch_edit_ = true;
            outcome = Outcome::Closed;
            break;
        case kQuit:
            confirming_quit_ = true;
            rebuild();
            break;
        case kQuitNo:
            confirming_quit_ = false;
            rebuild();
            break;
        case kQuitYes: outcome = Outcome::Quit; break;
        case kRestoreKeys:
            keys_ = {};
            bindings_changed_ = true;
            rebuild();
            break;
        case kRestorePad:
            pad_bindings_ = default_pad();
            bindings_changed_ = true;
            rebuild();
            break;
        default:
            if ((e.id >= kKeyBase && e.id < kKeyBase + static_cast<int>(kKeyActions.size())) ||
                (e.id >= kPadBase && e.id < kPadBase + static_cast<int>(kPadButtons))) {
                capture_id_ = e.id;
                start_capture_ = true;
                rebuild();
            }
            break;
        }
        break;
    case overlay::Menu::Event::Kind::Changed:
        if (e.id == kPadStick) {
            if (e.value >= 0 && e.value < static_cast<int>(std::size(kStickChoices))) {
                pad_bindings_.stick = kStickChoices[static_cast<std::size_t>(e.value)];
                bindings_changed_ = true;
            }
        } else {
            changed(e.id, e.value);
        }
        rebuild();
        break;
    case overlay::Menu::Event::Kind::Key:
    case overlay::Menu::Event::Kind::None: break;
    }
}

void GameMenu::end_capture(SdlHost& host) {
    capture_id_ = 0;
    host.set_capture(false);
    // What is held now (the button just assigned) must not act in the menu.
    pad_.accept = pad_.back = pad_.prev = pad_.next = pad_.up = pad_.down = pad_.left = pad_.right = true;
    rebuild();
}

// What the player pressed while a Controls row waited for it: a keyboard row takes a key, a controller row a button.
void GameMenu::handle_capture(SdlHost& host) {
    const bool pad_row = capture_id_ >= kPadBase;
    const auto index = static_cast<std::size_t>(capture_id_ - (pad_row ? kPadBase : kKeyBase));
    for (const CapturedInput& c : host.take_captured()) {
        if (!c.pad && c.name == "Escape") {
            end_capture(host);
            return;
        }
        const bool clear = !c.pad && (c.name == "Backspace" || c.name == "Delete");
        if (pad_row && !c.pad && c.name.starts_with("Mouse")) { // a click elsewhere gives up
            end_capture(host);
            return;
        }
        if (c.pad != pad_row && !clear) continue;
        if (!c.pad && reserved_key(c.name)) continue;
        if (c.pad && c.name == "guide") continue; // it opens this menu
        const std::string value = clear ? std::string() : c.name;
        if (pad_row) {
            assign_binding(pad_bindings_, [](PadBindings& b, std::string_view a) { return pad_binding(b, a); }, kPadActions[index], value, true);
        } else {
            assign_binding(keys_, [](KeyBindings& b, std::string_view a) { return key_binding(b, a); }, kKeyActions[index], value, false);
        }
        bindings_changed_ = true;
        host.set_keymap(keys_);
        host.set_padmap(pad_bindings_);
        end_capture(host);
        return;
    }
}

GameMenu::Outcome GameMenu::step(SdlHost& host, const std::vector<KeyEvent>& key_events) {
    Outcome outcome = Outcome::Open;
    if (start_capture_) {
        start_capture_ = false;
        (void)host.take_captured();
        host.set_capture(true);
    }
    if (actions_.capturing()) {
        if (actions_.capture(host)) {
            if (actions_.capturing()) rebuild(); // it says something, and goes on
            else end_capture(host);
        }
        return outcome;
    }
    if (capture_id_ != 0) { // nothing else acts until a key or a button comes, or a click elsewhere gives up
        handle_capture(host);
        for (const MouseEvent& m : host.take_mouse_events()) {
            if (m.kind == MouseEvent::Kind::Down && capture_id_ != 0) end_capture(host);
        }
        return outcome;
    }
    const PadBindings pad_before = pad_bindings_;
    const KeyBindings keys_before = keys_;
    std::vector<Key> keys;
    bool typed = false;
    for (const KeyEvent& k : key_events) {
        using K = KeyEvent::Kind;
        if (actions_.typing()) { // the search on the Controls page
            typed = actions_.type(k) || typed;
            continue;
        }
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
        case K::Text:
        case K::Chat:
        case K::Wishlist: break;
        }
    }
    if (typed) rebuild();
    if (const bool connected = SdlHost::controller_connected(); connected != pad_connected_) {
        pad_connected_ = connected;
        rebuild();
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
        rebuild();
    } else if (from_keyboard > 0 && pad_used_) {
        pad_used_ = false;
        rebuild();
    }
    for (const Key key : keys) {
        handle(menu_.press(key), outcome);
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
        for (const MouseEvent& m : mouse) {
            const float x = (m.x - place_[0]) / std::max(place_[2] - place_[0], 1e-6f) * 480.0f;
            const float y = (m.y - place_[1]) / std::max(place_[3] - place_[1], 1e-6f) * 272.0f;
            using Hit = overlay::MenuLayout::Hit;
            if (menu_.view().page() != nullptr && menu_.view().version != layout_version_) { // it moves as it is used
                layout_ = renderer_->layout(menu_.view());
                layout_version_ = menu_.view().version;
            }
            const Hit hit = layout_.hit(x, y);
            if (m.kind == MouseEvent::Kind::Move) {
                menu_.set_pointer(true);
                pointer_row_ = hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Option ? hit.index : -1;
                if (menu_.dragging()) {
                    handle(menu_.drag_spot(x, layout_), outcome);
                } else if (menu_.view().page() != nullptr) {
                    menu_.hover_spot(hit.kind == Hit::Kind::Spot ? hit.index : -1, layout_);
                } else if (dragging_ >= 0 && dragging_ < static_cast<int>(layout_.bars.size())) {
                    const auto& bar = layout_.bars[static_cast<std::size_t>(dragging_)];
                    if (bar.w > 0) handle(menu_.drag_slider(dragging_, (x - bar.x) / bar.w), outcome);
                } else if (hit.kind == Hit::Kind::Row || hit.kind == Hit::Kind::Option) {
                    menu_.hover_row(hit.index);
                }
            } else if (m.kind == MouseEvent::Kind::Down) {
                menu_.set_pointer(true);
                switch (hit.kind) {
                case Hit::Kind::Resume:
                case Hit::Kind::Close:
                    if (confirming_quit_) {
                        confirming_quit_ = false;
                        rebuild();
                    } else {
                        outcome = Outcome::Closed;
                    }
                    break;
                case Hit::Kind::Spot: handle(menu_.click_spot(hit, layout_), outcome); break;
                case Hit::Kind::Tab: menu_.click_tab(hit.index); break;
                case Hit::Kind::Option: handle(menu_.click_option(hit.index, hit.sub), outcome); break;
                case Hit::Kind::Row:
                    handle(menu_.click_row(hit.index, hit.along, hit.on_bar), outcome);
                    if (hit.on_bar) dragging_ = hit.index;
                    break;
                default: break;
                }
            } else if (m.kind == MouseEvent::Kind::Up) {
                dragging_ = -1;
                menu_.let_go();
            } else if (m.kind == MouseEvent::Kind::Wheel) {
                handle(menu_.scroll(m.wheel, pointer_row_, layout_), outcome);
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
    host.set_text_input(open_ && actions_.typing());
    return outcome;
}

bool GameMenu::picture(int window_width, int window_height, std::vector<std::uint32_t>& pixels, int& width, int& height, float place[4]) {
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

bool GameMenu::notice(const std::string& title, const std::string& detail, int window_width, int window_height, std::vector<std::uint32_t>& pixels,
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

} // namespace mhf::host
