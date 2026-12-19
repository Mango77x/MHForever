#include "weapon_tree_logic.hpp"

#include <algorithm>
#include <map>
#include <sstream>

// Ported from Whetstone's weapon tree: see weapon_tree_logic.hpp.

namespace mhf::mhfu {
namespace {

constexpr std::uint8_t GS = 0, HBG = 1, HAMMER = 2, LANCE = 3, SNS = 4, LBG = 5, DB = 6, LS = 7, HH = 8, GL = 9, BOW = 10;

struct ClassInfo {
    std::uint8_t type;
    std::uint8_t sibling; // the class whose weapons can improve into this one's
    const char *name;
};
constexpr std::array<ClassInfo, kTreeClasses> kClasses = {{
    {GS, LS, "Great Sword"},
    {LS, GS, "Long Sword"},
    {SNS, DB, "Sword and Shield"},
    {DB, SNS, "Dual Blades"},
    {HAMMER, HH, "Hammer"},
    {HH, HAMMER, "Hunting Horn"},
    {LANCE, GL, "Lance"},
    {GL, LANCE, "Gunlance"},
    {LBG, kNoWeaponClass, "Light Bowgun"},
    {HBG, kNoWeaponClass, "Heavy Bowgun"},
    {BOW, kNoWeaponClass, "Bow"},
}};
constexpr std::size_t kMaxDepth = 24;
constexpr std::uint32_t kShardCost = 1000;
constexpr std::uint8_t kGRank = 2;

} // namespace

const char *WeaponTree::class_name() const { return kClasses[class_].name; }

const TreeRow *WeaponTree::current() const { return cursor_ < shown_.size() ? &rows_[shown_[cursor_]] : nullptr; }

std::uint32_t WeaponTree::have(std::uint16_t item) const { return item < hunter_.items.size() ? hunter_.items[item] : 0; }

bool WeaponTree::enough(const TreeMaterials &m) const {
    return std::all_of(m.begin(), m.end(), [&](const TreeMaterial &x) { return x.item == 0 || have(x.item) >= x.amount; });
}

// What the game answers when it lists its create entries (EU 0x0885DFA0).
int WeaponTree::check(const TreeCreate &entry) const {
    if (entry.listing == kGRank && !hunter_.g_rank) return 0;
    if (enough(entry.materials)) return 2;
    int keys = 0, found = 0;
    for (std::size_t i = 0; i < entry.materials.size(); ++i) {
        const TreeMaterial &m = entry.materials[i];
        if (m.item == 0 || m.amount == 0 || entry.key[i] == 0) continue;
        ++keys;
        if (hunter_.found && hunter_.found(m.item)) ++found;
    }
    return (keys != 0 && keys == found) || entry.listing != 0 ? 1 : 0;
}

void WeaponTree::set_hunter(TreeHunter hunter) {
    hunter_ = std::move(hunter);
    for (std::size_t t = 0; t < tables_.size(); ++t) {
        for (const TreeCreate &entry : tables_[t].creates)
            if (entry.id != 0 && check(entry) != 0) seen_[t].insert(entry.id);
        for (const std::uint16_t id : hunter_.weapons[t]) {
            if (id == 0 || id >= tables_[t].weapons.size()) continue;
            seen_[t].insert(id);
            for (const std::uint16_t into : tables_[t].weapons[id].into)
                if (into != 0) seen_[t].insert(into);
        }
    }
}

bool WeaponTree::exists(std::uint16_t id) const {
    return id != 0 && id < table().weapons.size() && weapon(id).type != kNoWeaponClass && !weapon(id).name.empty();
}
bool WeaponTree::in_tree(std::uint16_t id) const {
    return exists(id) && (weapon(id).type == type_ || weapon(id).type == sibling_);
}
bool WeaponTree::improves_into_class(std::uint16_t id) const {
    const auto &into = weapon(id).into;
    return std::any_of(into.begin(), into.end(), [&](std::uint16_t t) { return exists(t) && weapon(t).type == type_; });
}
bool WeaponTree::leads_anywhere(std::uint16_t id) const {
    const auto &into = weapon(id).into;
    return std::any_of(into.begin(), into.end(), [&](std::uint16_t t) { return exists(t); });
}
// Whether a revealed weapon can be at the top: the class's, or the sibling's that improves into one.
bool WeaponTree::can_head(std::uint16_t id) const {
    return revealed(id) && (weapon(id).type == type_ || improves_into_class(id));
}
bool WeaponTree::bowgun_owned(std::uint16_t id) const {
    return gunner_ && exists(id) && (weapon(id).type == LBG || weapon(id).type == HBG) && owned(id);
}

std::vector<std::uint16_t> WeaponTree::children(std::uint16_t id) const {
    std::vector<std::uint16_t> out;
    for (const std::uint16_t t : weapon(id).into)
        if (line_ != 0 ? exists(t) : in_tree(t)) out.push_back(t); // a line may go on in another class
    return out;
}

int WeaponTree::next_entry(std::uint16_t id, int after) const {
    const auto &creates = table().creates;
    for (std::size_t k = static_cast<std::size_t>(after + 1); k < creates.size(); ++k)
        if (creates[k].id == id) return static_cast<int>(k);
    return -1;
}
// Some weapons have two entries, of different materials: the first the hunter can make, else the first.
int WeaponTree::create_entry(std::uint16_t id) const {
    for (int k = next_entry(id, -1); k >= 0; k = next_entry(id, k))
        if (check(table().creates[static_cast<std::size_t>(k)]) == 2) return k;
    return next_entry(id, -1);
}

const std::string &WeaponTree::name(std::uint16_t id) const {
    if (!is_shard(id)) return weapon(id).name;
    static const std::string unknown = "??????";
    const int k = next_entry(id, -1);
    if (k < 0 || table().creates[static_cast<std::size_t>(k)].shard_name.empty()) return unknown;
    return table().creates[static_cast<std::size_t>(k)].shard_name;
}
std::uint32_t WeaponTree::cost(std::uint16_t id) const { return is_shard(id) ? kShardCost : weapon(id).cost; }

TreeRow WeaponTree::make_row(std::uint16_t id, std::size_t depth) const {
    TreeRow row;
    row.id = id;
    row.depth = static_cast<std::uint8_t>(std::min(depth, kMaxDepth - 1));
    row.owned = owned(id);
    row.from_owned = from_owned_.contains(id);
    if (hunter_.zenny < cost(id)) return row;
    row.can_improve = row.from_owned && !is_shard(id) && enough(weapon(id).improve);
    const int entry = create_entry(id);
    row.can_create = entry >= 0 && check(table().creates[static_cast<std::size_t>(entry)]) == 2;
    return row;
}

void WeaponTree::mark_below(std::uint16_t id) {
    for (const std::uint16_t c : children(id))
        if (below_.insert(c).second) mark_below(c);
}

// Adds a weapon and what it improves into. One that is not revealed has no row: what is revealed past it goes under the
// nearest revealed weapon above, or at the top with none, unless it is under one elsewhere.
void WeaponTree::visit(std::uint16_t id, std::size_t depth, From from) {
    const bool under = from == From::row;
    if (!under && (placed_.contains(id) || (below_.contains(id) && !(from == From::root && can_head(id))))) return;
    if (under ? !revealed(id) : !can_head(id)) {
        if (!placed_.insert(id).second) return; // walked once: some improve back into each other
        for (const std::uint16_t c : children(id)) visit(c, depth, under ? From::row : From::past_root);
        return;
    }
    TreeRow row = make_row(id, depth);
    row.alias = !placed_.insert(id).second;
    rows_.push_back(row);
    if (row.alias) return;
    for (const std::uint16_t c : children(id)) visit(c, depth + 1, From::row);
}

void WeaponTree::build() {
    type_ = kClasses[class_].type;
    sibling_ = kClasses[class_].sibling;
    gunner_ = type_ == LBG || type_ == HBG || type_ == BOW;
    rows_.clear();
    has_parent_.clear();
    from_owned_.clear();
    placed_.clear();
    below_.clear();
    std::set<std::uint16_t> under; // what one of the tree's classes improves into
    const auto count = static_cast<std::uint16_t>(table().weapons.size());
    for (std::uint16_t id = 1; id < count; ++id) {
        if (!exists(id)) continue;
        for (const std::uint16_t t : weapon(id).into) {
            if (t == 0) continue;
            has_parent_.insert(t);
            if (in_tree(id)) under.insert(t);
            if (owned(id)) from_owned_.insert(t);
        }
    }
    if (line_ != 0) return build_line();
    // The roots: the class's that improve from nothing, the sibling's that improve into one of the class's; by rarity,
    // the class's own that lead nowhere last.
    std::vector<std::uint16_t> roots;
    for (std::uint16_t id = 1; id < count; ++id)
        if (exists(id) && weapon(id).type == type_ && !under.contains(id)) roots.push_back(id);
    for (std::uint16_t id = 1; id < count; ++id)
        if (exists(id) && sibling_ != kNoWeaponClass && weapon(id).type == sibling_ && improves_into_class(id)) roots.push_back(id);
    const auto key = [&](std::uint16_t id) {
        return (weapon(id).type == type_ && !leads_anywhere(id) ? 16 : 0) + weapon(id).rarity;
    };
    std::stable_sort(roots.begin(), roots.end(), [&](std::uint16_t a, std::uint16_t b) { return key(a) < key(b); });
    for (std::uint16_t id = 1; id < count; ++id)
        if (in_tree(id) && can_head(id)) mark_below(id);
    for (const std::uint16_t id : roots) visit(id, 0, From::root);
    for (const TreeCreate &entry : table().creates)
        if (is_shard(entry.id) && entry.shard_class == type_ && revealed(entry.id)) rows_.push_back(make_row(entry.id, 0));
    lay_out();
}

// What a weapon improves from, the first weapon of all first: the shortest way up, for one with several.
std::vector<std::uint16_t> WeaponTree::ancestors(std::uint16_t id) const {
    std::vector<std::uint16_t> order = {id};
    std::map<std::uint16_t, std::uint16_t> below = {{id, std::uint16_t{0}}}; // each weapon met, and what it led to
    std::uint16_t top = id;
    for (std::size_t n = 0; n < order.size(); ++n) {
        top = order[n];
        if (!has_parent_.contains(top)) break;
        for (std::uint16_t from = 1; from < table().weapons.size(); ++from) {
            if (!exists(from) || below.contains(from)) continue;
            const auto &into = weapon(from).into;
            if (std::find(into.begin(), into.end(), top) == into.end()) continue;
            below[from] = top;
            order.push_back(from);
        }
    }
    std::vector<std::uint16_t> out;
    for (std::uint16_t at = top; at != id; at = below[at]) out.push_back(at);
    return out;
}

// What led to the weapon is shown whether revealed or not: the hunter has had it made.
void WeaponTree::build_line() {
    std::size_t depth = 0;
    for (const std::uint16_t id : ancestors(line_)) {
        placed_.insert(id);
        rows_.push_back(make_row(id, depth++));
    }
    placed_.insert(line_);
    rows_.push_back(make_row(line_, depth));
    for (const std::uint16_t c : children(line_)) visit(c, depth + 1, From::row);
    lay_out();
}

void WeaponTree::lay_out() {
    for (std::size_t r = 0; r < rows_.size(); ++r) {
        std::size_t k = r + 1;
        while (k < rows_.size() && rows_[k].depth > rows_[r].depth) ++k;
        rows_[r].children = k > r + 1;
        rows_[r].last = k == rows_.size() || rows_[k].depth < rows_[r].depth;
    }
}

void WeaponTree::list_rows() {
    shown_.clear();
    std::size_t hide_below = kMaxDepth;
    for (std::size_t r = 0; r < rows_.size(); ++r) {
        if (rows_[r].depth > hide_below) continue;
        shown_.push_back(r);
        hide_below = folded(rows_[r]) ? rows_[r].depth : kMaxDepth;
    }
    if (cursor_ >= shown_.size()) cursor_ = shown_.empty() ? 0 : shown_.size() - 1;
}

void WeaponTree::show_class(std::size_t index) {
    line_ = 0;
    class_ = index % kTreeClasses;
    cursor_ = 0;
    picked_ = kNoWay;
    folded_.clear();
    build();
    list_rows();
}

bool WeaponTree::show_line(bool gunner, std::uint16_t id) {
    const TreeTable &weapons = tables_[gunner ? 1 : 0];
    if (id == 0 || id >= weapons.weapons.size()) return false;
    const auto found = std::find_if(kClasses.begin(), kClasses.end(), [&](const ClassInfo &c) { return c.type == weapons.weapons[id].type; });
    if (found == kClasses.end()) return false;
    class_ = static_cast<std::size_t>(found - kClasses.begin());
    line_ = id;
    picked_ = kNoWay;
    folded_.clear();
    build();
    list_rows();
    const auto on = std::find_if(shown_.begin(), shown_.end(), [&](std::size_t r) { return rows_[r].id == id; });
    cursor_ = static_cast<std::size_t>(on - shown_.begin());
    return true;
}

void WeaponTree::rebuild() {
    const TreeRow *row = current();
    const TreeRow was = row != nullptr ? *row : TreeRow{};
    picked_ = kNoWay;
    build();
    list_rows();
    for (std::size_t k = 0; k < shown_.size(); ++k)
        if (rows_[shown_[k]].id == was.id && rows_[shown_[k]].alias == was.alias) cursor_ = k;
}

void WeaponTree::move(int step) {
    if (shown_.empty()) return;
    const int n = static_cast<int>(shown_.size());
    cursor_ = static_cast<std::size_t>(((static_cast<int>(cursor_) + step) % n + n) % n);
    picked_ = kNoWay;
}
void WeaponTree::fold() {
    const TreeRow *row = current();
    if (row == nullptr) return;
    if (row->children && !folded(*row)) {
        folded_.insert(row->id);
        list_rows();
    } else if (row->depth != 0) {
        const std::uint8_t depth = row->depth;
        while (cursor_ != 0 && rows_[shown_[cursor_]].depth >= depth) --cursor_;
        picked_ = kNoWay;
    }
}
void WeaponTree::unfold() {
    const TreeRow *row = current();
    if (row == nullptr || !row->children) return;
    if (folded(*row)) {
        folded_.erase(row->id);
        list_rows();
    } else {
        move(1);
    }
}

std::uint32_t WeaponTree::lines_past(std::size_t row) const {
    std::uint32_t lowest = rows_[row].depth, lines = 0;
    for (std::size_t k = row + 1; k < rows_.size() && lowest > 1; ++k) {
        const std::uint32_t depth = rows_[k].depth;
        if (depth >= lowest) continue;
        if (depth >= 1) lines |= 1u << (depth - 1);
        lowest = depth;
    }
    return lines;
}

// What can be done now comes first, improving before creating, until another way is picked.
int WeaponTree::way() const {
    const TreeRow *row = current();
    if (row == nullptr) return kNoWay;
    if (picked_ != kNoWay) return picked_;
    if (row->can_improve) return kImprove;
    if (row->can_create) return create_entry(row->id);
    if (bowgun_owned(row->id)) return kUpgrade;
    if (row->from_owned) return kImprove;
    const int entry = next_entry(row->id, -1);
    if (entry >= 0) return entry;
    return has_parent_.contains(row->id) ? kImprove : kNoWay;
}
int WeaponTree::other_way() const {
    const int now = way();
    if (now == kNoWay) return now;
    const std::uint16_t id = current()->id;
    const int entry = next_entry(id, now < 0 ? -1 : now);
    if (entry >= 0) return entry;
    if (bowgun_owned(id)) return kUpgrade;
    return has_parent_.contains(id) ? kImprove : next_entry(id, -1);
}

TreeMaterials WeaponTree::materials(std::uint16_t id, int way) const {
    if (way == kImprove && !is_shard(id)) return weapon(id).improve;
    if (way >= 0 && static_cast<std::size_t>(way) < table().creates.size()) return table().creates[static_cast<std::size_t>(way)].materials;
    return {};
}
bool WeaponTree::can_make(int way) const {
    const TreeRow *row = current();
    if (row == nullptr) return false;
    if (way == kImprove) return row->can_improve;
    if (way == kUpgrade) return true;
    return way >= 0 && hunter_.zenny >= cost(row->id) && check(table().creates[static_cast<std::size_t>(way)]) == 2;
}
bool WeaponTree::held_back(int way) const {
    const TreeRow *row = current();
    return row != nullptr && way >= 0 && !can_make(way) && hunter_.zenny >= cost(row->id) && enough(materials(row->id, way));
}

std::uint16_t WeaponTree::parent() const {
    const TreeRow *row = current();
    if (row == nullptr) return 0;
    std::uint16_t under = 0;
    if (row->depth != 0) {
        std::size_t at = current_row();
        while (at != 0 && rows_[at].depth >= row->depth) --at;
        under = rows_[at].id;
        // The row above is not what it improves from when a weapon between them is not revealed.
        const auto &into = weapon(under).into;
        if (std::find(into.begin(), into.end(), row->id) == into.end()) under = 0;
        else if (owned(under)) return under;
    }
    for (std::uint16_t id = 1; id < table().weapons.size(); ++id) {
        if (!exists(id)) continue;
        const auto &into = weapon(id).into;
        if (std::find(into.begin(), into.end(), row->id) == into.end()) continue;
        if (owned(id)) return id;
        if (under == 0) under = id;
    }
    return under;
}

std::string format_seen(const std::array<std::set<std::uint16_t>, 2> &seen) {
    std::ostringstream out;
    for (const auto &ids : seen) {
        bool first = true;
        for (const std::uint16_t id : ids) {
            out << (first ? "" : " ") << id;
            first = false;
        }
        out << '\n';
    }
    return out.str();
}
std::array<std::set<std::uint16_t>, 2> parse_seen(const std::string &text) {
    std::array<std::set<std::uint16_t>, 2> seen;
    std::istringstream in(text);
    for (auto &ids : seen) {
        std::string line;
        if (!std::getline(in, line)) break;
        std::istringstream numbers(line);
        for (unsigned id = 0; numbers >> id;)
            if (id != 0 && id < 0x1000) ids.insert(static_cast<std::uint16_t>(id));
    }
    return seen;
}

} // namespace mhf::mhfu
