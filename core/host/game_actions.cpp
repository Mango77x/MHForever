#include "host/game_actions.hpp"

#include <algorithm>
#include <iterator>
#include <vector>

namespace mhf::host {
namespace {

using namespace when;

// The PSP's buttons as its games read them (sceCtrl).
constexpr std::uint32_t kSelect = 0x1, kStart = 0x8, kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80, kL = 0x100, kR = 0x200,
                        kTriangle = 0x1000, kCircle = 0x2000, kCross = 0x4000, kSquare = 0x8000;

// How long a hunter takes to raise the shield before a move from behind it counts (measured: 0.45 s).
constexpr std::uint16_t kShieldUp = 450;
// And how long L is held before the item window opens and the buttons change the item or the ammunition (0.3 s is not
// enough, 0.4 s is).
constexpr std::uint16_t kWindowOpen = 430;

// Freedom 2's weapon classes, as it and Freedom Unite number them.
constexpr int kGreatSword = 0, kHeavyBowgun = 1, kHammer = 2, kLance = 3, kSwordShield = 4, kLightBowgun = 5, kDualBlades = 6,
              kLongSword = 7, kHuntingHorn = 8, kGunlance = 9, kBow = 10;

// Freedom 2 and Freedom Unite: the same weapons and the same buttons.
constexpr ActionInfo kFreedom2[] = {
    {.id = "move.forward", .tab = "hunt", .group = "Moving", .label = "Forward", .when = kQuest | kVillage, .stick_y = -1, .held = true, .preset = "KeyW"},
    {.id = "move.back", .tab = "hunt", .group = "Moving", .label = "Back", .when = kQuest | kVillage, .stick_y = 1, .held = true, .preset = "KeyS"},
    {.id = "move.left", .tab = "hunt", .group = "Moving", .label = "Left", .when = kQuest | kVillage, .stick_x = -1, .held = true, .preset = "KeyA"},
    {.id = "move.right", .tab = "hunt", .group = "Moving", .label = "Right", .when = kQuest | kVillage, .stick_x = 1, .held = true, .preset = "KeyD"},
    {.id = "hunt.run", .tab = "hunt", .group = "Weapon away", .label = "Run", .when = kSheathed, .buttons = kR, .held = true, .preset = "ShiftLeft"},
    {.id = "hunt.crouch", .tab = "hunt", .group = "Weapon away", .label = "Crouch, or roll while moving", .when = kSheathed, .buttons = kCross, .preset = "Space|ControlLeft"},
    {.id = "hunt.gather", .tab = "hunt", .group = "Weapon away", .label = "Gather, carve and use", .when = kSheathed, .buttons = kCircle, .preset = "KeyE"},

    {.id = "items.use", .tab = "items", .group = "Items", .label = "Use the item", .when = kSheathed, .buttons = kSquare, .preset = "KeyF"},
    {.id = "items.next", .tab = "items", .group = "Items", .label = "Next item", .when = kSheathed, .buttons = kCircle, .with = kL, .with_ms = kWindowOpen, .preset = "WheelDown"},
    {.id = "items.previous", .tab = "items", .group = "Items", .label = "Previous item", .when = kSheathed, .buttons = kSquare, .with = kL, .with_ms = kWindowOpen, .preset = "WheelUp"},
    {.id = "items.menu", .tab = "items", .group = "Menu", .label = "Quest menu", .when = kQuest, .buttons = kStart, .preset = "Tab"},

    {.id = "camera.center", .tab = "camera", .group = "Buttons", .label = "Center behind the hunter", .when = kQuest | kVillage, .buttons = kL, .preset = "Mouse3"},
    {.id = "camera.left", .tab = "camera", .group = "Buttons", .label = "Turn left", .when = kQuest | kVillage, .buttons = kLeft, .held = true, .preset = "ArrowLeft"},
    {.id = "camera.right", .tab = "camera", .group = "Buttons", .label = "Turn right", .when = kQuest | kVillage, .buttons = kRight, .held = true, .preset = "ArrowRight"},
    {.id = "camera.up", .tab = "camera", .group = "Buttons", .label = "Raise", .when = kQuest | kVillage, .buttons = kUp, .held = true, .preset = "ArrowUp"},
    {.id = "camera.down", .tab = "camera", .group = "Buttons", .label = "Lower", .when = kQuest | kVillage, .buttons = kDown, .held = true, .preset = "ArrowDown"},

    {.id = "village.talk", .tab = "village", .group = "Village and hall", .label = "Talk", .when = kVillage, .buttons = kCross, .preset = "KeyE|Mouse1"},
    {.id = "village.use", .tab = "village", .group = "Village and hall", .label = "Enter, depart and use farm spots", .when = kVillage, .buttons = kSquare, .preset = "KeyF"},
    {.id = "village.online", .tab = "village", .group = "Village and hall", .label = "Online Gathering Hall", .when = kVillage, .buttons = kCircle, .preset = "KeyG"},
    {.id = "village.destination", .tab = "village", .group = "Village and hall", .label = "Select a destination", .when = kVillage, .buttons = kTriangle, .preset = "KeyR"},
    {.id = "village.run", .tab = "village", .group = "Village and hall", .label = "Run", .when = kVillage, .buttons = kR, .held = true, .preset = "ShiftLeft"},
    {.id = "village.menu", .tab = "village", .group = "Village and hall", .label = "Menu", .when = kVillage, .buttons = kStart, .preset = "Tab"},

    {.id = "menu.confirm", .tab = "menu", .group = "Menus", .label = "Confirm", .when = kMenu, .buttons = kCross, .preset = "Space|Mouse1"},
    {.id = "menu.back", .tab = "menu", .group = "Menus", .label = "Back", .when = kMenu, .buttons = kCircle, .preset = "Backspace|Mouse2"},
    {.id = "menu.up", .tab = "menu", .group = "Menus", .label = "Up", .when = kMenu, .buttons = kUp, .held = true, .preset = "ArrowUp|KeyW|WheelUp"},
    {.id = "menu.down", .tab = "menu", .group = "Menus", .label = "Down", .when = kMenu, .buttons = kDown, .held = true, .preset = "ArrowDown|KeyS|WheelDown"},
    {.id = "menu.left", .tab = "menu", .group = "Menus", .label = "Left", .when = kMenu, .buttons = kLeft, .held = true, .preset = "ArrowLeft|KeyA"},
    {.id = "menu.right", .tab = "menu", .group = "Menus", .label = "Right", .when = kMenu, .buttons = kRight, .held = true, .preset = "ArrowRight|KeyD"},
    {.id = "menu.previous", .tab = "menu", .group = "Menus", .label = "Previous page", .when = kMenu, .buttons = kL, .preset = "KeyQ"},
    {.id = "menu.next", .tab = "menu", .group = "Menus", .label = "Next page", .when = kMenu, .buttons = kR, .preset = "KeyE"},
    {.id = "menu.square", .tab = "menu", .group = "Menus", .label = "Square", .when = kMenu, .buttons = kSquare, .preset = "KeyF"},
    {.id = "menu.triangle", .tab = "menu", .group = "Menus", .label = "Triangle", .when = kMenu, .buttons = kTriangle, .preset = "KeyR"},
    {.id = "menu.sort", .tab = "menu", .group = "Menus", .label = "Sort items", .when = kMenu, .buttons = kSelect, .preset = "KeyZ"},
    {.id = "menu.start", .tab = "menu", .group = "Menus", .label = "Close the menu", .when = kMenu, .buttons = kStart, .preset = "Tab"},

    // What every weapon starts from.
    {.id = "hunt.draw", .tab = "weapon", .group = "All weapons", .label = "Draw the weapon", .when = kSheathed, .buttons = kTriangle, .preset = "Mouse1"},
    {.id = "weapon.first", .tab = "weapon", .group = "All weapons", .label = "Main attack", .when = kDrawn, .buttons = kTriangle, .preset = "Mouse1"},
    {.id = "weapon.second", .tab = "weapon", .group = "All weapons", .label = "Second attack", .when = kDrawn, .buttons = kCircle, .preset = "Mouse2"},
    {.id = "weapon.third", .tab = "weapon", .group = "All weapons", .label = "Special attack", .when = kDrawn, .buttons = kTriangle | kCircle, .preset = "Mouse4"},
    {.id = "weapon.dodge", .tab = "weapon", .group = "All weapons", .label = "Evade", .when = kDrawn, .buttons = kCross, .preset = "Space"},
    {.id = "weapon.sheathe", .tab = "weapon", .group = "All weapons", .label = "Put the weapon away", .when = kDrawn, .buttons = kSquare, .preset = "KeyR"},

    {.id = "great_sword.overhead", .tab = "weapon", .group = "Great Sword", .label = "Overhead slash, hold to charge", .when = kDrawn, .weapon = kGreatSword, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "great_sword.side", .tab = "weapon", .group = "Great Sword", .label = "Side slash", .when = kDrawn, .weapon = kGreatSword, .buttons = kCircle, .base = "weapon.second"},
    {.id = "great_sword.rising", .tab = "weapon", .group = "Great Sword", .label = "Rising slash", .when = kDrawn, .weapon = kGreatSword, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "great_sword.guard", .tab = "weapon", .group = "Great Sword", .label = "Guard", .when = kDrawn, .weapon = kGreatSword, .buttons = kR, .held = true, .preset = "ControlLeft"},
    {.id = "great_sword.kick", .tab = "weapon", .group = "Great Sword", .label = "Kick", .when = kDrawn, .weapon = kGreatSword, .buttons = kSelect, .preset = "KeyV"},

    {.id = "long_sword.overhead", .tab = "weapon", .group = "Long Sword", .label = "Overhead slash", .when = kDrawn, .weapon = kLongSword, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "long_sword.thrust", .tab = "weapon", .group = "Long Sword", .label = "Thrust", .when = kDrawn, .weapon = kLongSword, .buttons = kCircle, .base = "weapon.second"},
    {.id = "long_sword.sweep", .tab = "weapon", .group = "Long Sword", .label = "Sweeping slash", .when = kDrawn, .weapon = kLongSword, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "long_sword.spirit", .tab = "weapon", .group = "Long Sword", .label = "Spirit Blade", .when = kDrawn, .weapon = kLongSword, .buttons = kR, .preset = "KeyQ"},

    {.id = "sword_shield.slash", .tab = "weapon", .group = "Sword and Shield", .label = "Slash", .when = kDrawn, .weapon = kSwordShield, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "sword_shield.spin", .tab = "weapon", .group = "Sword and Shield", .label = "Spinning slash", .when = kDrawn, .weapon = kSwordShield, .buttons = kCircle, .base = "weapon.second"},
    {.id = "sword_shield.jump", .tab = "weapon", .group = "Sword and Shield", .label = "Jumping slash", .when = kDrawn, .weapon = kSwordShield, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "sword_shield.guard", .tab = "weapon", .group = "Sword and Shield", .label = "Guard", .when = kDrawn, .weapon = kSwordShield, .buttons = kR, .held = true, .preset = "ControlLeft"},
    {.id = "sword_shield.guard_attack", .tab = "weapon", .group = "Sword and Shield", .label = "Guard attack", .when = kDrawn, .weapon = kSwordShield, .buttons = kCircle, .with = kR, .with_ms = kShieldUp, .preset = "KeyG"},
    {.id = "sword_shield.item", .tab = "weapon", .group = "Sword and Shield", .label = "Use an item with the sword out", .when = kDrawn, .weapon = kSwordShield, .buttons = kSquare, .with = kR, .preset = "KeyF"},

    {.id = "dual_blades.slash", .tab = "weapon", .group = "Dual Blades", .label = "Slash", .when = kDrawn, .weapon = kDualBlades, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "dual_blades.spin", .tab = "weapon", .group = "Dual Blades", .label = "Spinning slash", .when = kDrawn, .weapon = kDualBlades, .buttons = kCircle, .base = "weapon.second"},
    {.id = "dual_blades.dance", .tab = "weapon", .group = "Dual Blades", .label = "Thrust, or the dance in demon mode", .when = kDrawn, .weapon = kDualBlades, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "dual_blades.demon", .tab = "weapon", .group = "Dual Blades", .label = "Demon mode", .when = kDrawn, .weapon = kDualBlades, .buttons = kR, .preset = "KeyQ"},

    {.id = "hammer.smash", .tab = "weapon", .group = "Hammer", .label = "Overhead smash", .when = kDrawn, .weapon = kHammer, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "hammer.side", .tab = "weapon", .group = "Hammer", .label = "Side smash", .when = kDrawn, .weapon = kHammer, .buttons = kCircle, .base = "weapon.second"},
    {.id = "hammer.charge", .tab = "weapon", .group = "Hammer", .label = "Charge", .when = kDrawn, .weapon = kHammer, .buttons = kR, .held = true, .preset = "ControlLeft|Mouse5"},

    {.id = "hunting_horn.first", .tab = "weapon", .group = "Hunting Horn", .label = "Swing", .when = kDrawn, .weapon = kHuntingHorn, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "hunting_horn.second", .tab = "weapon", .group = "Hunting Horn", .label = "Poke", .when = kDrawn, .weapon = kHuntingHorn, .buttons = kCircle, .base = "weapon.second"},
    {.id = "hunting_horn.third", .tab = "weapon", .group = "Hunting Horn", .label = "Overhead smash", .when = kDrawn, .weapon = kHuntingHorn, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "hunting_horn.recital", .tab = "weapon", .group = "Hunting Horn", .label = "Recital", .when = kDrawn, .weapon = kHuntingHorn, .buttons = kR, .preset = "KeyQ"},

    {.id = "lance.middle", .tab = "weapon", .group = "Lance", .label = "Middle thrust", .when = kDrawn, .weapon = kLance, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "lance.high", .tab = "weapon", .group = "Lance", .label = "High thrust", .when = kDrawn, .weapon = kLance, .buttons = kCircle, .base = "weapon.second"},
    {.id = "lance.charge", .tab = "weapon", .group = "Lance", .label = "Charge", .when = kDrawn, .weapon = kLance, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "lance.guard", .tab = "weapon", .group = "Lance", .label = "Guard", .when = kDrawn, .weapon = kLance, .buttons = kR, .held = true, .preset = "ControlLeft"},
    {.id = "lance.guard_thrust", .tab = "weapon", .group = "Lance", .label = "Guard thrust", .when = kDrawn, .weapon = kLance, .buttons = kTriangle, .with = kR, .with_ms = kShieldUp, .preset = "KeyG"},

    {.id = "gunlance.thrust", .tab = "weapon", .group = "Gunlance", .label = "Thrust", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "gunlance.shell", .tab = "weapon", .group = "Gunlance", .label = "Shell", .when = kDrawn, .weapon = kGunlance, .buttons = kCircle, .base = "weapon.second"},
    {.id = "gunlance.upswing", .tab = "weapon", .group = "Gunlance", .label = "Upward swing", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "gunlance.guard", .tab = "weapon", .group = "Gunlance", .label = "Guard", .when = kDrawn, .weapon = kGunlance, .buttons = kR, .held = true, .preset = "ControlLeft"},
    {.id = "gunlance.guard_thrust", .tab = "weapon", .group = "Gunlance", .label = "Guard thrust", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle, .with = kR, .with_ms = kShieldUp, .preset = "KeyF"},
    {.id = "gunlance.reload", .tab = "weapon", .group = "Gunlance", .label = "Reload", .when = kDrawn, .weapon = kGunlance, .buttons = kCircle, .with = kR, .with_ms = kShieldUp, .preset = "KeyG"},
    {.id = "gunlance.wyvern_fire", .tab = "weapon", .group = "Gunlance", .label = "Wyvern's Fire", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle | kCircle, .with = kR, .with_ms = kShieldUp, .preset = "KeyX"},

    {.id = "light_bowgun.fire", .tab = "weapon", .group = "Light Bowgun", .label = "Fire", .when = kDrawn, .weapon = kLightBowgun, .buttons = kCircle, .preset = "Mouse1"},
    {.id = "light_bowgun.scope", .tab = "weapon", .group = "Light Bowgun", .label = "Scope", .when = kDrawn, .weapon = kLightBowgun, .buttons = kR, .preset = "Mouse2"},
    {.id = "light_bowgun.reload", .tab = "weapon", .group = "Light Bowgun", .label = "Reload", .when = kDrawn, .weapon = kLightBowgun, .buttons = kTriangle, .preset = "KeyG"},
    {.id = "light_bowgun.melee", .tab = "weapon", .group = "Light Bowgun", .label = "Melee", .when = kDrawn, .weapon = kLightBowgun, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "light_bowgun.next", .tab = "weapon", .group = "Light Bowgun", .label = "Next ammo", .when = kDrawn, .weapon = kLightBowgun, .buttons = kCross, .with = kL, .with_ms = kWindowOpen, .preset = "WheelDown"},
    {.id = "light_bowgun.previous", .tab = "weapon", .group = "Light Bowgun", .label = "Previous ammo", .when = kDrawn, .weapon = kLightBowgun, .buttons = kTriangle, .with = kL, .with_ms = kWindowOpen, .preset = "WheelUp"},

    {.id = "heavy_bowgun.fire", .tab = "weapon", .group = "Heavy Bowgun", .label = "Fire", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kCircle, .preset = "Mouse1"},
    {.id = "heavy_bowgun.scope", .tab = "weapon", .group = "Heavy Bowgun", .label = "Scope", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kR, .preset = "Mouse2"},
    {.id = "heavy_bowgun.reload", .tab = "weapon", .group = "Heavy Bowgun", .label = "Reload", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kTriangle, .preset = "KeyG"},
    {.id = "heavy_bowgun.melee", .tab = "weapon", .group = "Heavy Bowgun", .label = "Melee", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "heavy_bowgun.next", .tab = "weapon", .group = "Heavy Bowgun", .label = "Next ammo", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kCross, .with = kL, .with_ms = kWindowOpen, .preset = "WheelDown"},
    {.id = "heavy_bowgun.previous", .tab = "weapon", .group = "Heavy Bowgun", .label = "Previous ammo", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kTriangle, .with = kL, .with_ms = kWindowOpen, .preset = "WheelUp"},

    {.id = "bow.shoot", .tab = "weapon", .group = "Bow", .label = "Charge and shoot", .when = kDrawn, .weapon = kBow, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "bow.aim", .tab = "weapon", .group = "Bow", .label = "Aim", .when = kDrawn, .weapon = kBow, .buttons = kR, .held = true, .preset = "Mouse2"},
    {.id = "bow.melee", .tab = "weapon", .group = "Bow", .label = "Melee", .when = kDrawn, .weapon = kBow, .buttons = kCircle, .preset = "KeyV"},
    {.id = "bow.coat", .tab = "weapon", .group = "Bow", .label = "Apply the coating", .when = kDrawn, .weapon = kBow, .buttons = kTriangle | kCircle, .preset = "KeyG"},
    {.id = "bow.next", .tab = "weapon", .group = "Bow", .label = "Next coating", .when = kDrawn, .weapon = kBow, .buttons = kCross, .with = kL, .with_ms = kWindowOpen, .preset = "WheelDown"},
    {.id = "bow.previous", .tab = "weapon", .group = "Bow", .label = "Previous coating", .when = kDrawn, .weapon = kBow, .buttons = kTriangle, .with = kL, .with_ms = kWindowOpen, .preset = "WheelUp"},

    // The PSP games' hall chat: the last one. Its key while the player's bindings leave it out: T (core/host/sdl_host.cpp).
    {.id = "online.chat", .tab = "village", .group = "Online", .label = "Hall chat", .when = kQuest | kVillage | kMenu, .preset = "KeyT", .command = "chat"},
};

// Every weapon draws with bindings of its own, or with those of "Draw the weapon" while it has none: the bow may come out
// with the button that aims it, and the great sword with the one that charges it. First among the weapon's actions.
constexpr std::string_view kDraws[] = {"great_sword.draw", "long_sword.draw", "sword_shield.draw", "dual_blades.draw", "hammer.draw",
                                       "hunting_horn.draw", "lance.draw", "gunlance.draw", "switch_axe.draw", "insect_glaive.draw",
                                       "charge_blade.draw", "light_bowgun.draw", "heavy_bowgun.draw", "bow.draw"};
std::vector<ActionInfo> with_draws(std::span<const ActionInfo> actions) {
    const ActionInfo general = *std::ranges::find(actions, "hunt.draw", &ActionInfo::id);
    std::vector<ActionInfo> out;
    int last = kAnyWeapon;
    for (const ActionInfo &a : actions) {
        if (a.weapon != last && a.weapon != kAnyWeapon) {
            const std::string_view weapon = a.id.substr(0, a.id.find('.') + 1);
            const auto id = std::ranges::find_if(kDraws, [&](std::string_view d) { return d.starts_with(weapon); });
            if (id != std::end(kDraws)) {
                ActionInfo draw = general;
                draw.id = *id;
                draw.group = a.group;
                draw.weapon = a.weapon;
                draw.base = general.id;
                draw.preset = {};
                out.push_back(draw);
            }
        }
        last = a.weapon;
        out.push_back(a);
    }
    return out;
}

// Freedom: Freedom 2's without the four weapons that came with it (they are numbered last), nor the great sword's charge.
std::vector<ActionInfo> freedom_actions() {
    std::vector<ActionInfo> out;
    for (ActionInfo action : kFreedom2) {
        if (action.weapon >= kLongSword) continue;
        if (action.id == "great_sword.overhead") action.label = "Overhead slash";
        out.push_back(action);
    }
    return out;
}

// An action of one weapon, drawn.
constexpr ActionInfo weapon(int weapon, std::string_view name, std::string_view id, std::string_view label, std::uint32_t buttons,
                            std::string_view preset) {
    ActionInfo a{.id = id, .tab = "weapon", .group = name, .label = label, .when = kDrawn, .weapon = weapon, .buttons = buttons};
    if (preset.starts_with("weapon.")) a.base = preset;
    else a.preset = preset;
    return a;
}
constexpr ActionInfo held(ActionInfo a) {
    a.held = true;
    return a;
}
// From behind the shield, or with another button first.
constexpr ActionInfo with(std::uint32_t first, ActionInfo a, std::uint16_t ms = kShieldUp) {
    a.with = first;
    a.with_ms = ms;
    return a;
}
constexpr std::string_view kFirst = "weapon.first", kSecond = "weapon.second", kThird = "weapon.third";

// Portable 3rd numbers its weapons anew, and in the village and its menus Circle confirms and Cross goes back.
namespace p3rd {
constexpr int kGreatSword = 0, kSwordShield = 1, kHammer = 2, kLance = 3, kHeavyBowgun = 4, kLightBowgun = 6, kLongSword = 7,
              kSwitchAxe = 8, kGunlance = 9, kBow = 10, kDualBlades = 11, kHuntingHorn = 12;
constexpr std::string_view GS = "Great Sword", LS = "Long Sword", SnS = "Sword and Shield", DB = "Dual Blades", HM = "Hammer",
                           HH = "Hunting Horn", LA = "Lance", GL = "Gunlance", SA = "Switch Axe", LBG = "Light Bowgun",
                           HBG = "Heavy Bowgun", BO = "Bow";
constexpr std::uint32_t kBoth = kTriangle | kCircle;

constexpr ActionInfo kWeapons[] = {
    weapon(kGreatSword, GS, "great_sword.overhead", "Overhead slash, hold to charge", kTriangle, kFirst),
    weapon(kGreatSword, GS, "great_sword.side", "Wide slash", kCircle, kSecond),
    weapon(kGreatSword, GS, "great_sword.rising", "Rising slash", kBoth, kThird),
    held(weapon(kGreatSword, GS, "great_sword.guard", "Guard", kR, "ControlLeft")),
    weapon(kGreatSword, GS, "great_sword.kick", "Kick", kSelect, "KeyV"),

    weapon(kLongSword, LS, "long_sword.overhead", "Overhead slash", kTriangle, kFirst),
    weapon(kLongSword, LS, "long_sword.thrust", "Thrust", kCircle, kSecond),
    weapon(kLongSword, LS, "long_sword.sweep", "Fade slash", kBoth, kThird),
    weapon(kLongSword, LS, "long_sword.spirit", "Spirit Blade", kR, "KeyQ"),

    weapon(kSwordShield, SnS, "sword_shield.slash", "Chop", kTriangle, kFirst),
    weapon(kSwordShield, SnS, "sword_shield.side", "Side slash", kCircle, kSecond),
    weapon(kSwordShield, SnS, "sword_shield.jump", "Advancing slash", kBoth, kThird),
    held(weapon(kSwordShield, SnS, "sword_shield.guard", "Guard", kR, "ControlLeft")),
    with(kR, weapon(kSwordShield, SnS, "sword_shield.rising", "Rising slash", kTriangle, "KeyG")),
    with(kR, weapon(kSwordShield, SnS, "sword_shield.guard_attack", "Guard attack", kCircle, "KeyX")),
    weapon(kSwordShield, SnS, "sword_shield.shield", "Shield attack", kSelect, "KeyV"),
    with(kR, weapon(kSwordShield, SnS, "sword_shield.item", "Use an item with the sword out", kSquare, "KeyF")),

    weapon(kDualBlades, DB, "dual_blades.slash", "Slash", kTriangle, kFirst),
    weapon(kDualBlades, DB, "dual_blades.spin", "Spinning slash", kCircle, kSecond),
    weapon(kDualBlades, DB, "dual_blades.dance", "Thrust, or the dance in demon mode", kBoth, kThird),
    weapon(kDualBlades, DB, "dual_blades.demon", "Demon mode", kR, "KeyQ"),

    weapon(kHammer, HM, "hammer.smash", "Overhead smash", kTriangle, kFirst),
    weapon(kHammer, HM, "hammer.side", "Side smash", kCircle, kSecond),
    held(weapon(kHammer, HM, "hammer.charge", "Charge", kR, "ControlLeft|Mouse5")),

    weapon(kHuntingHorn, HH, "hunting_horn.first", "Left swing", kTriangle, kFirst),
    weapon(kHuntingHorn, HH, "hunting_horn.second", "Right swing", kCircle, kSecond),
    weapon(kHuntingHorn, HH, "hunting_horn.third", "Backwards strike", kBoth, kThird),
    weapon(kHuntingHorn, HH, "hunting_horn.stab", "Hilt stab", kSelect, "KeyV"),
    weapon(kHuntingHorn, HH, "hunting_horn.recital", "Recital", kR, "KeyQ"),

    weapon(kLance, LA, "lance.middle", "Middle thrust", kTriangle, kFirst),
    weapon(kLance, LA, "lance.high", "High thrust", kCircle, kSecond),
    weapon(kLance, LA, "lance.sweep", "Wide sweep", kBoth, kThird),
    held(weapon(kLance, LA, "lance.guard", "Guard", kR, "ControlLeft")),
    with(kR, weapon(kLance, LA, "lance.guard_thrust", "Guard thrust", kTriangle, "KeyG")),
    with(kR, weapon(kLance, LA, "lance.counter", "Counter thrust", kCircle, "KeyX")),
    with(kR, weapon(kLance, LA, "lance.charge", "Charge", kBoth, "KeyV")),

    weapon(kGunlance, GL, "gunlance.thrust", "Thrust", kTriangle, kFirst),
    weapon(kGunlance, GL, "gunlance.shell", "Shell", kCircle, kSecond),
    weapon(kGunlance, GL, "gunlance.upswing", "Rising slash", kBoth, kThird),
    held(weapon(kGunlance, GL, "gunlance.guard", "Guard", kR, "ControlLeft")),
    with(kR, weapon(kGunlance, GL, "gunlance.guard_thrust", "Guard thrust", kTriangle, "KeyF")),
    with(kR, weapon(kGunlance, GL, "gunlance.reload", "Reload", kCircle, "KeyG")),
    with(kR, weapon(kGunlance, GL, "gunlance.wyvern_fire", "Wyvern's Fire", kBoth, "KeyX")),

    weapon(kSwitchAxe, SA, "switch_axe.first", "Main attack", kTriangle, kFirst),
    weapon(kSwitchAxe, SA, "switch_axe.second", "Second attack", kCircle, kSecond),
    weapon(kSwitchAxe, SA, "switch_axe.third", "Special attack, or the discharge as a sword", kBoth, kThird),
    weapon(kSwitchAxe, SA, "switch_axe.morph", "Change between axe and sword", kR, "KeyQ"),

    weapon(kLightBowgun, LBG, "light_bowgun.fire", "Fire", kCircle, "Mouse1"),
    held(weapon(kLightBowgun, LBG, "light_bowgun.scope", "Aim", kR, "Mouse2")),
    weapon(kLightBowgun, LBG, "light_bowgun.reload", "Reload", kTriangle, "KeyG"),
    weapon(kLightBowgun, LBG, "light_bowgun.melee", "Melee", kSelect, "KeyV"),
    with(kL, weapon(kLightBowgun, LBG, "light_bowgun.next", "Next ammo", kCross, "WheelDown"), kWindowOpen),
    with(kL, weapon(kLightBowgun, LBG, "light_bowgun.previous", "Previous ammo", kTriangle, "WheelUp"), kWindowOpen),

    weapon(kHeavyBowgun, HBG, "heavy_bowgun.fire", "Fire", kCircle, "Mouse1"),
    held(weapon(kHeavyBowgun, HBG, "heavy_bowgun.scope", "Aim", kR, "Mouse2")),
    weapon(kHeavyBowgun, HBG, "heavy_bowgun.reload", "Reload", kTriangle, "KeyG"),
    weapon(kHeavyBowgun, HBG, "heavy_bowgun.siege", "Crouching fire", kBoth, kThird),
    weapon(kHeavyBowgun, HBG, "heavy_bowgun.melee", "Melee", kSelect, "KeyV"),
    with(kL, weapon(kHeavyBowgun, HBG, "heavy_bowgun.next", "Next ammo", kCross, "WheelDown"), kWindowOpen),
    with(kL, weapon(kHeavyBowgun, HBG, "heavy_bowgun.previous", "Previous ammo", kTriangle, "WheelUp"), kWindowOpen),

    weapon(kBow, BO, "bow.shoot", "Charge and shoot", kTriangle, kFirst),
    held(weapon(kBow, BO, "bow.aim", "Aim", kR, "Mouse2")),
    weapon(kBow, BO, "bow.melee", "Melee, or an arc shot while charging", kCircle, "KeyV"),
    weapon(kBow, BO, "bow.coat", "Apply the coating", kBoth, "KeyG"),
    with(kL, weapon(kBow, BO, "bow.next", "Next coating", kCross, "WheelDown"), kWindowOpen),
    with(kL, weapon(kBow, BO, "bow.previous", "Previous coating", kTriangle, "WheelUp"), kWindowOpen),
};

std::vector<ActionInfo> actions() {
    std::vector<ActionInfo> out;
    for (ActionInfo a : kFreedom2) {
        if (a.weapon != kAnyWeapon) continue;
        if (a.id == "village.talk") a.buttons = kCircle;
        else if (a.id == "village.online") a.buttons = kCross;
        else if (a.id == "menu.confirm") a.buttons = kCircle;
        else if (a.id == "menu.back") a.buttons = kCross;
        out.push_back(a);
    }
    out.insert(out.end(), std::begin(kWeapons), std::end(kWeapons));
    return out;
}
} // namespace p3rd

// Dos, on the PlayStation 2. Its hunter attacks with the right stick, or with Triangle and Circle under the PSP-style
// controls: what is for the hunter goes in the high half of `buttons`, past both (games/mhdos/host/controls.cpp). There
// the D-pad is the right stick, L1 asks for the chat and L2 changes the map.
namespace dos {
constexpr std::uint32_t kL2 = 0x100, kL1 = 0x400, kR1 = 0x800;
constexpr std::uint32_t hunter(std::uint32_t buttons) { return buttons << 16; }
constexpr std::uint32_t kAimUp = hunter(kUp), kAimDown = hunter(kDown), kAimLeft = hunter(kLeft), kAimRight = hunter(kRight),
                        kClick = hunter(0x4), kGuard = hunter(kR1), kChat = hunter(kL1), kMap = hunter(kL2);

constexpr ActionInfo kWeapons[] = {
    weapon(kGreatSword, "Great Sword", "great_sword.overhead", "Overhead slash, hold to charge", kAimDown, kFirst),
    weapon(kGreatSword, "Great Sword", "great_sword.side", "Side slash", kAimLeft, kSecond),
    weapon(kGreatSword, "Great Sword", "great_sword.rising", "Rising slash", kAimRight, kThird),
    held(weapon(kGreatSword, "Great Sword", "great_sword.guard", "Guard", kGuard, "ControlLeft")),
    weapon(kGreatSword, "Great Sword", "great_sword.kick", "Kick", kClick, "KeyV"),

    weapon(kLongSword, "Long Sword", "long_sword.overhead", "Overhead slash", kAimUp, kFirst),
    weapon(kLongSword, "Long Sword", "long_sword.thrust", "Thrust", kClick, kSecond),
    weapon(kLongSword, "Long Sword", "long_sword.sweep", "Fade slash", kAimDown, kThird),
    weapon(kLongSword, "Long Sword", "long_sword.spirit", "Spirit Blade", kGuard, "KeyQ"),

    weapon(kSwordShield, "Sword and Shield", "sword_shield.slash", "Slash", kAimUp, kFirst),
    weapon(kSwordShield, "Sword and Shield", "sword_shield.spin", "Round slash", kAimRight, kSecond),
    weapon(kSwordShield, "Sword and Shield", "sword_shield.jump", "Jumping slash", kAimDown, kThird),
    weapon(kSwordShield, "Sword and Shield", "sword_shield.rising", "Rising slash", kClick, "KeyV"),
    held(weapon(kSwordShield, "Sword and Shield", "sword_shield.guard", "Guard", kGuard, "ControlLeft")),
    with(kGuard, weapon(kSwordShield, "Sword and Shield", "sword_shield.guard_attack", "Guard attack", kAimUp, "KeyG")),
    weapon(kSwordShield, "Sword and Shield", "sword_shield.item", "Use an item with the sword out", hunter(kSquare), "KeyF"),

    weapon(kDualBlades, "Dual Blades", "dual_blades.slash", "Slash", kAimUp, kFirst),
    weapon(kDualBlades, "Dual Blades", "dual_blades.spin", "Spinning slash to the right", kAimRight, kSecond),
    weapon(kDualBlades, "Dual Blades", "dual_blades.spin_left", "Spinning slash to the left", kAimLeft, "Mouse5"),
    weapon(kDualBlades, "Dual Blades", "dual_blades.dance", "Thrust, or the dance in demon mode", kAimDown, kThird),
    weapon(kDualBlades, "Dual Blades", "dual_blades.demon", "Demon mode", kGuard, "KeyQ"),

    weapon(kHammer, "Hammer", "hammer.smash", "Overhead smash", kAimUp, kFirst),
    weapon(kHammer, "Hammer", "hammer.side", "Side smash", kAimDown, kSecond),
    held(weapon(kHammer, "Hammer", "hammer.charge", "Charge", kGuard, "ControlLeft|Mouse5")),

    weapon(kHuntingHorn, "Hunting Horn", "hunting_horn.first", "Swing", kAimLeft, kFirst),
    weapon(kHuntingHorn, "Hunting Horn", "hunting_horn.second", "Poke", kAimDown, kSecond),
    weapon(kHuntingHorn, "Hunting Horn", "hunting_horn.third", "Overhead smash", kAimUp, kThird),
    weapon(kHuntingHorn, "Hunting Horn", "hunting_horn.recital", "Recital", kGuard, "KeyQ"),

    weapon(kLance, "Lance", "lance.middle", "Middle thrust", kAimUp, kFirst),
    weapon(kLance, "Lance", "lance.high", "High thrust", kAimDown, kSecond),
    weapon(kLance, "Lance", "lance.charge", "Charge", kClick, kThird),
    held(weapon(kLance, "Lance", "lance.guard", "Guard", kGuard, "ControlLeft")),
    with(kGuard, weapon(kLance, "Lance", "lance.guard_thrust", "Guard thrust", kAimUp, "KeyG")),

    weapon(kGunlance, "Gunlance", "gunlance.thrust", "Thrust", kAimUp, kFirst),
    weapon(kGunlance, "Gunlance", "gunlance.shell", "Shell", kClick, kSecond),
    weapon(kGunlance, "Gunlance", "gunlance.upswing", "Upward swing", kAimDown, kThird),
    held(weapon(kGunlance, "Gunlance", "gunlance.guard", "Guard", kGuard, "ControlLeft")),
    with(kGuard, weapon(kGunlance, "Gunlance", "gunlance.guard_thrust", "Guard thrust", kAimUp, "KeyF")),
    with(kGuard, weapon(kGunlance, "Gunlance", "gunlance.reload", "Reload", kAimDown, "KeyG")),
    with(kGuard, weapon(kGunlance, "Gunlance", "gunlance.wyvern_fire", "Wyvern's Fire", kClick, "KeyX")),

    weapon(kLightBowgun, "Light Bowgun", "light_bowgun.fire", "Fire", kClick, "Mouse1"),
    weapon(kLightBowgun, "Light Bowgun", "light_bowgun.scope", "Scope", kGuard, "Mouse2"),
    weapon(kLightBowgun, "Light Bowgun", "light_bowgun.reload", "Reload", kAimDown, "KeyG"),
    weapon(kLightBowgun, "Light Bowgun", "light_bowgun.melee", "Melee", kAimUp, kThird),
    with(kL2, weapon(kLightBowgun, "Light Bowgun", "light_bowgun.next", "Next ammo", kCross, "WheelDown"), 100),
    with(kL2, weapon(kLightBowgun, "Light Bowgun", "light_bowgun.previous", "Previous ammo", kTriangle, "WheelUp"), 100),

    weapon(kHeavyBowgun, "Heavy Bowgun", "heavy_bowgun.fire", "Fire", kClick, "Mouse1"),
    weapon(kHeavyBowgun, "Heavy Bowgun", "heavy_bowgun.scope", "Scope", kGuard, "Mouse2"),
    weapon(kHeavyBowgun, "Heavy Bowgun", "heavy_bowgun.reload", "Reload", kAimDown, "KeyG"),
    weapon(kHeavyBowgun, "Heavy Bowgun", "heavy_bowgun.melee", "Melee", kAimUp, kThird),
    with(kL2, weapon(kHeavyBowgun, "Heavy Bowgun", "heavy_bowgun.next", "Next ammo", kCross, "WheelDown"), 100),
    with(kL2, weapon(kHeavyBowgun, "Heavy Bowgun", "heavy_bowgun.previous", "Previous ammo", kTriangle, "WheelUp"), 100),

    weapon(kBow, "Bow", "bow.shoot", "Charge and shoot", kAimDown, kFirst),
    held(weapon(kBow, "Bow", "bow.aim", "Aim", kGuard, "Mouse2")),
    weapon(kBow, "Bow", "bow.melee", "Melee", kAimUp, "KeyV"),
    weapon(kBow, "Bow", "bow.coat", "Apply the coating", kClick, "KeyG"),
    with(kL2, weapon(kBow, "Bow", "bow.next", "Next coating", kCross, "WheelDown"), 100),
    with(kL2, weapon(kBow, "Bow", "bow.previous", "Previous coating", kTriangle, "WheelUp"), 100),
};

std::vector<ActionInfo> actions() {
    // Freedom 2's, with this pad's buttons.
    struct Change { std::string_view id; std::uint32_t buttons, with; };
    constexpr Change kChanges[] = {
        {"hunt.run", kR1, 0}, {"village.run", kR1, 0}, {"hunt.draw", kAimUp, 0},
        {"items.next", kCircle, kL2}, {"items.previous", kSquare, kL2},
        {"camera.center", kL1, 0}, {"village.talk", kCircle, 0},
        {"menu.confirm", kCircle, 0}, {"menu.back", kCross, 0}, {"menu.previous", kL1, 0}, {"menu.next", kR1, 0},
        {"weapon.first", kAimUp, 0}, {"weapon.second", kAimDown, 0}, {"weapon.third", kAimUp, 0},
        {"weapon.dodge", hunter(kCross), 0}, {"weapon.sheathe", hunter(kCircle), 0},
    };
    std::vector<ActionInfo> out;
    for (ActionInfo a : kFreedom2) {
        if (a.weapon != kAnyWeapon || !a.command.empty()) continue;
        if (a.id == "village.use" || a.id == "village.online" || a.id == "village.destination") continue;
        for (const Change &c : kChanges) {
            if (c.id != a.id) continue;
            a.buttons = c.buttons;
            a.with = c.with;
        }
        if (a.id == "village.talk") a.label = "Talk and use";
        out.push_back(a);
        if (a.id == "items.menu") {
            out.push_back({.id = "items.map", .tab = "items", .group = "Menu", .label = "Map", .when = kQuest, .buttons = kMap, .preset = "KeyM"});
            out.push_back({.id = "items.chat", .tab = "items", .group = "Menu", .label = "Chat keyboard", .when = kQuest | kVillage, .buttons = kChat, .preset = "KeyT"});
        }
    }
    out.insert(out.end(), std::begin(kWeapons), std::end(kWeapons));
    return out;
}
} // namespace dos

// 4 Ultimate and 4G, by the 3DS's names: A confirms, talks and gathers, B goes back. The bits are the console's own; the
// last two are the kick and the target camera, which only its touch screen has (games/mh4u/action_state.hpp). The mouse
// stands for the touch screen in the menus, so no menu action asks for its buttons there.
namespace mh4u {
constexpr std::uint32_t kA = 0x1, kB = 0x2, kSelectButton = 0x4, kStartButton = 0x8, kPadRight = 0x10, kPadLeft = 0x20, kPadUp = 0x40,
                        kPadDown = 0x80, kR = 0x100, kL = 0x200, kX = 0x400, kY = 0x800, kKick = 0x10000, kTarget = 0x20000;

constexpr ActionInfo kWeapons[] = {
    weapon(0, "Great Sword", "great_sword.overhead", "Overhead slash, hold to charge", kX, kFirst),
    weapon(0, "Great Sword", "great_sword.side", "Wide slash", kA, kSecond),
    weapon(0, "Great Sword", "great_sword.rising", "Rising slash", kX | kA, kThird),
    held(weapon(0, "Great Sword", "great_sword.guard", "Guard", kR, "ControlLeft")),

    weapon(6, "Long Sword", "long_sword.overhead", "Overhead slash", kX, kFirst),
    weapon(6, "Long Sword", "long_sword.thrust", "Thrust", kA, kSecond),
    weapon(6, "Long Sword", "long_sword.sweep", "Fade slash", kX | kA, kThird),
    weapon(6, "Long Sword", "long_sword.spirit", "Spirit Blade", kR, "KeyQ"),

    weapon(1, "Sword and Shield", "sword_shield.slash", "Chop", kX, kFirst),
    weapon(1, "Sword and Shield", "sword_shield.side", "Side slash", kA, kSecond),
    weapon(1, "Sword and Shield", "sword_shield.jump", "Advancing slash", kX | kA, kThird),
    held(weapon(1, "Sword and Shield", "sword_shield.guard", "Guard", kR, "ControlLeft")),
    with(kR, weapon(1, "Sword and Shield", "sword_shield.rising", "Rising slash", kX, "KeyG")),
    with(kR, weapon(1, "Sword and Shield", "sword_shield.guard_attack", "Guard attack", kA, "KeyX")),
    with(kR, weapon(1, "Sword and Shield", "sword_shield.item", "Use an item with the sword out", kY, "KeyC")),

    weapon(10, "Dual Blades", "dual_blades.slash", "Slash", kX, kFirst),
    weapon(10, "Dual Blades", "dual_blades.spin", "Spinning slash", kA, kSecond),
    weapon(10, "Dual Blades", "dual_blades.dance", "Thrust, or the dance in demon mode", kX | kA, kThird),
    weapon(10, "Dual Blades", "dual_blades.demon", "Demon mode", kR, "KeyQ"),

    weapon(2, "Hammer", "hammer.smash", "Overhead smash", kX, kFirst),
    weapon(2, "Hammer", "hammer.side", "Side smash", kA, kSecond),
    held(weapon(2, "Hammer", "hammer.charge", "Charge", kR, "ControlLeft|Mouse5")),

    weapon(11, "Hunting Horn", "hunting_horn.first", "Left swing", kX, kFirst),
    weapon(11, "Hunting Horn", "hunting_horn.second", "Right swing", kA, kSecond),
    weapon(11, "Hunting Horn", "hunting_horn.third", "Backwards strike", kX | kA, kThird),
    weapon(11, "Hunting Horn", "hunting_horn.recital", "Recital", kR, "KeyQ"),

    weapon(3, "Lance", "lance.middle", "Middle thrust", kX, kFirst),
    weapon(3, "Lance", "lance.high", "High thrust", kA, kSecond),
    weapon(3, "Lance", "lance.sweep", "Wide sweep", kX | kA, kThird),
    held(weapon(3, "Lance", "lance.guard", "Guard", kR, "ControlLeft")),
    with(kR, weapon(3, "Lance", "lance.guard_thrust", "Guard thrust", kX, "KeyG")),
    with(kR, weapon(3, "Lance", "lance.counter", "Counter thrust", kA, "KeyX")),
    with(kR, weapon(3, "Lance", "lance.charge", "Charge", kX | kA, "KeyV")),

    weapon(8, "Gunlance", "gunlance.thrust", "Thrust", kX, kFirst),
    weapon(8, "Gunlance", "gunlance.shell", "Shell, hold to charge", kA, kSecond),
    weapon(8, "Gunlance", "gunlance.upswing", "Rising slash", kX | kA, kThird),
    held(weapon(8, "Gunlance", "gunlance.guard", "Guard", kR, "ControlLeft")),
    with(kR, weapon(8, "Gunlance", "gunlance.guard_thrust", "Guard thrust", kX, "KeyC")),
    with(kR, weapon(8, "Gunlance", "gunlance.reload", "Reload", kA, "KeyG")),
    with(kR, weapon(8, "Gunlance", "gunlance.wyvern_fire", "Wyvern's Fire", kX | kA, "KeyX")),

    weapon(7, "Switch Axe", "switch_axe.first", "Main attack", kX, kFirst),
    weapon(7, "Switch Axe", "switch_axe.second", "Second attack", kA, kSecond),
    weapon(7, "Switch Axe", "switch_axe.third", "Special attack, or the discharge as a sword", kX | kA, kThird),
    weapon(7, "Switch Axe", "switch_axe.morph", "Change between axe and sword", kR, "KeyQ"),

    weapon(13, "Charge Blade", "charge_blade.first", "Main attack", kX, kFirst),
    weapon(13, "Charge Blade", "charge_blade.second", "Second attack", kA, kSecond),
    weapon(13, "Charge Blade", "charge_blade.third", "Special attack, or the discharge as an axe", kX | kA, kThird),
    held(weapon(13, "Charge Blade", "charge_blade.guard", "Guard, or change to the sword", kR, "ControlLeft")),
    with(kR, weapon(13, "Charge Blade", "charge_blade.load", "Load the phials", kA, "KeyG")),
    with(kR, weapon(13, "Charge Blade", "charge_blade.morph", "Change to the axe with a slash", kX, "KeyQ")),

    weapon(12, "Insect Glaive", "insect_glaive.first", "Main attack", kX, kFirst),
    weapon(12, "Insect Glaive", "insect_glaive.second", "Second attack", kA, kSecond),
    weapon(12, "Insect Glaive", "insect_glaive.third", "Special attack", kX | kA, kThird),
    weapon(12, "Insect Glaive", "insect_glaive.mark", "Mark a target", kR, "KeyQ"),
    with(kR, weapon(12, "Insect Glaive", "insect_glaive.send", "Send the Kinsect", kX, "KeyG"), 100),
    with(kR, weapon(12, "Insect Glaive", "insect_glaive.recall", "Call the Kinsect back", kA, "KeyX"), 100),
    with(kR, weapon(12, "Insect Glaive", "insect_glaive.vault", "Vault", kB, "KeyC"), 100),

    weapon(5, "Light Bowgun", "light_bowgun.fire", "Fire", kA, "Mouse1"),
    held(weapon(5, "Light Bowgun", "light_bowgun.scope", "Aim", kR, "Mouse2")),
    weapon(5, "Light Bowgun", "light_bowgun.reload", "Reload", kX, "KeyG"),
    weapon(5, "Light Bowgun", "light_bowgun.melee", "Melee", kX | kA, kThird),
    with(kL, weapon(5, "Light Bowgun", "light_bowgun.next", "Next ammo", kB, "WheelDown"), 100),
    with(kL, weapon(5, "Light Bowgun", "light_bowgun.previous", "Previous ammo", kX, "WheelUp"), 100),

    weapon(4, "Heavy Bowgun", "heavy_bowgun.fire", "Fire", kA, "Mouse1"),
    held(weapon(4, "Heavy Bowgun", "heavy_bowgun.scope", "Aim", kR, "Mouse2")),
    weapon(4, "Heavy Bowgun", "heavy_bowgun.reload", "Reload", kX, "KeyG"),
    weapon(4, "Heavy Bowgun", "heavy_bowgun.siege", "Crouching fire", kX | kA, kThird),
    with(kL, weapon(4, "Heavy Bowgun", "heavy_bowgun.next", "Next ammo", kB, "WheelDown"), 100),
    with(kL, weapon(4, "Heavy Bowgun", "heavy_bowgun.previous", "Previous ammo", kX, "WheelUp"), 100),

    weapon(9, "Bow", "bow.shoot", "Charge and shoot", kX, kFirst),
    held(weapon(9, "Bow", "bow.aim", "Aim", kR, "Mouse2")),
    weapon(9, "Bow", "bow.melee", "Melee, or an arc shot while charging", kA, "KeyV"),
    weapon(9, "Bow", "bow.coat", "Apply the coating", kX | kA, "KeyG"),
    with(kL, weapon(9, "Bow", "bow.next", "Next coating", kB, "WheelDown"), 100),
    with(kL, weapon(9, "Bow", "bow.previous", "Previous coating", kX, "WheelUp"), 100),
};

std::vector<ActionInfo> actions() {
    // Freedom 2's, with this console's buttons.
    struct Change { std::string_view id; std::uint32_t buttons, with; };
    constexpr Change kChanges[] = {
        {"hunt.run", kR, 0}, {"hunt.crouch", kB, 0}, {"hunt.gather", kA, 0}, {"hunt.draw", kX, 0},
        {"items.use", kY, 0}, {"items.next", kA, kL}, {"items.previous", kY, kL}, {"items.menu", kStartButton, 0},
        {"camera.center", kL, 0}, {"camera.left", kPadLeft, 0}, {"camera.right", kPadRight, 0}, {"camera.up", kPadUp, 0}, {"camera.down", kPadDown, 0},
        {"village.talk", kA, 0}, {"village.run", kR, 0}, {"village.menu", kStartButton, 0},
        {"menu.confirm", kA, 0}, {"menu.back", kB, 0}, {"menu.up", kPadUp, 0}, {"menu.down", kPadDown, 0}, {"menu.left", kPadLeft, 0},
        {"menu.right", kPadRight, 0}, {"menu.previous", kL, 0}, {"menu.next", kR, 0}, {"menu.square", kY, 0}, {"menu.triangle", kX, 0},
        {"menu.sort", kSelectButton, 0}, {"menu.start", kStartButton, 0},
        {"weapon.first", kX, 0}, {"weapon.second", kA, 0}, {"weapon.third", kX | kA, 0}, {"weapon.dodge", kB, 0}, {"weapon.sheathe", kY, 0},
    };
    std::vector<ActionInfo> out;
    for (ActionInfo a : kFreedom2) {
        const auto *change = std::ranges::find(kChanges, a.id, &Change::id);
        if (a.stick_x == 0 && a.stick_y == 0 && change == std::end(kChanges)) continue;
        if (change != std::end(kChanges)) {
            a.buttons = change->buttons;
            a.with = change->with;
        }
        if (a.id == "village.talk") {
            a.label = "Talk and use";
            a.preset = "KeyE";
        }
        else if (a.id == "menu.confirm") a.preset = "Space|KeyE";
        else if (a.id == "menu.back") a.preset = "Backspace";
        else if (a.id == "menu.next") a.preset = "KeyX";
        else if (a.id == "menu.square") a.label = "Y";
        else if (a.id == "menu.triangle") a.label = "X";
        else if (a.id == "menu.sort") a.label = "Select";
        out.push_back(a);
        if (a.id == "hunt.gather") {
            out.push_back({.id = "hunt.kick", .tab = "hunt", .group = "Any time", .label = "Kick", .when = kQuest, .buttons = kKick, .preset = "KeyF"});
        } else if (a.id == "camera.center") {
            out.push_back({.id = "camera.target", .tab = "camera", .group = "Buttons", .label = "Target camera", .when = kQuest, .buttons = kTarget, .preset = "KeyT"});
        }
        if (a.id == "items.use") out.back().preset = "KeyC";
    }
    out.insert(out.end(), std::begin(kWeapons), std::end(kWeapons));
    return out;
}
} // namespace mh4u

// 3 Ultimate on both of its consoles: 4 Ultimate's, without the two weapons that came with it.
namespace mh3u {
std::vector<ActionInfo> actions() {
    std::vector<ActionInfo> out = mh4u::actions();
    std::erase_if(out, [](const ActionInfo &a) { return a.weapon == 12 || a.weapon == 13; });
    return out;
}

// The Wii U's, by the GamePad's own bits. It has buttons for what the 3DS has on its touch screen: + kicks, and in the
// village it changes who the hunter would talk to; ZR with L turns the camera to the large monster. - is the menu.
std::vector<ActionInfo> wiiu_actions() {
    constexpr std::uint32_t kPlus = 0x8, kMinus = 0x4, kZR = 0x40, kShoulderL = 0x20;
    struct Same { std::uint32_t n3ds, wiiu; };
    constexpr Same kSame[] = {{mh4u::kA, 0x8000}, {mh4u::kB, 0x4000}, {mh4u::kX, 0x2000}, {mh4u::kY, 0x1000}, {mh4u::kPadLeft, 0x800}, {mh4u::kPadRight, 0x400},
                              {mh4u::kPadUp, 0x200}, {mh4u::kPadDown, 0x100}, {mh4u::kL, kShoulderL}, {mh4u::kR, 0x10}, {mh4u::kStartButton, kMinus},
                              {mh4u::kSelectButton, kPlus}, {mh4u::kKick, kPlus}};
    const auto turned = [&](std::uint32_t buttons) {
        std::uint32_t out = 0;
        for (const Same &s : kSame) out |= (buttons & s.n3ds) != 0 ? s.wiiu : 0;
        return out;
    };
    std::vector<ActionInfo> out;
    for (ActionInfo a : actions()) {
        a.buttons = turned(a.buttons);
        a.with = turned(a.with);
        if (a.id == "camera.target") {
            a.buttons = kShoulderL;
            a.with = kZR;
        } else if (a.id == "menu.sort") {
            a.label = "+";
        }
        out.push_back(a);
        if (a.id == "village.menu") {
            out.push_back({.id = "village.target", .tab = "village", .group = "Village and hall", .label = "Change who to talk to", .when = kVillage, .buttons = kPlus, .preset = "KeyF"});
        }
    }
    return out;
}
} // namespace mh3u

} // namespace

std::span<const ActionInfo> game_actions(std::string_view game) {
    if (game == "mhfu") { // and its wishlist (docs/31-wishlist.md). Its key while the bindings leave it out: Y
        static const std::vector<ActionInfo> list = [] {
            std::vector<ActionInfo> own = with_draws(kFreedom2);
            own.push_back({.id = "wiki.wishlist", .tab = "items", .group = "Wiki", .label = "Show the wishlist", .when = kQuest | kVillage | kMenu, .preset = "KeyY", .command = "wishlist"});
            return own;
        }();
        return list;
    }
    if (game == "mhf2") {
        static const std::vector<ActionInfo> list = with_draws(kFreedom2);
        return list;
    }
    if (game == "mhp3") {
        static const std::vector<ActionInfo> list = with_draws(p3rd::actions());
        return list;
    }
    if (game == "mh4u") {
        static const std::vector<ActionInfo> list = with_draws(mh4u::actions());
        return list;
    }
    if (game == "mh3u") {
        static const std::vector<ActionInfo> list = with_draws(mh3u::actions());
        return list;
    }
    if (game == "mh3u_wiiu") {
        static const std::vector<ActionInfo> list = with_draws(mh3u::wiiu_actions());
        return list;
    }
    if (game == "mhdos") {
        static const std::vector<ActionInfo> list = with_draws(dos::actions());
        return list;
    }
    if (game == "mhf1") {
        static const std::vector<ActionInfo> list = with_draws(freedom_actions());
        return list;
    }
    return {};
}

namespace {

struct ButtonName {
    std::uint32_t bit;
    const char *name;
};

// Each console's buttons as its actions have them (game_actions.cpp), by their names in the simple bindings (keymap.hpp),
// where the player holds L and R before the others. The page knows the rest of the names too, and that nothing in those
// bindings gives them.
constexpr ButtonName kPspButtons[] = {{0x100, "left_shoulder"}, {0x200, "right_shoulder"}, {0x1000, "north"}, {0x2000, "east"},
                                      {0x4000, "south"}, {0x8000, "west"}, {0x1, "select"}, {0x8, "start"},
                                      {0x10, "up"}, {0x40, "down"}, {0x80, "left"}, {0x20, "right"}};
// The high half is what the hunter reads (games/mhdos/host/controls.cpp): the right stick, which attacks, the buttons again,
// and the chat and the map in the places of L1 and L2, which are Triangle and Select in the game.
constexpr ButtonName kPs2Buttons[] = {{0x400, "left_shoulder"}, {0x800, "right_shoulder"}, {0x100, "l2"}, {0x200, "r2"},
                                      {0x8000000, "right_shoulder"}, {0x10000000, "north"}, {0x20000000, "east"},
                                      {0x40000000, "south"}, {0x80000000, "west"}, {0x4000000, "north"}, {0x1000000, "select"},
                                      {0x1000, "north"}, {0x2000, "east"}, {0x4000, "south"}, {0x8000, "west"}, {0x1, "select"},
                                      {0x8, "start"}, {0x2, "l3"}, {0x4, "r3"}, {0x10, "up"}, {0x40, "down"}, {0x80, "left"},
                                      {0x20, "right"}, {0x100000, "right_up"}, {0x400000, "right_down"},
                                      {0x800000, "right_left"}, {0x200000, "right_right"}, {0x40000, "r3"}};
constexpr ButtonName k3dsButtons[] = {{0x200, "left_shoulder"}, {0x100, "right_shoulder"}, {0x400, "north"}, {0x1, "east"},
                                      {0x2, "south"}, {0x800, "west"}, {0x4, "select"}, {0x8, "start"}, {0x40, "up"},
                                      {0x80, "down"}, {0x20, "left"}, {0x10, "right"}, {0x10000, "kick"}, {0x20000, "target"}};
constexpr ButtonName kWiiuButtons[] = {{0x80, "l2"}, {0x40, "r2"}, {0x20, "left_shoulder"}, {0x10, "right_shoulder"}, {0x2000, "north"}, {0x8000, "east"},
                                       {0x4000, "south"}, {0x1000, "west"}, {0x4, "select"}, {0x8, "start"}, {0x200, "up"},
                                       {0x100, "down"}, {0x800, "left"}, {0x400, "right"}, {0x40000, "l3"}, {0x20000, "r3"}};

std::span<const ButtonName> button_names(std::string_view game) {
    if (game == "mh3u_wiiu") return kWiiuButtons;
    return game == "mhdos" ? std::span<const ButtonName>(kPs2Buttons) : game == "mh4u" || game == "mh3u" ? std::span<const ButtonName>(k3dsButtons) : std::span<const ButtonName>(kPspButtons);
}

// What the player calls them. The consoles' own names come first.
struct ButtonLabel {
    std::string_view name, label;
};
constexpr ButtonLabel kPs2Labels[] = {{"left_shoulder", "L1"}, {"right_shoulder", "R1"}};
constexpr ButtonLabel k3dsLabels[] = {{"south", "B"}, {"east", "A"}, {"west", "Y"}, {"north", "X"}, {"stick_up", "Circle Pad up"},
                                      {"stick_down", "Circle Pad down"}, {"stick_left", "Circle Pad left"}, {"stick_right", "Circle Pad right"}};
constexpr ButtonLabel kWiiuLabels[] = {{"south", "B"}, {"east", "A"}, {"west", "Y"}, {"north", "X"}, {"start", "+"}, {"select", "\xE2\x88\x92"}, {"l2", "ZL"}, {"r2", "ZR"}};
constexpr ButtonLabel kLabels[] = {{"south", "Cross"}, {"east", "Circle"}, {"west", "Square"}, {"north", "Triangle"}, {"left_shoulder", "L"},
                                   {"right_shoulder", "R"}, {"start", "Start"}, {"select", "Select"}, {"up", "D-pad up"}, {"down", "D-pad down"},
                                   {"left", "D-pad left"}, {"right", "D-pad right"}, {"stick_up", "Stick up"}, {"stick_down", "Stick down"},
                                   {"stick_left", "Stick left"}, {"stick_right", "Stick right"}, {"right_up", "Right stick up"},
                                   {"right_down", "Right stick down"}, {"right_left", "Right stick left"}, {"right_right", "Right stick right"},
                                   {"l2", "L2"}, {"r2", "R2"}, {"l3", "L3"}, {"r3", "R3"}, {"kick", "Kick panel"}, {"target", "Target panel"}};

} // namespace

std::vector<std::string_view> action_buttons(std::string_view game, const ActionInfo &a) {
    std::vector<std::string_view> out;
    if (a.stick_y != 0) out.emplace_back(a.stick_y < 0 ? "stick_up" : "stick_down");
    if (a.stick_x != 0) out.emplace_back(a.stick_x < 0 ? "stick_left" : "stick_right");
    for (const ButtonName &n : button_names(game)) {
        if (((a.with | a.buttons) & n.bit) != 0) out.emplace_back(n.name);
    }
    return out;
}

std::string button_label(std::string_view game, std::string_view button) {
    const std::span<const ButtonLabel> own = game == "mh3u_wiiu" ? std::span<const ButtonLabel>(kWiiuLabels) : game == "mhdos" ? std::span<const ButtonLabel>(kPs2Labels) : game == "mh4u" || game == "mh3u" ? std::span<const ButtonLabel>(k3dsLabels) : std::span<const ButtonLabel>{};
    for (const std::span<const ButtonLabel> labels : {own, std::span<const ButtonLabel>(kLabels)}) {
        if (const auto at = std::ranges::find(labels, button, &ButtonLabel::name); at != labels.end()) return std::string(at->label);
    }
    return std::string(button);
}

} // namespace mhf::host
