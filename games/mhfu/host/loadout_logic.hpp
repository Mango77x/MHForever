#pragma once

// Item sets and equipment set pages (docs/06-mhfu-module.md, "Item sets and equipment set pages"), without the game:
// what loading an item set does to the pouch and the Item Box, and how a stored equipment set finds its pieces in the
// equipment box again. The game program (loadouts.cpp) reads the game's memory into these, and writes the result back.
//
// The game's rules, from its own item code: a pouch slot holds up to the item's stack size, an Item Box slot up to 99,
// and an item may take several box slots. Items whose stack size is 255 (Normal S Lv1, No Coating) are endless: they
// never go into the box, and the pouch holds them as 255.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace mhf::mhfu {

struct ItemStack {
    std::uint16_t item = 0, count = 0;
    bool operator==(const ItemStack &) const = default;
};

inline constexpr std::size_t kPouchSlots = 24;
inline constexpr std::uint16_t kBoxStackMax = 99;
inline constexpr int kEndlessStack = 255;
using Pouch = std::array<ItemStack, kPouchSlots>;

// The pouch's limit for an item: its stack size (kEndlessStack for an endless item), 0 for an item that does not exist.
using StackSize = std::function<int(std::uint16_t item)>;

struct ItemSetLoad {
    Pouch pouch{};                  // the pouch afterwards
    std::vector<ItemStack> box;     // the Item Box afterwards (the open slots only)
    std::vector<ItemStack> missing; // what the set asks for and the box could not give: the count short
    std::vector<ItemStack> kept;    // what stays in the pouch although the set does not have it (box full, endless)
};

// Loads `set` into the pouch: everything in the pouch goes into the box first, then each slot of the set is filled
// from the box with as many as it has (up to the set's count and the item's stack size), in the set's own slot. An
// item the box cannot take stays in the pouch, and then a set item that finds no free slot stays in the box. Nothing
// is ever lost: the items of `pouch` and `box` are those of the result's pouch and box.
ItemSetLoad load_item_set(const Pouch &set, const Pouch &pouch, std::span<const ItemStack> box, const StackSize &stack);

// How many of `item` the pouch and the box hold together (kEndlessStack for an endless item).
int item_available(std::uint16_t item, const Pouch &pouch, std::span<const ItemStack> box, const StackSize &stack);

// What a set holds, without empty slots and with the pouch's limits applied (what saving the pouch keeps).
Pouch clean_item_set(const Pouch &pouch, const StackSize &stack);

// An equipment box entry (12 bytes: u8 present, u8 kind, u16 id, u16 upgrades, u16 decorations[3]) and an equipment
// set registration (32 bytes: u16 weapon index, u16 armor indices[5] by kind: legs, head, chest, arms, waist, then u32
// colours[5]), as the save holds them.
using EquipmentEntry = std::array<std::uint8_t, 12>;
using SetRegistration = std::array<std::uint8_t, 32>;
inline constexpr std::size_t kSetParts = 6;          // the weapon, then legs, head, chest, arms and waist
inline constexpr std::uint16_t kNoBoxIndex = 0xFFFF; // a part the set leaves empty

// A set kept outside the game while its page is not the one the game shows: the registration, and the box entry each
// of its parts named when it was put away (the box may be sorted, or pieces sold, before the page comes back).
struct StoredSet {
    SetRegistration registration{};
    std::array<EquipmentEntry, kSetParts> pieces{};
    bool operator==(const StoredSet &) const = default;
};

std::uint16_t registration_index(const SetRegistration &set, std::size_t part);
void set_registration_index(SetRegistration &set, std::size_t part, std::uint16_t index);
bool registration_empty(const SetRegistration &set);

// The set as the game shows it now: its registration and the box entries it names.
StoredSet store_set(const SetRegistration &set, std::span<const EquipmentEntry> box);

// The registration that names the same pieces in the box as it is now: a part keeps its index when the box still holds
// that piece there, else takes the first box slot holding the same piece (same kind, id, upgrades and decorations), else
// is left empty. `lost` counts the parts that found no piece.
SetRegistration restore_set(const StoredSet &set, std::span<const EquipmentEntry> box, int *lost = nullptr);

// The file sets are kept in (one per hunter): text lines, so that a damaged line loses that line only.
//   mhforever-loadouts 1
//   item <slot> <name>                      a named item set
//   itemslot <slot> <pouch slot> <item> <count>
//   equip <page> <set> <name>               an equipment set's name (on any page)
//   stored <page> <set> <64 hex digits: the registration> <144: the six box entries>
//   page <shown page>
inline constexpr std::size_t kItemSets = 40;
inline constexpr std::size_t kEquipmentPages = 5, kSetsPerPage = 20; // the game's 20 sets, five times

struct ItemSet {
    std::string name;
    Pouch items{};
    [[nodiscard]] bool empty() const;
};

struct Loadouts {
    std::array<ItemSet, kItemSets> item_sets{};
    std::array<std::array<std::string, kSetsPerPage>, kEquipmentPages> set_names{};
    // Every page's sets as they were last put away or brought back. The shown page's sets are the game's own (in its
    // save): its copy here is what the game showed when the page came up, kept to notice a save that was not saved.
    std::array<std::array<std::optional<StoredSet>, kSetsPerPage>, kEquipmentPages> stored{};
    std::size_t page = 0; // the page the game shows
};

using PageSets = std::array<std::optional<StoredSet>, kSetsPerPage>;

// The page the game's sets really are, when the game was not saved after the page changed: `current` (the game's 20
// sets now) is exactly another page's copy, and not the shown page's. nullopt when the sets are the shown page's, are
// all empty, or match no page.
std::optional<std::size_t> unsaved_page(const Loadouts &loadouts, const PageSets &current);

std::string format_loadouts(const Loadouts &loadouts);
Loadouts parse_loadouts(const std::string &text);
// A name as it is kept: printable ASCII, without the spaces around it, at most `limit` characters.
std::string clean_set_name(const std::string &name, std::size_t limit = 24);

} // namespace mhf::mhfu
