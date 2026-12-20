// The smithy's weapon tree (games/mhfu/host/weapon_tree_logic.hpp): which weapons are shown and where, folding, the ways
// to make one and the weapons seen. Made-up weapons, items and recipes: no game data.

#include "check.hpp"
#include "weapon_tree_logic.hpp"

using namespace mhf::mhfu;

namespace {

TreeWeapon weapon(std::uint8_t type, std::uint8_t rarity, const char *name, std::array<std::uint16_t, 5> into = {}, std::uint16_t item = 0) {
    TreeWeapon w;
    w.type = type;
    w.rarity = rarity;
    w.cost = 100;
    w.name = name;
    w.into = into;
    if (item != 0) w.improve[0] = {item, 2};
    return w;
}
TreeCreate create(std::uint16_t id, std::uint8_t listing, std::uint16_t item, bool key = false) {
    TreeCreate c;
    c.id = id;
    c.listing = listing;
    c.materials[0] = {item, 1};
    c.key[0] = key ? 1 : 0;
    return c;
}

// Great swords 1 -> 2, 3; 2 -> 4; 3 -> 4; long sword 5 (from 2) -> 6; great sword 7 alone; 8 has no name.
std::array<TreeTable, 2> tables() {
    std::array<TreeTable, 2> t;
    t[0].weapons = {TreeWeapon{},
                    weapon(0, 1, "One", {2, 3}),
                    weapon(0, 2, "Two", {4, 5}, 10),
                    weapon(0, 2, "Three", {4}, 11),
                    weapon(0, 3, "Four", {}, 12),
                    weapon(7, 3, "Five", {6}, 13),
                    weapon(7, 4, "Six", {}, 14),
                    weapon(0, 1, "Seven"),
                    weapon(0, 1, "", {1})};
    t[0].creates = {create(1, 1, 20), create(7, 2, 21), create(4, 0, 22, true), create(4, 0, 23), create(50, 0, 24, true)};
    t[0].creates[4].shard_class = 0;
    t[0].creates[4].shard_name = "Shard";
    t[1].weapons = {TreeWeapon{}, weapon(5, 1, "Gun", {2}), weapon(5, 2, "Gun+", {}, 10)};
    t[1].creates = {create(1, 1, 20)};
    return t;
}
TreeHunter hunter(std::uint32_t zenny, std::vector<std::uint16_t> items, std::set<std::uint16_t> blades, std::set<std::uint16_t> guns = {}) {
    TreeHunter h;
    h.zenny = zenny;
    h.items.assign(100, 0);
    for (const std::uint16_t i : items) h.items[i] = 5;
    h.weapons = {std::move(blades), std::move(guns)};
    return h;
}
std::vector<std::uint16_t> ids(const WeaponTree &t) {
    std::vector<std::uint16_t> out;
    for (const std::size_t r : t.shown()) out.push_back(t.rows()[r].id);
    return out;
}
using Ids = std::vector<std::uint16_t>;

} // namespace

