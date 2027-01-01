// Advanced controls: the text the settings keep, and what is pressed for what is held (no game data needed).

#include "host/actions.hpp"
#include "host/game_actions.hpp"
#include "host/touch_buttons.hpp"

#include "check.hpp"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace mhf::host;

constexpr std::uint32_t kTriangle = 1, kCircle = 2, kSquare = 4, kL = 8, kR = 16, kCross = 32;
constexpr ActionInfo kActions[] = {
    {.id = "move", .when = when::kQuest | when::kVillage, .stick_y = -1, .held = true},
    {.id = "gather", .when = when::kSheathed, .buttons = kCircle},
    {.id = "next", .when = when::kQuest, .buttons = kCircle, .with = kL},
    {.id = "draw", .when = when::kSheathed, .buttons = kTriangle},
    {.id = "attack", .when = when::kDrawn, .buttons = kTriangle},
    {.id = "guard", .when = when::kDrawn, .buttons = kR, .held = true},
    {.id = "lance.thrust", .when = when::kDrawn, .weapon = 6, .buttons = kTriangle, .base = "attack"},
    {.id = "previous", .when = when::kDrawn, .buttons = kSquare, .with = kL},
    {.id = "gunlance.reload", .when = when::kDrawn, .weapon = 7, .buttons = kCircle, .with = kR},
    {.id = "confirm", .when = when::kMenu, .buttons = kCross},
    {.id = "chat", .when = when::kQuest | when::kVillage | when::kMenu, .command = "chat"},
};

// The host: what is held by name, in steps of ten milliseconds.
struct Player {
    ActionMapper mapper;
    ActionState state{when::kSheathed, 7};
    std::vector<std::string> held;
    std::uint64_t now = 1'000'000;
    int wheel = 0;

    explicit Player(std::string_view map) { mapper.set(kActions, parse_action_map(map)); }
    ActionOutput step(int count = 1) {
        ActionOutput out;
        for (int i = 0; i < count; ++i) {
            std::vector<int> down;
            for (const std::string &input : mapper.inputs()) {
                down.push_back(input == "WheelDown" ? wheel : std::ranges::count(held, input) > 0 ? 1 : 0);
            }
            wheel = 0;
            now += 10'000;
            out = mapper.update(down, state, now);
        }
        return out;
    }
    std::uint32_t hold(std::initializer_list<std::string> inputs, int count = 1) {
        held = inputs;
        return step(count).buttons;
    }
    bool claimed(std::string_view input) const {
        const auto at = std::ranges::find(mapper.inputs(), input);
        return at != mapper.inputs().end() && mapper.claimed(static_cast<std::size_t>(at - mapper.inputs().begin()));
    }
};

std::size_t weapon_count(std::span<const ActionInfo> actions) {
    std::vector<int> list;
    for (const ActionInfo &a : actions) {
        if (a.weapon != kAnyWeapon && std::ranges::count(list, a.weapon) == 0) list.push_back(a.weapon);
    }
    return list.size();
}

} // namespace

