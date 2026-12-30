// The advanced controls in the in-game menu (core/host/action_menu.hpp). With MHF_MENU_DUMP=<folder>, its pictures too.
#include "host/action_menu.hpp"
#include "host/game_actions.hpp"
#include "host/keymap.hpp"
#include "host/padmap.hpp"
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

using Page = overlay::ControlsPage;
using Row = Page::Row;

const host::KeyBindings kKeys;
const host::PadBindings kPad;

std::vector<ActionMenu::Camera> camera(int analog, int mouse) {
    std::vector<ActionMenu::Camera> out;
    const auto add = [&](std::string setting, overlay::MenuItem::Kind kind, int id, int value, int min, int max, int step) {
        overlay::MenuItem i;
        i.kind = kind;
        i.id = id;
        i.value = value;
        i.min = min;
        i.max = max;
        i.step = step;
        out.push_back({std::move(setting), i});
    };
    using Kind = overlay::MenuItem::Kind;
    add("analogCamera", Kind::Toggle, 3000, analog, 0, 1, 1);
    if (analog != 0) add("analogCameraTurnSpeed", Kind::Slider, 3001, 100, 50, 200, 10);
    if (analog != 0) add("analogAimSpeed", Kind::Slider, 3003, 100, 20, 200, 10);
    add("mouseCamera", Kind::Toggle, 3002, mouse, 0, 1, 1);
    return out;
}

ActionMenu::Simple simple(int analog = 1, int mouse = 0) {
    ActionMenu::Simple s;
    s.game = "Monster Hunter Freedom Unite";
    s.keys = &kKeys;
    s.pad = &kPad;
    s.key_base = 40;
    s.pad_base = 70;
    s.restore_keys = 20;
    s.restore_pad = 21;
    s.stick = 22;
    s.camera = camera(analog, mouse);
    return s;
}

overlay::MenuView view(const ActionMenu &menu) {
    overlay::MenuView v;
    v.title = "MHForever";
    v.subtitle = "MH: Freedom Unite";
    v.hint = "Arrows move  |  Enter choose  |  Q E sections  |  Esc back to the game";
    overlay::MenuTab controls{"Controls", {}, ""};
    controls.page = menu.page(simple());
    v.tabs = {{"Game", {}, ""}, {"Audio", {}, ""}, {"Video", {}, ""}, controls};
    return v;
}

// A menu that shows the section, as the games have it.
struct Shown {
    overlay::MenuRenderer renderer{MHF_FONT_DIR};
    overlay::Menu menu;
    Shown() { menu.measure_with(&renderer); }
    void set(const ActionMenu &actions) {
        menu.set(view(actions));
        menu.click_tab(3);
    }
    void dump(const std::string &name) {
        const char *folder = std::getenv("MHF_MENU_DUMP");
        if (folder == nullptr) return;
        std::vector<std::uint32_t> pixels;
        if (!renderer.render(menu.view(), 1920, 1088, pixels, false)) return;
        std::ofstream out(std::string(folder) + "/" + name + ".ppm", std::ios::binary);
        out << "P6\n1920 1088\n255\n";
        for (const std::uint32_t p : pixels) {
            for (int c = 0; c < 3; ++c) out.put(static_cast<char>(p >> (c * 8)));
        }
    }
};

const Row *row(const Page &page, std::string_view label) {
    const auto at = std::ranges::find(page.rows, label, &Row::label);
    return at != page.rows.end() ? &*at : nullptr;
}

const Page::Bind *bind(const Row *row, std::size_t column, std::string_view text) {
    if (row == nullptr || column >= row->cells.size()) return nullptr;
    const auto &binds = row->cells[column].binds;
    const auto at = std::ranges::find(binds, text, &Page::Bind::text);
    return at != binds.end() ? &*at : nullptr;
}

const Page::Choice *choice(const std::vector<Page::Choice> &all, std::string_view label) {
    const auto at = std::ranges::find_if(all, [&](const Page::Choice &c) { return c.label.starts_with(label); });
    return at != all.end() ? &*at : nullptr;
}

const std::vector<host::ActionBinding> *bound(const ActionMenu &menu, std::string_view id) {
    const auto at = std::ranges::find(menu.map(), id, &host::ActionBindings::id);
    return at != menu.map().end() ? &at->list : nullptr;
}

} // namespace

