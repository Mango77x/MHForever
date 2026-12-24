// The advanced controls in the in-game menu (core/host/action_menu.hpp). With MHF_MENU_DUMP=<folder>, its pictures too.
#include "host/action_menu.hpp"
#include "host/game_actions.hpp"
#include "host/sdl_host.hpp"
#include "check.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <string>

using namespace mhf;
using host::ActionMenu;
using Event = overlay::Menu::Event;

namespace {

overlay::MenuView view(const ActionMenu &menu) {
    overlay::MenuView v;
    v.title = "MHForever";
    v.subtitle = "Freedom Unite";
    v.hint = "Arrows move  |  Enter choose  |  Q E sections  |  Esc back to the game";
    v.next_row = menu.next_row();
    overlay::MenuTab controls{"Controls", menu.rows(), menu.subtitle()};
    controls.items.insert(controls.items.begin(), menu.section());
    v.tabs = {controls};
    return v;
}

const overlay::MenuItem *row(const overlay::MenuView &v, std::string_view label) {
    const auto at = std::ranges::find(v.items(), label, &overlay::MenuItem::label);
    return at != v.items().end() ? &*at : nullptr;
}

void dump(const overlay::Menu &shown, const std::string &name) {
    const char *folder = std::getenv("MHF_MENU_DUMP");
    if (folder == nullptr) return;
    overlay::MenuRenderer renderer(MHF_FONT_DIR);
    std::vector<std::uint32_t> pixels;
    if (!renderer.render(shown.view(), 1280, 725, pixels, false)) return;
    std::ofstream out(std::string(folder) + "/" + name + ".ppm", std::ios::binary);
    out << "P6\n1280 725\n255\n";
    for (const std::uint32_t p : pixels) {
        for (int c = 0; c < 3; ++c) out.put(static_cast<char>(p >> (c * 8)));
    }
}

const std::vector<host::ActionBinding> *bound(const ActionMenu &menu, std::string_view id) {
    const auto at = std::ranges::find(menu.map(), id, &host::ActionBindings::id);
    return at != menu.map().end() ? &at->list : nullptr;
}

} // namespace

