#include "host/game_actions.hpp"

#include <iterator>
#include <vector>

namespace mhf::host {
namespace {

using namespace when;

// The PSP's buttons as its games read them (sceCtrl).
constexpr std::uint32_t kSelect = 0x1, kStart = 0x8, kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80, kL = 0x100, kR = 0x200,
                        kTriangle = 0x1000, kCircle = 0x2000, kCross = 0x4000, kSquare = 0x8000;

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
    {.id = "hunt.draw", .tab = "hunt", .group = "Weapon away", .label = "Draw the weapon", .when = kSheathed, .buttons = kTriangle, .preset = "Mouse1"},

    {.id = "items.use", .tab = "items", .group = "Items", .label = "Use the item", .when = kSheathed, .buttons = kSquare, .preset = "KeyF"},
    {.id = "items.next", .tab = "items", .group = "Items", .label = "Next item", .when = kSheathed, .buttons = kCircle, .with = kL, .preset = "WheelDown"},
    {.id = "items.previous", .tab = "items", .group = "Items", .label = "Previous item", .when = kSheathed, .buttons = kSquare, .with = kL, .preset = "WheelUp"},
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
    {.id = "sword_shield.guard_attack", .tab = "weapon", .group = "Sword and Shield", .label = "Guard attack", .when = kDrawn, .weapon = kSwordShield, .buttons = kCircle, .with = kR, .preset = "KeyG"},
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
    {.id = "lance.guard_thrust", .tab = "weapon", .group = "Lance", .label = "Guard thrust", .when = kDrawn, .weapon = kLance, .buttons = kTriangle, .with = kR, .preset = "KeyG"},

    {.id = "gunlance.thrust", .tab = "weapon", .group = "Gunlance", .label = "Thrust", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "gunlance.shell", .tab = "weapon", .group = "Gunlance", .label = "Shell", .when = kDrawn, .weapon = kGunlance, .buttons = kCircle, .base = "weapon.second"},
    {.id = "gunlance.upswing", .tab = "weapon", .group = "Gunlance", .label = "Upward swing", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "gunlance.guard", .tab = "weapon", .group = "Gunlance", .label = "Guard", .when = kDrawn, .weapon = kGunlance, .buttons = kR, .held = true, .preset = "ControlLeft"},
    {.id = "gunlance.guard_thrust", .tab = "weapon", .group = "Gunlance", .label = "Guard thrust", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle, .with = kR, .preset = "KeyF"},
    {.id = "gunlance.reload", .tab = "weapon", .group = "Gunlance", .label = "Reload", .when = kDrawn, .weapon = kGunlance, .buttons = kCircle, .with = kR, .preset = "KeyG"},
    {.id = "gunlance.wyvern_fire", .tab = "weapon", .group = "Gunlance", .label = "Wyvern's Fire", .when = kDrawn, .weapon = kGunlance, .buttons = kTriangle | kCircle, .with = kR, .preset = "KeyX"},

    {.id = "light_bowgun.fire", .tab = "weapon", .group = "Light Bowgun", .label = "Fire", .when = kDrawn, .weapon = kLightBowgun, .buttons = kCircle, .preset = "Mouse1"},
    {.id = "light_bowgun.scope", .tab = "weapon", .group = "Light Bowgun", .label = "Scope", .when = kDrawn, .weapon = kLightBowgun, .buttons = kR, .preset = "Mouse2"},
    {.id = "light_bowgun.reload", .tab = "weapon", .group = "Light Bowgun", .label = "Reload", .when = kDrawn, .weapon = kLightBowgun, .buttons = kTriangle, .preset = "KeyG"},
    {.id = "light_bowgun.melee", .tab = "weapon", .group = "Light Bowgun", .label = "Melee", .when = kDrawn, .weapon = kLightBowgun, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "light_bowgun.next", .tab = "weapon", .group = "Light Bowgun", .label = "Next ammo", .when = kDrawn, .weapon = kLightBowgun, .buttons = kCross, .with = kL, .preset = "WheelDown"},
    {.id = "light_bowgun.previous", .tab = "weapon", .group = "Light Bowgun", .label = "Previous ammo", .when = kDrawn, .weapon = kLightBowgun, .buttons = kTriangle, .with = kL, .preset = "WheelUp"},

