// The in-game menu's settings sections, shown as the launcher's: what they hold, their folds, the keys and the mouse.
// MHF_MENU_DUMP=<folder>: also writes pictures of them (.ppm, 1920x1088) to look at.
#include "overlay/menu.hpp"
#include "check.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace mhf::overlay;
using Kind = MenuItem::Kind;
using Event = Menu::Event;

namespace {

MenuItem item(Kind kind, int id, std::string label, int value = 0, std::string detail = {}) {
    MenuItem i;
    i.kind = kind;
    i.id = id;
    i.label = std::move(label);
    i.value = value;
    i.detail = std::move(detail);
    return i;
}

MenuItem choice(int id, std::string label, std::vector<std::string> options, int value, std::string detail = {}) {
    MenuItem i = item(Kind::Choice, id, std::move(label), value, std::move(detail));
    i.options = std::move(options);
    return i;
}

std::vector<MenuItem> enhancements() {
    MenuItem size = item(Kind::Slider, 13, "Duration", 900, "How long each hit stays visible.");
    size.min = 400;
    size.max = 2000;
    size.step = 100;
    size.unit = " ms";
    MenuItem move = item(Kind::Button, 14, "Move the songs anywhere", 0, "Available after a quest with a hunting horn.");
    move.text = "Move";
    move.enabled = false;
    return {item(Kind::Heading, 1, "Hunting", 0, "2 of 6 on"),
            item(Kind::Toggle, 11, "Sharpness gauge", 1, "Shows how much of the sharpness colour is left, on the blade, in steps of 5%."),
            item(Kind::Toggle, 12, "Damage numbers", 1, "Show damage per hit in solo and online quests."),
            size,
            choice(15, "Hunting horn songs position", {"Next to the sheet", "Top middle", "Under the names", "Bottom left"}, 0, "Position of the song list."),
            move,
            item(Kind::Heading, 2, "Village and hall", 0, "All off"),
            item(Kind::Toggle, 21, "Key quest labels", 0, "The quest counters mark the key quests on their cards."),
            item(Kind::Heading, 3, "Faster start", 0, "All off"),
            item(Kind::Toggle, 31, "Fast transitions", 0, "Shortens the black and loading screens.")};
}

std::vector<MenuItem> video() {
    std::vector<std::string> sizes;
    for (int n = 1; n <= 10; ++n) sizes.push_back(std::to_string(n) + "\xC3\x97");
    MenuItem csv = item(Kind::Button, 48, "Measure frame pacing", 0, "Writes how even the frames are.");
    csv.text = "Measure";
    return {choice(41, "Internal resolution", sizes, 3, "1920 \xC3\x97 1088 (recommended)"),
            choice(42, "Frame rate", {"30", "60", "90", "120", "150", "180"}, 1, "60 fps with interpolated frames."),
            item(Kind::Toggle, 43, "Fullscreen", 0, "Press F11 or Alt+Enter to switch while playing."),
            item(Kind::Toggle, 44, "Widescreen", 1, "Fills wide windows and screens with a wider view."),
            choice(45, "Texture filtering", {"Auto", "Linear", "Nearest"}, 0, "Uses the game's own texture filtering."),
            item(Kind::Heading, 0, "Frame pacing"), csv, item(Kind::Info, 0, "Measured 2 minutes ago.")};
}

MenuView view() {
    MenuView v;
    v.title = "MHForever";
    v.subtitle = "MH: Freedom Unite";
    v.hint = "Arrows move  |  Enter choose  |  Q E sections  |  Esc back to the game";
    MenuTab game{"Game", {item(Kind::Button, 90, "Back to the game", 0, "The game is paused while this menu is open.")}, v.subtitle};
    MenuTab first{"Video", {}, ""}, second{"Enhancements", {}, ""};
    first.page = settings_page("Video", v.subtitle, video());
    second.page = settings_page("Enhancements", v.subtitle, enhancements());
    v.tabs = {game, first, second, {"Controls", {}, ""}, {"Audio", {}, ""}};
    return v;
}

void dump(MenuRenderer &renderer, const Menu &menu, const std::string &name) {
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

} // namespace

int main() {
    MenuRenderer renderer{MHF_FONT_DIR};
    Menu menu;
    menu.measure_with(&renderer);
    menu.set(view());
    menu.click_tab(2);

    const auto spot = [&](int id, int value) {
        const auto layout = renderer.layout(menu.view());
        const auto at = std::ranges::find_if(layout.spots, [&](const auto &s) { return s.id == id && s.value == value; });
        return at != layout.spots.end() ? static_cast<int>(at - layout.spots.begin()) : -1;
    };
    const auto click = [&](int id, int value) {
        menu.set_pointer(true);
        const auto layout = renderer.layout(menu.view());
        MenuLayout::Hit hit;
        hit.kind = MenuLayout::Hit::Kind::Spot;
        hit.index = spot(id, value);
        return menu.click_spot(hit, layout);
    };

    // Closed at first: only the titles can be pressed.
    MHF_CHECK(spot(1, 0) >= 0 && spot(2, 0) >= 0 && spot(3, 0) >= 0 && spot(11, 0) < 0 && spot(21, 1) < 0);
    dump(renderer, menu, "settings-closed");

    // A click opens one, and is no event of the program's; its rows then answer, the unavailable one does not.
    MHF_CHECK(click(1, 0).kind == Event::Kind::None);
    MHF_CHECK(menu.view().unfolded(1) && !menu.view().unfolded(2) && spot(11, 0) >= 0 && spot(21, 1) < 0 && spot(14, 0) < 0);
    dump(renderer, menu, "settings-hunting");
    const Event off = click(11, 0);
    MHF_CHECK(off.kind == Event::Kind::Changed && off.id == 11 && off.value == 0);
    const Event place = click(15, 2);
    MHF_CHECK(place.kind == Event::Kind::Changed && place.id == 15 && place.value == 2);

    // It stays open when the program sets the menu again.
    menu.set(view());
    MHF_CHECK(menu.view().tab == 2 && menu.view().unfolded(1) && spot(11, 0) >= 0);

    // The keys: Enter on a title closes and opens it, down goes into it, right moves a slider by its step.
    menu.set_pointer(false);
    MHF_CHECK(click(1, 0).kind == Event::Kind::None && !menu.view().unfolded(1));
    MHF_CHECK(menu.press(Menu::Key::Accept).kind == Event::Kind::None && menu.view().unfolded(1));
    (void)menu.press(Menu::Key::Down);
    MHF_CHECK(menu.view().page_id == 11);
    const Event toggled = menu.press(Menu::Key::Accept);
    MHF_CHECK(toggled.kind == Event::Kind::Changed && toggled.id == 11 && toggled.value == 0);
    (void)menu.press(Menu::Key::Down);
    (void)menu.press(Menu::Key::Down);
    MHF_CHECK(menu.view().page_id == 13);
    const Event longer = menu.press(Menu::Key::Right);
    MHF_CHECK(longer.kind == Event::Kind::Changed && longer.id == 13 && longer.value == 1000);
    dump(renderer, menu, "settings-keys");

    // Down and Up stop at every setting, also at a switch at the end of its line, after a choice that begins far from it.
    menu.click_tab(1);
    menu.set_pointer(false);
    (void)click(41, 0);
    for (const int id : {42, 43, 44, 45, 48}) {
        (void)menu.press(Menu::Key::Down);
        MHF_CHECK(menu.view().page_id == id);
    }
    for (const int id : {45, 44, 43, 42, 41}) {
        (void)menu.press(Menu::Key::Up);
        MHF_CHECK(menu.view().page_id == id);
    }

    // A button gives its id; a heading without one is only a title.
    menu.click_tab(1);
    dump(renderer, menu, "settings-video");
    const Event measure = click(48, 0);
    MHF_CHECK(measure.kind == Event::Kind::Activated && measure.id == 48);
    const Event wide = click(44, 0);
    MHF_CHECK(wide.kind == Event::Kind::Changed && wide.id == 44 && wide.value == 0);

    return mhf::test::finish("test_settings_page");
}