int main() {
    ActionMenu none;
    none.set("no such game", {});
    MHF_CHECK(!none.available() && none.shows_buttons());

    ActionMenu menu;
    menu.set("mhfu", host::parse_action_map("weapon.first=Mouse1|KeyJ@hold,hunt.gather=KeyE"));
    MHF_CHECK(menu.available() && menu.shows_buttons());
    MHF_CHECK(menu.section().options.front() == "Buttons" && menu.section().value == 0);

    // In a quest with the weapon out, it opens on that weapon.
    host::ActionState state;
    state.now = host::when::kQuest | host::when::kDrawn;
    state.weapon = 0;
    for (const auto &a : host::game_actions("mhfu")) {
        if (a.id == "great_sword.overhead") state.weapon = a.weapon;
    }
    menu.open(state);
    overlay::MenuView v = view(menu);
    const overlay::MenuItem *slash = row(v, "Overhead slash, hold to charge");
    MHF_CHECK(slash != nullptr && slash->text == "Left Click  or  J" && slash->detail == "In the game: Triangle");
    if (slash == nullptr) return test::finish("action_menu");
    overlay::Menu shown;
    shown.set(v);
    dump(shown, "weapon");

    // Its bindings are those of All weapons until one changes, which then is the weapon's alone.
    const int id = slash->id;
    menu.handle({Event::Kind::Activated, id});
    v = view(menu);
    MHF_CHECK(row(v, "Remove Left Click") != nullptr && row(v, "Same as All weapons") == nullptr);
    shown.set(v);
    dump(shown, "open");
    const overlay::MenuItem *mode = row(v, "J");
    MHF_CHECK(mode != nullptr && mode->value == 1);
    if (mode != nullptr) menu.handle({Event::Kind::Changed, mode->id, 2});
    MHF_CHECK(menu.take_change() && !menu.take_change() && menu.changed());
    MHF_CHECK(bound(menu, "great_sword.overhead") != nullptr && bound(menu, "great_sword.overhead")->at(1).mode == host::ActionBinding::Mode::Double);
    MHF_CHECK(bound(menu, "weapon.first")->at(1).mode == host::ActionBinding::Mode::Hold);

    host::SdlHost host; // not open yet

    // Removed until none is left: nothing, not All weapons' again. That is a row of its own.
    for (int left = 2; left > 0; --left) menu.handle({Event::Kind::Activated, ActionMenu::kFirstId + 200});
    MHF_CHECK(bound(menu, "great_sword.overhead") != nullptr && bound(menu, "great_sword.overhead")->empty());
    menu.handle({Event::Kind::Activated, id}); // closed
    menu.handle({Event::Kind::Activated, id}); // and opened: with nothing bound it waits for a key
    MHF_CHECK(menu.capturing());
    v = view(menu);
    if (const auto *same = row(v, "Same as All weapons")) menu.handle({Event::Kind::Activated, same->id});
    MHF_CHECK(bound(menu, "great_sword.overhead") == nullptr);

    menu.cancel(host);

    // A new key, pressed in the window.
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    host::HostOptions options;
    options.hidden = true;
    if (host.open(options)) {
        const auto press = [&](SDL_Scancode code) {
            const overlay::MenuView now = view(menu);
            const auto *add = row(now, "New key or button");
            MHF_CHECK(add != nullptr);
            if (add == nullptr) return;
            menu.handle({Event::Kind::Activated, add->id});
            MHF_CHECK(menu.capturing() && !menu.capture(host));
            SDL_Event e{};
            e.type = SDL_EVENT_KEY_DOWN;
            e.key.scancode = code;
            SDL_PushEvent(&e);
            (void)host.poll();
            MHF_CHECK(menu.capture(host) && !menu.capturing());
        };
        (void)menu.take_change();
        press(SDL_SCANCODE_ESCAPE); // gives up
        MHF_CHECK(!menu.take_change());
        press(SDL_SCANCODE_K);
        MHF_CHECK(menu.take_change() && bound(menu, "great_sword.overhead")->size() == 3 && bound(menu, "great_sword.overhead")->back().inputs.front() == "KeyK");
        press(SDL_SCANCODE_K); // there already
        MHF_CHECK(!menu.take_change() && bound(menu, "great_sword.overhead")->size() == 3);
    }
    shown.set(view(menu));
    dump(shown, "added");

    // Every situation has its rows, and none of them two with the same number.
    for (int tab = 1; tab < static_cast<int>(menu.section().options.size()); ++tab) {
        menu.handle({Event::Kind::Changed, menu.section().id, tab});
        MHF_CHECK(!menu.shows_buttons() && !menu.rows().empty());
        std::vector<int> ids;
        for (const auto &r : menu.rows()) {
            if (r.id != 0) ids.push_back(r.id);
        }
        std::ranges::sort(ids);
        MHF_CHECK(std::ranges::adjacent_find(ids) == ids.end());
        overlay::Menu tab_view;
        tab_view.set(view(menu));
        dump(tab_view, "tab" + std::to_string(tab));
    }
    // The layouts, and back to the player's own.
    const std::string mine = host::format_action_map(menu.map());
    const auto layout = [&](int value) {
        const overlay::MenuView now = view(menu);
        const auto *choice = row(now, "Layout");
        MHF_CHECK(choice != nullptr);
        if (choice != nullptr) menu.handle({Event::Kind::Changed, choice->id, value});
        const overlay::MenuView after = view(menu);
        MHF_CHECK(row(after, "Layout") != nullptr && row(after, "Layout")->value == value);
    };
    layout(1);
    MHF_CHECK(menu.take_mouse_layout() && !menu.take_mouse_layout() && bound(menu, "hunt.run")->front().inputs.front() == "ShiftLeft");
    layout(0);
    MHF_CHECK(menu.map().empty() && !menu.take_mouse_layout());
    layout(2);
    MHF_CHECK(host::format_action_map(menu.map()) == mine);

    // An action with nothing asks for a key at once.
    menu.handle({Event::Kind::Changed, menu.section().id, 1});
    v = view(menu);
    menu.handle({Event::Kind::Activated, row(v, "Run")->id});
    MHF_CHECK(menu.capturing());
    shown.set(view(menu));
    dump(shown, "asking");
    menu.cancel(host);

    menu.handle({Event::Kind::Changed, menu.section().id, 0});
    MHF_CHECK(menu.shows_buttons());
    return test::finish("action_menu");
}