int main() {
    ActionMenu none;
    none.set("no such game", {});
    const auto plain = none.page(simple());
    MHF_CHECK(!none.available() && plain->search_id == 0 && plain->tabs == std::vector<std::string>({"Buttons", "Camera"}) && plain->tab == 0);

    // A PS2 game's choice of the PSP's buttons is with the simple ones, as in the launcher.
    {
        ActionMenu dos;
        dos.set("mhdos", {});
        ActionMenu::Simple s = simple(0);
        overlay::MenuItem psp;
        psp.id = 3010;
        psp.value = 1;
        s.camera.push_back({"pspControls", psp});
        auto page = dos.page(s);
        dos.handle({Event::Kind::Changed, page->tab_id, static_cast<int>(std::ranges::find(page->tabs, "Buttons") - page->tabs.begin())}, s.camera);
        page = dos.page(s);
        const Row *choice = row(*page, "PSP controls");
        MHF_CHECK(choice != nullptr && choice->id == 3010 && choice->value == 1 && choice->control == Row::Control::Switch);
        MHF_CHECK(row(*none.page(s), "PSP controls") != nullptr && row(*plain, "PSP controls") == nullptr);
    }

    ActionMenu menu;
    menu.set("mhfu", host::parse_action_map("weapon.first=Mouse1|KeyJ@hold,hunt.gather=KeyE,hunt.draw=pad.right_trigger"));
    MHF_CHECK(menu.available());
    Shown shown;

    const auto press = [&](int id) { menu.handle({Event::Kind::Activated, id}, camera(1, 0)); };
    const auto change = [&](int id, int value) { menu.handle({Event::Kind::Changed, id, value}, camera(1, 0)); };
    const auto tab = [&](std::string_view name) {
        const auto page = menu.page(simple());
        change(page->tab_id, static_cast<int>(std::ranges::find(page->tabs, name) - page->tabs.begin()));
    };

    // In a quest with the weapon out, it opens on that weapon.
    host::ActionState state;
    state.now = host::when::kDrawn;
    for (const auto &a : host::game_actions("mhfu")) {
        if (a.id == "great_sword.overhead") state.weapon = a.weapon;
    }
    menu.open(state);
    auto page = menu.page(simple());
    MHF_CHECK(page->tabs[static_cast<std::size_t>(page->tab)] == "Weapons" && page->bar == "Great Sword" && page->top_note == "Your own layout");
    constexpr std::string_view kSlash = "Overhead slash, hold to charge";
    const Row *slash = row(*page, kSlash);
    MHF_CHECK(slash != nullptr && slash->detail == "Triangle" && slash->cells.size() == 2);
    // Its bindings are those of All weapons; the simple buttons' are shown while nothing takes them.
    const Page::Bind *click = bind(slash, 0, "Left Click"), *j = bind(slash, 0, "J");
    MHF_CHECK(click != nullptr && click->inherited && click->id != 0 && j != nullptr && j->mode == "hold");
    MHF_CHECK(bind(slash, 1, "\xE2\x96\xB3 \xC2\xB7 Y") != nullptr && bind(slash, 1, "\xE2\x96\xB3 \xC2\xB7 Y")->id == 0);
    if (click == nullptr || j == nullptr) return test::finish("action_menu");
    shown.set(menu);
    shown.dump("weapon");

    // A change is the weapon's alone.
    press(j->id);
    MHF_CHECK(menu.take_change() && !menu.take_change() && menu.changed());
    MHF_CHECK(bound(menu, "great_sword.overhead") != nullptr && bound(menu, "great_sword.overhead")->at(1).mode == host::ActionBinding::Mode::Double);
    MHF_CHECK(bound(menu, "weapon.first")->at(1).mode == host::ActionBinding::Mode::Hold);
    page = menu.page(simple());
    MHF_CHECK(row(*page, kSlash)->link == "Same as All weapons" && page->note.starts_with("J works by a double tap"));
    MHF_CHECK(page->weapons[static_cast<std::size_t>(page->weapon)].changed == 1);

    // Removed until none is left: nothing, not All weapons' again. That is a link of its own.
    for (const char *name : {"Left Click", "J"}) press(bind(row(*menu.page(simple()), kSlash), 0, name)->remove);
    MHF_CHECK(bound(menu, "great_sword.overhead") != nullptr && bound(menu, "great_sword.overhead")->empty());
    press(row(*menu.page(simple()), kSlash)->link_id);
    MHF_CHECK(bound(menu, "great_sword.overhead") == nullptr);

    // A new key, pressed in the window.
    host::SdlHost host;
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    host::HostOptions options;
    options.hidden = true;
    if (host.open(options)) {
        const auto key = [&](SDL_Scancode code) {
            press(row(*menu.page(simple()), kSlash)->cells[0].add);
            MHF_CHECK(menu.capturing() && row(*menu.page(simple()), kSlash)->cells[0].asking == "Press a key or click");
            MHF_CHECK(!menu.capture(host));
            SDL_Event e{};
            e.type = SDL_EVENT_KEY_DOWN;
            e.key.scancode = code;
            SDL_PushEvent(&e);
            (void)host.poll();
            MHF_CHECK(menu.capture(host) && !menu.capturing());
        };
        (void)menu.take_change();
        key(SDL_SCANCODE_ESCAPE); // gives up
        MHF_CHECK(!menu.take_change());
        key(SDL_SCANCODE_K);
        MHF_CHECK(menu.take_change() && bound(menu, "great_sword.overhead")->size() == 3 && bound(menu, "great_sword.overhead")->back().inputs.front() == "KeyK");
        key(SDL_SCANCODE_K); // there already
        MHF_CHECK(!menu.take_change() && bound(menu, "great_sword.overhead")->size() == 3 && menu.page(simple())->note == "K is already there.");
    }

    // To another weapon, and back.
    const std::string before = host::format_action_map(menu.map());
    press(menu.page(simple())->bar_id);
    page = menu.page(simple());
    MHF_CHECK(page->copies.size() == page->weapons.size() - 1 && page->copies.front() == "Every weapon");
    shown.set(menu);
    shown.dump("copy");
    change(page->copy_id, 0);
    MHF_CHECK(menu.page(simple())->copies.empty());
    page = menu.page(simple());
    if (const auto *undo = choice(page->links, "Undo")) press(undo->id);
    MHF_CHECK(host::format_action_map(menu.map()) == before);

    // Every tab has its rows, and none of them two spots with the same id and value. The keys reach all of it.
    const std::vector<std::string> tabs = menu.page(simple())->tabs;
    MHF_CHECK(tabs.size() == 7);
    for (const std::string &name : tabs) {
        tab(name);
        MHF_CHECK(!menu.page(simple())->rows.empty());
        shown.set(menu);
        const overlay::MenuLayout layout = shown.renderer.layout(shown.menu.view());
        std::vector<std::pair<int, int>> ids;
        for (const auto &s : layout.spots) ids.emplace_back(s.id, s.value);
        std::ranges::sort(ids);
        MHF_CHECK(!ids.empty() && std::ranges::adjacent_find(ids) == ids.end());
        for (int i = 0; i < 200; ++i) (void)shown.menu.press(overlay::Menu::Key::Down);
        const auto last = std::ranges::max_element(layout.spots, {}, [](const auto &s) { return s.fixed ? -1e9f : s.rect.y; });
        const overlay::MenuLayout end = shown.renderer.layout(shown.menu.view());
        const auto at = std::ranges::find_if(end.spots, [&](const auto &s) { return s.id == shown.menu.view().page_id && s.value == shown.menu.view().page_value; });
        MHF_CHECK(at != end.spots.end());
        if (at != end.spots.end() && !last->fixed) MHF_CHECK(at->rect.y + end.scroll > last->rect.y + layout.scroll - 60.0f && at->rect.y + at->rect.h < end.content.y + end.content.h + 0.5f);
        shown.dump("end_" + name);
        for (int i = 0; i < 200; ++i) (void)shown.menu.press(overlay::Menu::Key::Up);
        MHF_CHECK(shown.renderer.layout(shown.menu.view()).scroll == 0.0f);
        shown.menu.set_pointer(true);
        shown.dump("tab_" + name);
        shown.menu.set_pointer(false);
    }

    // The mouse: over a thing, a click on it, and a slider dragged past its end.
    tab("Camera");
    MHF_CHECK(menu.page(simple())->game == "MH: Freedom Unite");
    {
        shown.set(menu);
        shown.menu.set_pointer(true);
        overlay::MenuLayout layout = shown.renderer.layout(shown.menu.view());
        (void)shown.menu.scroll(-1, -1, layout);
        for (int i = 0; i < 30; ++i) (void)shown.menu.scroll(-1, -1, shown.renderer.layout(shown.menu.view()));
        layout = shown.renderer.layout(shown.menu.view());
        MHF_CHECK(layout.max_scroll > 0.0f && layout.scroll == layout.max_scroll);
        const auto find = [&](int id) { return std::ranges::find(layout.spots, id, &overlay::MenuLayout::Spot::id); };
        const auto toggle = find(3000), slider = find(3001);
        MHF_CHECK(toggle != layout.spots.end() && slider != layout.spots.end());
        if (toggle != layout.spots.end() && slider != layout.spots.end()) {
            const auto hit = layout.hit(toggle->rect.x + 3.0f, toggle->rect.y + 3.0f);
            shown.menu.hover_spot(hit.index, layout);
            MHF_CHECK(shown.menu.view().page_id == 3000);
            const Event off = shown.menu.click_spot(hit, layout);
            MHF_CHECK(off.kind == Event::Kind::Changed && off.id == 3000 && off.value == 0);
            const Event at = shown.menu.click_spot(layout.hit(slider->rect.x + slider->rect.w * 0.6f, slider->rect.y + 2.0f), layout);
            MHF_CHECK(at.kind == Event::Kind::Changed && at.id == 3001 && at.value == 140 && shown.menu.dragging());
            MHF_CHECK(shown.menu.drag_spot(479.0f, layout).value == 200);
            shown.menu.let_go();
            MHF_CHECK(!shown.menu.dragging() && shown.menu.drag_spot(100.0f, layout).kind == Event::Kind::None);
        }
        shown.menu.set_pointer(false);
    }

    // The camera's options keep the menu's ids; the simple buttons too.
    MHF_CHECK(row(*menu.page(simple()), "Analog camera")->id == 3000 && row(*menu.page(simple()), "Analog camera turn speed")->step == 10);
    MHF_CHECK(row(*menu.page(simple()), "Analog aim speed")->id == 3003 && row(*menu.page(simple(0)), "Mouse camera")->id == 3002);
    tab("Buttons");
    page = menu.page(simple());
    MHF_CHECK(!page->actions && row(*page, "Face buttons")->caps.front().id == 40 && row(*page, "Face buttons")->caps.front().key == "K");
    change(row(*page, "Edit the controls of")->id, 1);
    page = menu.page(simple());
    MHF_CHECK(row(*page, "Shoulders")->caps.front().id == 74 && row(*page, "Analog stick")->options.size() == 3);
    shown.set(menu);
    shown.dump("controller");

    // The search looks in every tab.
    press(page->search_id);
    MHF_CHECK(menu.typing() && menu.type({host::KeyEvent::Kind::Text, "Gather"}));
    page = menu.page(simple());
    MHF_CHECK(page->tab == -1 && row(*page, "Hunting") != nullptr && page->search == "Gather");
    shown.set(menu);
    shown.dump("search");
    MHF_CHECK(menu.type({host::KeyEvent::Kind::Text, "zzz"}) && menu.page(simple())->rows.front().kind == Row::Kind::Empty);
    MHF_CHECK(menu.type({host::KeyEvent::Kind::Escape, ""}) && !menu.typing() && menu.page(simple())->search.empty());

    // The layouts, and back to the player's own.
    const std::string mine = host::format_action_map(menu.map());
    press(choice(menu.page(simple())->layouts, "Keyboard")->id);
    const auto chosen = menu.take_camera();
    MHF_CHECK(chosen && chosen->analog && chosen->mouse && !menu.take_camera() && bound(menu, "hunt.run")->front().inputs.front() == "ShiftLeft");
    press(choice(menu.page(simple())->links, "Undo")->id);
    const auto undone = menu.take_camera();
    MHF_CHECK(undone && undone->analog && !undone->mouse && host::format_action_map(menu.map()) == mine);
    // The mouse's layout leaves the controller's camera as it was.
    menu.handle({Event::Kind::Activated, choice(menu.page(simple(0))->layouts, "Keyboard")->id}, camera(0, 0));
    const auto mouse_only = menu.take_camera();
    MHF_CHECK(mouse_only && !mouse_only->analog && mouse_only->mouse);
    press(choice(menu.page(simple())->links, "Undo")->id);
    (void)menu.take_camera();
    press(choice(menu.page(simple())->layouts, "Original")->id);
    MHF_CHECK(menu.map().empty() && !menu.take_camera() && choice(menu.page(simple())->layouts, "Original")->on && menu.page(simple())->top_note.empty());
    press(choice(menu.page(simple())->layouts, "Keyboard")->id);
    MHF_CHECK(choice(menu.page(simple())->layouts, "Keyboard")->on);

    // An action that waits for a button of the controller.
    tab("Hunting");
    press(row(*menu.page(simple()), "Run")->cells[1].add);
    MHF_CHECK(menu.capturing() && row(*menu.page(simple()), "Run")->cells[1].asking == "Press a button");
    shown.set(menu);
    shown.dump("asking");
    menu.cancel(host);
    MHF_CHECK(!menu.capturing());
    return test::finish("action_menu");
}