    {.id = "heavy_bowgun.fire", .tab = "weapon", .group = "Heavy Bowgun", .label = "Fire", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kCircle, .preset = "Mouse1"},
    {.id = "heavy_bowgun.scope", .tab = "weapon", .group = "Heavy Bowgun", .label = "Scope", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kR, .preset = "Mouse2"},
    {.id = "heavy_bowgun.reload", .tab = "weapon", .group = "Heavy Bowgun", .label = "Reload", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kTriangle, .preset = "KeyG"},
    {.id = "heavy_bowgun.melee", .tab = "weapon", .group = "Heavy Bowgun", .label = "Melee", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kTriangle | kCircle, .base = "weapon.third"},
    {.id = "heavy_bowgun.next", .tab = "weapon", .group = "Heavy Bowgun", .label = "Next ammo", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kCross, .with = kL, .preset = "WheelDown"},
    {.id = "heavy_bowgun.previous", .tab = "weapon", .group = "Heavy Bowgun", .label = "Previous ammo", .when = kDrawn, .weapon = kHeavyBowgun, .buttons = kTriangle, .with = kL, .preset = "WheelUp"},

    {.id = "bow.shoot", .tab = "weapon", .group = "Bow", .label = "Charge and shoot", .when = kDrawn, .weapon = kBow, .buttons = kTriangle, .base = "weapon.first"},
    {.id = "bow.aim", .tab = "weapon", .group = "Bow", .label = "Aim", .when = kDrawn, .weapon = kBow, .buttons = kR, .held = true, .preset = "Mouse2"},
    {.id = "bow.melee", .tab = "weapon", .group = "Bow", .label = "Melee", .when = kDrawn, .weapon = kBow, .buttons = kCircle, .preset = "KeyV"},
    {.id = "bow.coat", .tab = "weapon", .group = "Bow", .label = "Apply the coating", .when = kDrawn, .weapon = kBow, .buttons = kTriangle | kCircle, .preset = "KeyG"},
    {.id = "bow.next", .tab = "weapon", .group = "Bow", .label = "Next coating", .when = kDrawn, .weapon = kBow, .buttons = kCross, .with = kL, .preset = "WheelDown"},
    {.id = "bow.previous", .tab = "weapon", .group = "Bow", .label = "Previous coating", .when = kDrawn, .weapon = kBow, .buttons = kTriangle, .with = kL, .preset = "WheelUp"},

    // Freedom Unite only: the last one.
    // Its key while the player's bindings leave it out: T (core/host/sdl_host.cpp).
    {.id = "online.chat", .tab = "village", .group = "Online", .label = "Hall chat", .when = kQuest | kVillage | kMenu, .preset = "KeyT", .command = "chat"},
};

// Freedom: Freedom 2's without the four weapons that came with it (they are numbered last), nor the great sword's charge.
std::vector<ActionInfo> freedom_actions() {
    std::vector<ActionInfo> out;
    for (ActionInfo action : kFreedom2) {
        if (action.weapon >= kLongSword || !action.command.empty()) continue;
        if (action.id == "great_sword.overhead") action.label = "Overhead slash";
        out.push_back(action);
    }
    return out;
}

} // namespace

std::span<const ActionInfo> game_actions(std::string_view game) {
    if (game == "mhfu") return kFreedom2;
    if (game == "mhf2") return std::span(kFreedom2).first(std::size(kFreedom2) - 1); // without the hall's chat
    if (game == "mhf1") {
        static const std::vector<ActionInfo> freedom = freedom_actions();
        return freedom;
    }
    return {};
}

} // namespace mhf::host