int main() {
    // The text of the settings.
    const auto map = parse_action_map(" gather = KeyE | Mouse4@double , next=ShiftLeft+KeyF@hold|pad.west,move=, =KeyA,bad");
    MHF_CHECK(map.size() == 3);
    MHF_CHECK(map[0].list.size() == 2 && map[0].list[1].mode == ActionBinding::Mode::Double);
    MHF_CHECK(map[1].list[0].inputs == (std::vector<std::string>{"ShiftLeft", "KeyF"}));
    MHF_CHECK(map[2].list.empty());
    MHF_CHECK(format_action_map(map) == "gather=KeyE|Mouse4@double,next=ShiftLeft+KeyF@hold|pad.west,move=");
    MHF_CHECK(parse_action_map(format_action_map(map)) == map);
    MHF_CHECK(parse_bindings("KeyE|KeyE|@hold").size() == 1);

    { // Nothing bound: nothing is pressed, and nothing is taken from the simple bindings.
        Player p("");
        MHF_CHECK(p.mapper.empty() && p.mapper.inputs().empty() && p.hold({"KeyE"}) == 0);
    }
    { // One key, two actions by situation; the key belongs to them only where one exists.
        Player p("gather=KeyE,confirm=KeyE");
        MHF_CHECK(p.hold({"KeyE"}) == kCircle && p.claimed("KeyE"));
        MHF_CHECK(p.hold({"KeyE"}, 50) == kCircle); // for as long as it is held
        p.hold({}, 10);
        p.state.now = when::kDrawn;
        MHF_CHECK(p.hold({"KeyE"}, 5) == 0 && !p.claimed("KeyE"));
        p.hold({}, 10);
        p.state.now = when::kMenu;
        MHF_CHECK(p.hold({"KeyE"}) == kCross);
        p.state.now = when::kSheathed; // the menu closes under the finger: nothing is gathered until a new press
        MHF_CHECK(p.hold({"KeyE"}, 5) == 0 && p.claimed("KeyE"));
        p.hold({});
        MHF_CHECK(p.hold({"KeyE"}) == kCircle);
    }
    { // A tap shorter than a picture of the game is still seen by it.
        Player p("gather=KeyE");
        p.hold({"KeyE"});
        MHF_CHECK(p.hold({}, 5) == kCircle);
        MHF_CHECK(p.hold({}, 5) == 0);
    }
    { // Several bindings for one action, and a longer combination over its parts.
        Player p("gather=KeyE|Mouse4,draw=ShiftLeft+KeyE");
        MHF_CHECK(p.hold({"Mouse4"}) == kCircle);
        p.hold({}, 10);
        p.hold({"ShiftLeft"});
        MHF_CHECK(!p.claimed("ShiftLeft")); // alone it keeps its simple meaning
        MHF_CHECK(p.hold({"ShiftLeft", "KeyE"}, 10) == kTriangle);
    }
    { // Buttons that go with others: L is down first, and everything is let go at the end.
        Player p("next=KeyX");
        MHF_CHECK(p.hold({"KeyX"}) == kL);
        MHF_CHECK(p.hold({"KeyX"}, 8) == kL);
        MHF_CHECK(p.hold({"KeyX"}, 4) == (kL | kCircle));
        MHF_CHECK(p.hold({}, 20) == 0);
    }
    { // A shield that is up already waits for nothing more.
        Player p("guard=ControlLeft,gunlance.reload=KeyG");
        p.state = {when::kDrawn, 7};
        MHF_CHECK(p.hold({"ControlLeft"}, 40) == kR);
        MHF_CHECK(p.hold({"ControlLeft", "KeyG"}, 1) == (kR | kCircle));
    }
    { // The wheel: a press for each step, with a pause between them for the game to see two.
        Player p("next=WheelDown");
        p.wheel = 2;
        int presses = 0;
        std::uint32_t before = 0;
        for (int i = 0; i < 80; ++i) {
            const std::uint32_t now = p.step().buttons;
            if ((now & kCircle) != 0 && (before & kCircle) == 0) ++presses;
            before = now;
        }
        MHF_CHECK(presses == 2 && before == 0);
    }
    { // What the wheel's button goes with stays down between two steps of a turn, but for no other action's sake.
        Player p("previous=WheelDown,attack=Mouse1");
        p.state = {when::kDrawn, 7};
        p.wheel = 1;
        MHF_CHECK(p.step(19).buttons == kL);
        p.wheel = 1;
        MHF_CHECK(p.step(7).buttons == (kL | kSquare));
        MHF_CHECK(p.step(10).buttons == kL);
        MHF_CHECK(p.hold({"Mouse1"}) == kTriangle);
    }
    { // A button on the touch screen: its name says what it does now, and a tap between two looks at it is not lost.
        ActionMapper m;
        m.set(kActions, parse_action_map("attack=touch.attack,gather=touch.gather|KeyE"));
        MHF_CHECK(m.action_of("touch.attack", {when::kSheathed, 7}) == nullptr && m.action_of("touch.gather", {when::kSheathed, 7})->id == "gather");
        MHF_CHECK(m.action_of("touch.attack", {when::kDrawn, 7})->id == "attack");
        TouchButtons buttons;
        buttons.set({"attack", "gather"});
        buttons.label({"", "Gather"});
        MHF_CHECK(buttons.names().size() == 2 && buttons.labels()[1] == "Gather" && buttons.labels()[0].empty());
        buttons.hold(1, true);
        buttons.hold(1, false);
        MHF_CHECK(buttons.take("gather") && !buttons.take("gather") && !buttons.take("attack") && !buttons.take("other"));
        buttons.hold(0, true);
        MHF_CHECK(buttons.take("attack") && buttons.take("attack"));
    }
    { // Drawing the weapon with a button held goes on into the charge; the attack does not start twice.
        Player p("draw=Mouse1,attack=Mouse1");
        MHF_CHECK(p.hold({"Mouse1"}, 3) == kTriangle);
        p.state.now = when::kDrawn;
        MHF_CHECK(p.hold({"Mouse1"}, 30) == kTriangle);
        MHF_CHECK(p.hold({}, 10) == 0);
        MHF_CHECK(p.hold({"Mouse1"}) == kTriangle);
    }
    { // Weapons: their own binding, the common one while they have none, and none at all when it was cleared.
        Player p("attack=Mouse1,gunlance.reload=KeyG");
        p.state = {when::kDrawn, 7};
        MHF_CHECK(p.hold({"KeyG"}, 13) == (kR | kCircle));
        p.hold({}, 20);
        p.state.weapon = 6;
        MHF_CHECK(p.hold({"KeyG"}, 10) == 0);
        MHF_CHECK(p.hold({"Mouse1"}, 10) == kTriangle);
        Player other("lance.thrust=KeyT");
        other.state = {when::kDrawn, 6};
        MHF_CHECK(other.hold({"KeyT"}) == kTriangle);
        other.hold({}, 10);
        other.state.weapon = 7;
        MHF_CHECK(other.hold({"KeyT"}) == 0);
    }
    { // What lasts takes up an input that was already held: walking out of a menu, guarding as the weapon comes out.
        Player p("move=KeyW,guard=ControlLeft");
        p.state.now = when::kMenu;
        p.hold({"KeyW", "ControlLeft"}, 5);
        p.state.now = when::kSheathed;
        MHF_CHECK(p.step().stick_y == -1);
        p.state.now = when::kDrawn;
        MHF_CHECK(p.step(2).buttons == kR);
    }
    { // Hold, double tap and toggle.
        Player p("gather=KeyE@hold,draw=KeyE@double,guard=KeyC@toggle");
        MHF_CHECK(p.hold({"KeyE"}, 10) == 0);
        MHF_CHECK(p.hold({"KeyE"}, 20) == kCircle);
        p.hold({}, 60);
        p.hold({"KeyE"}, 5);
        p.hold({}, 5);
        MHF_CHECK(p.hold({"KeyE"}, 2) == kTriangle);
        p.hold({}, 60);
        p.state.now = when::kDrawn;
        p.hold({"KeyC"}, 3);
        MHF_CHECK(p.hold({}, 50) == kR);
        p.hold({"KeyC"}, 3);
        MHF_CHECK(p.hold({}, 20) == 0);
        p.hold({"KeyC"}, 3);
        p.state.now = when::kMenu; // a menu lets it go
        MHF_CHECK(p.hold({}, 20) == 0);
    }
    { // A command presses nothing and is asked for once per press; the usual key is the player's to give away.
        Player p("chat=KeyT|pad.back");
        MHF_CHECK(p.mapper.commands("chat") && p.mapper.uses("KeyT", p.state) && !p.mapper.uses("KeyY", p.state));
        p.held = {"KeyT"};
        ActionOutput out = p.step();
        MHF_CHECK(out.buttons == 0 && out.commands.size() == 1 && out.commands[0].name == "chat" && !out.commands[0].pad);
        MHF_CHECK(p.step().commands.empty());
        p.hold({}, 30);
        p.held = {"pad.back"};
        out = p.step();
        MHF_CHECK(out.commands.size() == 1 && out.commands[0].pad);
        Player none("chat=");
        MHF_CHECK(none.mapper.commands("chat"));
        Player reload("gunlance.reload=KeyT");
        MHF_CHECK(!reload.mapper.commands("chat") && !reload.mapper.uses("KeyT", reload.state)); // the weapon is away
        reload.state.now = when::kDrawn;
        MHF_CHECK(reload.mapper.uses("KeyT", reload.state));
    }
    { // A weapon's own action comes before the general one, when it stands in for it and when both have the same input.
        Player p("attack=Mouse1,lance.thrust=KeyX,guard=KeyG,gunlance.reload=KeyG");
        p.state = {when::kDrawn, 6};
        MHF_CHECK(p.hold({"Mouse1"}, 3) == 0);
        p.hold({}, 20);
        MHF_CHECK(p.hold({"KeyX"}, 3) == kTriangle);
        p.hold({}, 20);
        MHF_CHECK(p.hold({"KeyG"}, 3) == kR);
        p.hold({}, 20);
        p.state.weapon = 7;
        MHF_CHECK(p.hold({"Mouse1"}, 3) == kTriangle);
        p.hold({}, 20);
        MHF_CHECK(p.hold({"KeyG"}, 12) == (kR | kCircle));
    }
    { // Every weapon draws with its own bindings, or with every weapon's while it has none.
        for (const std::string_view game : {"mhf1", "mhf2", "mhfu", "mhp3", "mhdos", "mh4u", "mh3u", "mh3u_wiiu"}) {
            const auto list = game_actions(game);
            const std::uint32_t draw = std::ranges::find(list, "hunt.draw", &ActionInfo::id)->buttons;
            for (const ActionInfo &own : list) {
                if (own.base != "hunt.draw") continue;
                ActionMapper mapper;
                mapper.set(list, parse_action_map("hunt.draw=KeyI," + std::string(own.id) + "=pad.right_trigger"));
                const auto pressed = [&](std::string_view input, int weapon) {
                    std::vector<int> down(mapper.inputs().size(), 0);
                    const ActionState state{when::kSheathed, weapon};
                    std::uint64_t now = 10'000'000;
                    (void)mapper.update(down, state, now);
                    down[static_cast<std::size_t>(std::ranges::find(mapper.inputs(), input) - mapper.inputs().begin())] = 1;
                    const std::uint32_t buttons = mapper.update(down, state, now += 16'000).buttons;
                    std::ranges::fill(down, 0);
                    for (int i = 0; i < 20; ++i) (void)mapper.update(down, state, now += 16'000);
                    return buttons;
                };
                MHF_CHECK(pressed("pad.right_trigger", own.weapon) == draw && pressed("KeyI", own.weapon) == 0);
                MHF_CHECK(pressed("pad.right_trigger", own.weapon + 100) == 0 && pressed("KeyI", own.weapon + 100) == draw);
            }
            MHF_CHECK(static_cast<std::size_t>(std::ranges::count(list, "hunt.draw", &ActionInfo::base)) == weapon_count(list));
        }
    }
    { // What the games list: each action once, with something to do, a base that exists, and a layout that can be read.
        const auto actions = game_actions("mhfu");
        MHF_CHECK(!actions.empty() && game_actions("none").empty());
        const auto freedom = game_actions("mhf1");
        MHF_CHECK(std::ranges::count(freedom, "weapon", &ActionInfo::tab) == 6 + 6 + 7 + 5 + 4 + 6 + 7 + 7);
        // The hall's chat is the PSP games'.
        for (const std::string_view game : {"mhf1", "mhf2", "mhfu", "mhp3", "mhdos", "mh4u", "mh3u", "mh3u_wiiu"}) {
            MHF_CHECK(std::ranges::count(game_actions(game), "chat", &ActionInfo::command) == (game.starts_with("mhf") || game == "mhp3" ? 1 : 0));
            MHF_CHECK(std::ranges::count(game_actions(game), "wishlist", &ActionInfo::command) == (game == "mhfu" ? 1 : 0));
        }
        const auto weapons = [](std::string_view game) { return weapon_count(game_actions(game)); };
        MHF_CHECK(weapons("mhf1") == 7 && weapons("mhf2") == 11 && weapons("mhfu") == 11 && weapons("mhp3") == 12 && weapons("mhdos") == 11 && weapons("mh4u") == 14 && weapons("mh3u") == 12 && weapons("mh3u_wiiu") == 12);
        const auto find = [](std::string_view game, std::string_view id) { return *std::ranges::find(game_actions(game), id, &ActionInfo::id); };
        MHF_CHECK(find("mhfu", "menu.confirm").buttons == 0x4000 && find("mhp3", "menu.confirm").buttons == 0x2000);
        MHF_CHECK((find("mhdos", "gunlance.reload").buttons & 0xFFFF) == 0 && find("mhdos", "gunlance.reload").with == 0x8000000);
        for (const std::string_view game : {"mhf1", "mhf2", "mhfu", "mhp3", "mhdos", "mh4u", "mh3u", "mh3u_wiiu"}) {
            const auto list = game_actions(game);
            for (const ActionInfo &a : list) {
                MHF_CHECK(std::ranges::count(list, a.id, &ActionInfo::id) == 1);
                MHF_CHECK(!a.tab.empty() && !a.group.empty() && !a.label.empty() && a.when != 0);
                MHF_CHECK(a.buttons != 0 || a.stick_x != 0 || a.stick_y != 0 || !a.command.empty());
                MHF_CHECK(a.base.empty() || (a.weapon != kAnyWeapon && std::ranges::count(list, a.base, &ActionInfo::id) == 1));
                MHF_CHECK(format_bindings(parse_bindings(a.preset)) == a.preset && (!a.preset.empty() || !a.base.empty()));
            }
        }
    }
    return mhf::test::finish("host_actions");
}
