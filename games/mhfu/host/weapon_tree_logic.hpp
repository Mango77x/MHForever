#pragma once

// The smithy's weapon tree without the game (docs/06-mhfu-module.md, "Weapon tree"; weapon_tree.hpp draws it and makes
// the weapons). Ported from Whetstone's weapon tree (packages/whetstone/blob/weapon-tree.c and smithy-check.h of
// https://github.com/vallode/mhfu-blacksmith at 7f7a840, GPL-3.0-or-later), itself laid out as the MHFU Blacksmith site's.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace mhf::mhfu {

struct TreeMaterial {
    std::uint16_t item = 0;
    std::uint16_t amount = 0;
};
using TreeMaterials = std::array<TreeMaterial, 4>;

inline constexpr std::uint8_t kNoWeaponClass = 0xFF;
inline constexpr std::size_t kTreeClasses = 11;

// A weapon of the game's tables. `name` is empty for one this release does not have.
struct TreeWeapon {
    std::uint8_t type = kNoWeaponClass; // the game's weapon class
    std::uint8_t rarity = 1;            // as shown, from 1
    std::uint32_t cost = 0;             // zenny, to create it or to improve into it
    std::uint16_t attack = 0;           // as stored: the menus multiply it by the class
    std::string name;
    TreeMaterials improve{};            // what improving into it takes
    std::array<std::uint16_t, 5> into{}; // what it improves into, 0 for none
};

// An entry of the smithy's create table. The last of a table are the Ancient and Rusted shards', whose ids are past the
// weapons': the game draws one of three weapons when it makes them.
struct TreeCreate {
    std::uint16_t id = 0;
    TreeMaterials materials{};
    std::uint8_t listing = 0;             // 1 always listed, 2 that and G rank's
    std::array<std::uint8_t, 4> key{};    // its materials the hunter must have found for it to be listed
    std::uint8_t shard_class = kNoWeaponClass;
    std::string shard_name;
};

struct TreeTable {
    std::vector<TreeWeapon> weapons; // by id; id 0 is none
    std::vector<TreeCreate> creates;
};

struct TreeHunter {
    std::uint32_t zenny = 0;
    std::vector<std::uint32_t> items;                // how many of each item, pouch and Item Box together
    std::array<std::set<std::uint16_t>, 2> weapons;  // the ids in the equipment box, by table
    std::function<bool(std::uint16_t)> found;        // whether the hunter has ever found an item
    bool g_rank = false;                             // the smithy makes G rank's
};

struct TreeRow {
    std::uint16_t id = 0;
    std::uint8_t depth = 0;
    bool children = false;    // it has rows under it
    bool last = false;        // the last under its parent
    bool alias = false;       // under its second parent: placed under its first
    bool owned = false;
    bool from_owned = false;  // a weapon in the box improves into it
    bool can_improve = false; // the hunter can make it now, by improving
    bool can_create = false;
};

class WeaponTree {
public:
    // How a weapon is made: a create entry (0 or more), or one of these.
    static constexpr int kImprove = -1, kNoWay = -2;
    static constexpr int kUpgrade = -3; // a bowgun in the box: the smithy's own Improve, which levels it and fits its parts

    void set_tables(std::array<TreeTable, 2> tables) { tables_ = std::move(tables); } // blademaster, gunner
    [[nodiscard]] bool has_tables() const { return !tables_[0].weapons.empty(); }

    // Every weapon, revealed or not, instead of what the hunter has seen. Shown from the next show_class, show_line or
    // rebuild; what counts as seen does not change.
    void set_show_all(bool all) { show_all_ = all; }
    [[nodiscard]] bool show_all() const { return show_all_; }
    // What the hunter has now. Everything the smithy lists for them then counts as seen, and stays in the tree.
    void set_hunter(TreeHunter hunter);
    void show_class(std::size_t index); // in the tree's order, unfolded
    // One weapon's line only, on it: from the weapon it is first made from down to it, with no other branch, then all it
    // improves into. False (nothing changed) if the weapon is in no class. show_class goes back to the whole tree.
    bool show_line(bool gunner, std::uint16_t id);
    [[nodiscard]] std::uint16_t line() const { return line_; } // its weapon; 0 with the whole tree
    void rebuild();                     // after a change of the hunter, on the same weapon

    [[nodiscard]] std::size_t class_index() const { return class_; }
    [[nodiscard]] const char *class_name() const;
    [[nodiscard]] std::uint8_t shown_type() const { return type_; }
    [[nodiscard]] bool gunner() const { return gunner_; }
    [[nodiscard]] const std::vector<TreeRow> &rows() const { return rows_; }
    [[nodiscard]] const std::vector<std::size_t> &shown() const { return shown_; } // the rows not inside a folded branch
    [[nodiscard]] std::size_t cursor() const { return cursor_; }                   // into shown()
    [[nodiscard]] const TreeRow *current() const;
    [[nodiscard]] std::size_t current_row() const { return shown_[cursor_]; }