int main() {
    {
        // Nothing owned: only what is always listed; G rank's waits for the rank.
        WeaponTree t;
        t.set_tables(tables());
        t.set_hunter(hunter(1000, {}, {}));
        t.show_class(0);
        MHF_CHECK(ids(t) == Ids{1});
        MHF_CHECK(t.way() == 0 && !t.can_make(0) && !t.held_back(0));
        auto ranked = hunter(1000, {21}, {});
        t.set_hunter(ranked);
        t.rebuild();
        MHF_CHECK(ids(t) == Ids{1});
        ranked.g_rank = true;
        t.set_hunter(ranked);
        t.rebuild();
        MHF_CHECK((ids(t) == Ids{1, 7}));
        t.move(1);
        MHF_CHECK(t.current()->can_create && t.way() == 1 && t.can_make(1));
    }
    {
        // One owned: what it improves into shows under it, and stays once seen.
        WeaponTree t;
        t.set_tables(tables());
        t.set_hunter(hunter(1000, {10}, {1}));
        t.show_class(0);
        MHF_CHECK((ids(t) == Ids{1, 2, 3}));
        MHF_CHECK(t.rows()[0].owned && t.rows()[0].children && t.rows()[1].depth == 1 && !t.rows()[1].last && t.rows()[2].last);
        t.move(1);
        MHF_CHECK(t.current()->can_improve && t.way() == WeaponTree::kImprove && t.parent() == 1 && t.can_make(t.way()));
        t.move(1);
        MHF_CHECK(!t.current()->can_improve && t.way() == WeaponTree::kImprove && !t.can_make(t.way()));
        // Improved into 2: the cursor stays on its weapon, 4 and the long sword show, 4 under its second parent too.
        t.move(-1);
        t.set_hunter(hunter(900, {}, {2}));
        t.rebuild();
        MHF_CHECK((ids(t) == Ids{1, 2, 4, 5, 3, 4}));
        MHF_CHECK(t.current()->id == 2 && t.current()->owned);
        MHF_CHECK(!t.rows()[2].alias && t.rows()[5].alias && t.rows()[3].depth == 2);
        MHF_CHECK(t.lines_past(2) == 1); // the line from 1 runs on to 3
        MHF_CHECK(t.lines_past(5) == 0);
        // Folding: the branch, then to the parent; unfolding goes to the first child.
        t.fold();
        MHF_CHECK((ids(t) == Ids{1, 2, 3, 4}) && t.folded(*t.current()));
        t.fold();
        MHF_CHECK(t.current()->id == 1);
        t.unfold();
        t.unfold();
        MHF_CHECK(ids(t).size() == 6 && t.current()->id == 2);
        t.unfold();
        MHF_CHECK(t.current()->id == 4);
        // The long swords' class has the great sword 2 that improves into 5.
        t.show_class(1);
        MHF_CHECK((ids(t) == Ids{2, 4, 5}));
        // One weapon's line (Improve Weapon): what it comes from without the other branches, then what it improves into,
        // in another class too.
        MHF_CHECK(t.show_line(false, 2) && t.class_index() == 0 && t.line() == 2 && t.current()->id == 2);
        MHF_CHECK((ids(t) == Ids{1, 2, 4, 5}) && t.rows()[1].last && t.rows()[2].depth == 2);
        t.move(1);
        MHF_CHECK(t.parent() == 2);
        t.rebuild();
        MHF_CHECK((ids(t) == Ids{1, 2, 4, 5}) && t.current()->id == 4);
        // Of two weapons it improves from, one; what comes next is only what is revealed.
        MHF_CHECK(t.show_line(false, 4) && (ids(t) == Ids{1, 2, 4}) && t.current()->id == 4);
        MHF_CHECK(t.show_line(false, 5) && t.class_index() == 1 && (ids(t) == Ids{1, 2, 5}));
        MHF_CHECK(!t.show_line(false, 0) && !t.show_line(false, 999) && t.line() == 5);
        t.show_class(1);
        MHF_CHECK(t.line() == 0 && (ids(t) == Ids{2, 4, 5}));
        // Every weapon, revealed or not: the line to its end, and the whole class. What is seen does not change.
        const auto seen = t.seen();
        t.set_show_all(true);
        MHF_CHECK(t.show_line(false, 2) && (ids(t) == Ids{1, 2, 4, 5, 6}) && t.rows()[4].depth == 3);
        MHF_CHECK(t.show_line(false, 1) && (ids(t) == Ids{1, 2, 4, 5, 6, 3, 4}) && t.current()->id == 1);
        t.show_class(0);
        MHF_CHECK((ids(t) == Ids{1, 2, 4, 5, 6, 3, 4, 7, 50}));
        while (t.current()->id != 6) t.move(1);
        MHF_CHECK(!t.can_make(t.way()) && t.way() == WeaponTree::kImprove && t.parent() == 5);
        t.set_show_all(false);
        t.rebuild();
        MHF_CHECK((ids(t) == Ids{1, 2, 4, 5, 3, 4}) && t.seen() == seen);
        t.show_class(1);
        // Round the ends.
        t.move(-1);
        MHF_CHECK(t.current()->id == 5);
        t.move(1);
        MHF_CHECK(t.current()->id == 2);
    }
    {
        // Two create entries and improving: the one that can be made first, then the others in turn.
        WeaponTree t;
        t.set_tables(tables());
        t.set_hunter(hunter(1000, {23}, {2}));
        t.show_class(0);
        while (t.current()->id != 4) t.move(1);
        MHF_CHECK(t.way() == 3 && t.can_make(3));
        t.next_way();
        MHF_CHECK(t.way() == WeaponTree::kImprove && !t.can_make(t.way()) && t.materials(4, t.way())[0].item == 12);
        t.next_way();
        MHF_CHECK(t.way() == 2 && !t.can_make(2) && t.materials(4, 2)[0].item == 22);
        t.next_way();
        MHF_CHECK(t.way() == 3);
        // Without the zenny nothing can be made.
        t.set_hunter(hunter(50, {23}, {2}));
        t.rebuild();
        MHF_CHECK(!t.can_make(3) && !t.current()->can_create);
    }
    {
        // A shard's entry, once its key material has been found: at the end of its class.
        WeaponTree t;
        t.set_tables(tables());
        auto h = hunter(1000, {}, {});
        h.found = [](std::uint16_t item) { return item == 24; };
        t.set_hunter(h);
        t.show_class(0);
        MHF_CHECK((ids(t) == Ids{1, 50}));
        MHF_CHECK(t.is_shard(50) && t.name(50) == "Shard" && t.cost(50) == 1000);
    }
    {
        // A bowgun in the box has the smithy's own upgrades.
        WeaponTree t;
        t.set_tables(tables());
        t.set_hunter(hunter(1000, {}, {}, {1}));
        t.show_class(8);
        MHF_CHECK(t.gunner() && (ids(t) == Ids{1, 2}));
        MHF_CHECK(t.way() == WeaponTree::kUpgrade && t.can_make(t.way()) && t.other_way() == 0);
        // A class with nothing to show.
        t.show_class(10);
        MHF_CHECK(t.shown().empty() && t.current() == nullptr && t.way() == WeaponTree::kNoWay && t.parent() == 0);
        t.move(1);
        t.fold();
        t.unfold();
        t.rebuild();
        MHF_CHECK(t.current() == nullptr);
    }
    {
        // Weapons that improve back into each other end.
        auto loop = tables();
        loop[0].weapons[4].into = {2};
        WeaponTree t;
        t.set_tables(loop);
        t.set_hunter(hunter(0, {}, {1, 2, 4}));
        t.show_class(0);
        MHF_CHECK(!t.rows().empty() && t.rows().size() < 12);
    }
    const std::array<std::set<std::uint16_t>, 2> seen = {std::set<std::uint16_t>{3, 1, 1503}, std::set<std::uint16_t>{}};
    MHF_CHECK(format_seen(seen) == "1 3 1503\n\n");
    MHF_CHECK(parse_seen(format_seen(seen)) == seen);
    MHF_CHECK(parse_seen("").at(0).empty());
    MHF_CHECK((parse_seen("5 0 99999 x 7\n8\n") == std::array<std::set<std::uint16_t>, 2>{std::set<std::uint16_t>{5}, std::set<std::uint16_t>{8}}));
    return mhf::test::finish("mhfu_weapon_tree");
}
