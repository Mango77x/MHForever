// Item sets and equipment set pages (games/mhfu/host/loadout_logic.hpp): loading a set into the pouch from the Item
// Box, and finding a stored set's pieces again. Made-up item ids and stack sizes: no game data.

#include "check.hpp"
#include "loadout_logic.hpp"

#include <numeric>

using namespace mhf::mhfu;

namespace {

// Items 1-9 stack to 10, item 50 to 99, item 200 is endless.
int stack(std::uint16_t item) {
    if (item == 200) return kEndlessStack;
    if (item == 50) return 99;
    return item >= 1 && item <= 9 ? 10 : 0;
}

int total(const ItemSetLoad &r, std::uint16_t item) {
    int n = 0;
    for (const ItemStack &s : r.pouch) n += s.item == item ? s.count : 0;
    for (const ItemStack &s : r.box) n += s.item == item ? s.count : 0;
    return n;
}

} // namespace

int main() {
    // The pouch has 5 of item 1 and 3 of item 2; the set wants 10 of item 1 and 4 of item 3; the box has 8 of item 1
    // and 2 of item 3.
    Pouch pouch{};
    pouch[0] = {1, 5};
    pouch[1] = {2, 3};
    Pouch set{};
    set[0] = {1, 10};
    set[5] = {3, 4};
    std::vector<ItemStack> box(6);
    box[0] = {1, 8};
    box[2] = {3, 2};
    ItemSetLoad r = load_item_set(set, pouch, box, stack);
    MHF_CHECK(r.pouch[0] == (ItemStack{1, 10}));
    MHF_CHECK(r.pouch[1] == (ItemStack{}));          // item 2 is not in the set: it went into the box
    MHF_CHECK(r.pouch[5] == (ItemStack{3, 2}));      // all the box had
    MHF_CHECK(r.missing.size() == 1 && r.missing[0] == (ItemStack{3, 2}));
    MHF_CHECK(r.kept.empty());
    MHF_CHECK(total(r, 1) == 13 && total(r, 2) == 3 && total(r, 3) == 2); // nothing lost, nothing made up
    MHF_CHECK(item_available(1, pouch, box, stack) == 13);

    // A full box: what the pouch holds stays, and a set item that finds no slot stays in the box.
    std::vector<ItemStack> full(2, ItemStack{50, 99});
    full.push_back({4, 10});
    Pouch crowded{};
    for (std::size_t i = 0; i < kPouchSlots; ++i) crowded[i] = {static_cast<std::uint16_t>(i % 9 + 1), 1};
    crowded[0] = {5, 7};
    Pouch want_four{};
    want_four[3] = {4, 10};
    r = load_item_set(want_four, crowded, full, stack);
    MHF_CHECK(r.missing.empty() && r.pouch[3] == (ItemStack{4, 10})); // item 4 had room on its own box stack
    MHF_CHECK(!r.kept.empty());
    for (std::uint16_t item = 1; item <= 9; ++item) {
        int before = 0;
        for (const ItemStack &s : crowded) before += s.item == item ? s.count : 0;
        for (const ItemStack &s : full) before += s.item == item ? s.count : 0;
        MHF_CHECK(total(r, item) == before);
    }

    // With every slot of the pouch kept (the box is full), the set's item stays in the box.
    Pouch all_kept{};
    for (std::size_t i = 0; i < kPouchSlots; ++i) all_kept[i] = {static_cast<std::uint16_t>(1 + i % 5), 1};
    Pouch want_six{};
    want_six[0] = {6, 1};
    r = load_item_set(want_six, all_kept, std::vector<ItemStack>{{50, 99}}, stack);
    MHF_CHECK(r.missing.size() == 1 && r.missing[0].item == 6 && r.kept.size() == kPouchSlots);

    // Endless items: given by the set without the box, kept when the set does not have them.
    Pouch gunner{};
    gunner[2] = {200, 255};
    gunner[3] = {6, 2};
    Pouch no_ammo{};
    no_ammo[0] = {6, 2};
    r = load_item_set(no_ammo, gunner, std::vector<ItemStack>(4), stack);
    MHF_CHECK(r.pouch[2] == (ItemStack{200, 255}) && r.kept.size() == 1);
    MHF_CHECK(r.pouch[0] == (ItemStack{6, 2}) && r.pouch[3] == (ItemStack{}));
    Pouch ammo{};
    ammo[7] = {200, 255};
    r = load_item_set(ammo, Pouch{}, std::vector<ItemStack>(4), stack);
    MHF_CHECK(r.pouch[7] == (ItemStack{200, 255}) && r.missing.empty());

    // Saving the pouch: unknown items and doubles are left out, counts kept within the stack size.
    Pouch messy{};
    messy[0] = {1, 30};
    messy[1] = {1, 2};
    messy[2] = {999, 1};
    const Pouch clean = clean_item_set(messy, stack);
    MHF_CHECK(clean[0] == (ItemStack{1, 10}) && clean[1] == (ItemStack{}) && clean[2] == (ItemStack{}));

    // Equipment sets: a set whose pieces moved in the box finds them again; a sold piece leaves its part empty.
    std::vector<EquipmentEntry> ebox(10);
    for (std::size_t i = 0; i < ebox.size(); ++i) ebox[i] = EquipmentEntry{1, static_cast<std::uint8_t>(i % 6), static_cast<std::uint8_t>(i), 0};
    SetRegistration reg{};
    for (std::size_t part = 0; part < kSetParts; ++part) set_registration_index(reg, part, kNoBoxIndex);
    set_registration_index(reg, 0, 3);
    set_registration_index(reg, 2, 7);
    MHF_CHECK(!registration_empty(reg));
    const StoredSet stored = store_set(reg, ebox);
    std::swap(ebox[3], ebox[9]); // sorted
    ebox[7] = EquipmentEntry{};  // sold
    int lost = 0;
    const SetRegistration back = restore_set(stored, ebox, &lost);
    MHF_CHECK(registration_index(back, 0) == 9 && registration_index(back, 2) == kNoBoxIndex && lost == 1);
    MHF_CHECK(registration_index(back, 1) == kNoBoxIndex);

    // The file keeps everything, and ignores what it does not understand.
    Loadouts l;
    l.item_sets[3].name = "Rathalos  run";
    l.item_sets[3].items[0] = {1, 10};
    l.set_names[2][19] = "Gunner";
    l.stored[1][4] = stored;
    l.page = 2;
    const Loadouts again = parse_loadouts(format_loadouts(l) + "garbage line\nitemslot 99 0 1 1\n");
    MHF_CHECK(again.item_sets[3].name == "Rathalos  run" && again.item_sets[3].items[0] == (ItemStack{1, 10}));
    MHF_CHECK(again.set_names[2][19] == "Gunner" && again.page == 2);
    MHF_CHECK(again.stored[1][4] && again.stored[1][4]->registration == stored.registration &&
              again.stored[1][4]->pieces == stored.pieces);
    MHF_CHECK(clean_set_name("  Hi\tthere  ") == "Hithere");

    // A save not saved after the page changed still holds the page before: its sets are found by their copy.
    Loadouts pages;
    pages.page = 1;
    pages.stored[0][0] = stored;
    PageSets now{};
    MHF_CHECK(!unsaved_page(pages, now)); // nothing registered
    now[0] = stored;
    MHF_CHECK(unsaved_page(pages, now) == std::optional<std::size_t>(0));
    pages.stored[1] = now; // the shown page's own copy: the save was saved
    MHF_CHECK(!unsaved_page(pages, now));
    pages.stored[1] = PageSets{};
    now[1] = stored; // edited since: no page matches
    MHF_CHECK(!unsaved_page(pages, now));
    return mhf::test::finish("mhfu_loadouts");
}