    void move(int step);  // round the ends
    void fold();          // folds the branch, or goes to its parent
    void unfold();        // unfolds it, or goes to its first child
    [[nodiscard]] bool folded(const TreeRow &row) const { return row.children && folded_.contains(row.id); }
    // Which ancestors' lines run on past a row: bit j for the one at depth j + 1.
    [[nodiscard]] std::uint32_t lines_past(std::size_t row) const;

    [[nodiscard]] bool is_shard(std::uint16_t id) const { return id >= table().weapons.size(); }
    [[nodiscard]] const TreeWeapon &weapon(std::uint16_t id) const { return table().weapons[id]; }
    [[nodiscard]] const std::string &name(std::uint16_t id) const;
    [[nodiscard]] std::uint32_t cost(std::uint16_t id) const;
    [[nodiscard]] std::uint32_t have(std::uint16_t item) const;
    [[nodiscard]] std::uint32_t zenny() const { return hunter_.zenny; }

    [[nodiscard]] int way() const;      // how the current weapon would be made
    [[nodiscard]] int other_way() const; // the way after it: the same when there is no other
    void next_way() { picked_ = other_way(); }
    [[nodiscard]] TreeMaterials materials(std::uint16_t id, int way) const;
    [[nodiscard]] bool can_make(int way) const;
    [[nodiscard]] bool held_back(int way) const; // the hunter has what it takes, but the game does not make it yet
    // What the current weapon improves from: the weapon it is under when that is in the box, else one that is.
    [[nodiscard]] std::uint16_t parent() const;

    [[nodiscard]] const std::array<std::set<std::uint16_t>, 2> &seen() const { return seen_; }
    void set_seen(std::array<std::set<std::uint16_t>, 2> seen) { seen_ = std::move(seen); }

private:
    enum class From { root, past_root, row };
    [[nodiscard]] const TreeTable &table() const { return tables_[gunner_ ? 1 : 0]; }
    [[nodiscard]] bool enough(const TreeMaterials &m) const;
    [[nodiscard]] int check(const TreeCreate &entry) const; // 0 not listed, 1 listed, 2 the hunter has what it takes
    [[nodiscard]] bool exists(std::uint16_t id) const;
    [[nodiscard]] bool in_tree(std::uint16_t id) const;
    [[nodiscard]] bool improves_into_class(std::uint16_t id) const;
    [[nodiscard]] bool leads_anywhere(std::uint16_t id) const;
    [[nodiscard]] bool revealed(std::uint16_t id) const { return show_all_ || seen_[gunner_ ? 1 : 0].contains(id); }
    [[nodiscard]] bool owned(std::uint16_t id) const { return hunter_.weapons[gunner_ ? 1 : 0].contains(id); }
    [[nodiscard]] bool can_head(std::uint16_t id) const;
    [[nodiscard]] bool bowgun_owned(std::uint16_t id) const;
    [[nodiscard]] int next_entry(std::uint16_t id, int after) const;
    [[nodiscard]] int create_entry(std::uint16_t id) const;
    [[nodiscard]] std::vector<std::uint16_t> children(std::uint16_t id) const;
    [[nodiscard]] TreeRow make_row(std::uint16_t id, std::size_t depth) const;
    void mark_below(std::uint16_t id);
    void visit(std::uint16_t id, std::size_t depth, From from);
    [[nodiscard]] std::vector<std::uint16_t> ancestors(std::uint16_t id) const;
    void build();
    void build_line();
    void lay_out();
    void list_rows();

    std::array<TreeTable, 2> tables_;
    TreeHunter hunter_;
    std::array<std::set<std::uint16_t>, 2> seen_;
    bool show_all_ = false;
    std::size_t class_ = 0;
    std::uint8_t type_ = 0, sibling_ = kNoWeaponClass;
    bool gunner_ = false;
    std::vector<TreeRow> rows_;
    std::vector<std::size_t> shown_;
    std::size_t cursor_ = 0;
    std::uint16_t line_ = 0;
    int picked_ = kNoWay;
    std::set<std::uint16_t> folded_, has_parent_, from_owned_;
    std::set<std::uint16_t> placed_, below_; // while it is built
};

// The weapons seen, kept in a file per hunter: one line of ids per table.
[[nodiscard]] std::string format_seen(const std::array<std::set<std::uint16_t>, 2> &seen);
[[nodiscard]] std::array<std::set<std::uint16_t>, 2> parse_seen(const std::string &text);

} // namespace mhf::mhfu
