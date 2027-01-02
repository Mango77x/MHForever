#include "wiki.hpp"

#include "../../mh4u/wiki/json.hpp"
#include "../../mhfu/wiki/wiki_extract.hpp"
#include "../../shared/monster_weakness.hpp"
#include "data_bin.hpp"
#include "iso9660.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace mhf::mhf1::wiki {
namespace {

using Json = mh4u::wiki::Json;
using Bytes = std::span<const std::uint8_t>;
using mhfu::wiki::clean_text;

// The game's own layout, the same wherever the tables are.
constexpr std::uint32_t kItems = 669, kItemSize = 20, kBlades = 439, kGuns = 96, kWeaponSize = 20, kArmorSize = 28;
constexpr std::uint32_t kRecipeSize = 24, kWeaponClasses = 7, kRarities = 7, kSkillTrees = 65, kSkills = 199, kCombos = 124;
constexpr std::uint32_t kMonsters = 51, kColumns = 6, kDrawLists = 672, kMaps = 11, kAreas = 90, kShopStages = 5, kNotes = 31;
// The monster icons: image 1 of the same container, five to a row. The table from a monster to its icon was not found: each
// was told by its picture, next to Freedom 2's. The subspecies, Fatalis and the leaders of the packs have none.
constexpr std::uint32_t kMonsterIconWidth = 51, kMonsterIconHeight = 42, kMonsterIconColumns = 5, kMonsterIconCount = 28;
constexpr std::uint32_t kUnknownMonsterIcon = 19;
constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 26> kMonsterIcons{{
    {1, 1},   {3, 11},  {4, 23},  {5, 12},  {6, 3},   {7, 26},  {9, 21},  {11, 0},  {12, 20},
    {13, 17}, {14, 7},  {15, 10}, {16, 16}, {17, 8},  {19, 13}, {20, 2},  {21, 4},  {22, 9},
    {23, 22}, {24, 14}, {25, 15}, {26, 6},  {30, 18}, {33, 25}, {34, 5},  {40, 27}}};
constexpr std::uint32_t kItemIcons = 39, kIconColours = 11, kIconSize = 24, kItemIconSprites = 74; // the first icon's sprite
constexpr std::uint32_t kNoItem = 0xFFFF; // in a drawing list: nothing
struct ArmorKind {
    const char *slot;
    std::uint32_t kind, text, count; // its kind in the recipes, its table of names in the menu text (then its descriptions)
};
constexpr std::array<ArmorKind, 5> kArmor{
    {{"head", 1, 7, 297}, {"chest", 2, 9, 282}, {"arms", 3, 11, 276}, {"waist", 4, 13, 254}, {"legs", 0, 15, 253}}};
constexpr std::uint32_t kBladeKind = 5, kGunKind = 6;

// The menu text: its tables, then where the names start in the first one.
constexpr std::size_t kMisc = 0, kItemNames = 1, kItemDescriptions = 2, kBladeNames = 3, kGunNames = 5, kNoteTexts = 17, kTextTables = 23;
constexpr std::size_t kMonsterNames = 87, kClassNames = 221, kElementNames = 312, kMapNames = 544, kSkillNames = 752, kTreeNames = 951;
constexpr std::array<const char *, 5> kLanguages{"en", "fr", "de", "it", "es"}; // the menu text files and a quest's texts
constexpr std::array<const char *, 4> kElements{"fire", "water", "thunder", "dragon"};
struct Status {
    const char *type;
    std::size_t tree; // the skill tree of the same name
};
constexpr std::array<Status, 3> kStatus{{{"poison", 46}, {"paralysis", 57}, {"sleep", 25}}};
constexpr std::array<std::uint32_t, 5> kNotMonsters{10, 18, 29, 32, 35}; // the text calls them "dummy"
constexpr std::uint32_t kKelbi = 3;                                 // its second carve record is its other sex's, not a tail
constexpr std::uint32_t kRedSeed = 157, kGreenSeed = 158;
bool is_monster(std::uint32_t id) {
    return id != 0 && id < kMonsters && std::find(kNotMonsters.begin(), kNotMonsters.end(), id) == kNotMonsters.end();
}

std::uint16_t le16(Bytes b, std::size_t o) { return static_cast<std::uint16_t>(b[o] | b[o + 1] << 8); }
std::uint32_t le32(Bytes b, std::size_t o) { return le16(b, o) | static_cast<std::uint32_t>(le16(b, o + 2)) << 16; }
int signed8(std::uint8_t v) { return static_cast<std::int8_t>(v); }
[[noreturn]] void unexpected(const char *what) { throw std::runtime_error(std::string(what) + " does not look as expected"); }
// `size` bytes of `b` at `o`, checked.
Bytes part(Bytes b, std::size_t o, std::size_t size, const char *what) {
    if (o > b.size() || b.size() - o < size) unexpected(what);
    return b.subspan(o, size);
}

struct Material {
    std::uint16_t item, quantity;
};
using Drop = std::array<std::uint32_t, 3>; // item, percent, quantity (0 where the list has none)

class Extractor {
public:
    Extractor(const Input &in, const Layout &layout) : in_(in), at_(layout) {
        for (std::uint32_t l = 0; l < kLanguages.size(); ++l) {
            text_.push_back(mhfu::wiki::parse_text(in.file(layout.text_first + l)));
            const auto &t = text_.back();
            if (t.size() != kTextTables || t[kMisc].size() < kTreeNames + kSkillTrees || t[kItemNames].size() != kItems ||
                t[kBladeNames].size() != kBlades || t[kGunNames].size() != kGuns || t[kNoteTexts].size() < kNotes ||
                std::any_of(kArmor.begin(), kArmor.end(), [&](const ArmorKind &a) { return t[a.text].size() != a.count; }))
                throw std::runtime_error("the menu text is not the expected one");
        }
        lobby_ = in.file(layout.lobby.file);
        quest_ = in.file(layout.quest.file);
        game_ = in.file(layout.game.file);
        if (in.encode_png) icons_ = decode_icons(in.file(layout.icons));
    }

    Result run() {
        j_.begin_object().value("schema", kSchemaVersion).value("game", "mhf1").value("disc", in_.disc_id);
        j_.begin_array("languages");
        for (const auto *l : kLanguages) j_.item(l);
        j_.end_array();
        items();
        recipes();
        weapons();
        armor();
        skills();
        combinations();
        shops();
        farm();
        monsters();
        quests();
        drops();
        j_.end_object();
        return {j_.str(), summary_};
    }

private:
    const Input &in_;
    const Layout &at_;
    Json j_;
    std::string summary_;
    std::vector<std::vector<std::vector<std::string>>> text_; // per language
    std::vector<std::uint8_t> lobby_, quest_, game_;
    std::set<std::uint16_t> keys_;
    IconImage icons_;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::vector<Material>>> create_; // (kind, id)

    void count(const char *what, std::size_t n) {
        summary_ += (summary_.empty() ? "" : ", ") + std::string(what) + " " + std::to_string(n);
    }
    std::vector<std::uint8_t> bytes(std::uint32_t address, std::uint32_t size) const {
        std::vector<std::uint8_t> out(size);
        if (!in_.read(address, out)) throw std::runtime_error("a table is outside the executable");
        return out;
    }
    static Bytes overlay(const std::vector<std::uint8_t> &image, const Layout::Overlay &o, std::uint32_t address, std::uint32_t size) {
        if (address < o.address) unexpected("an overlay's table");
        return part(image, address - o.address, size, "an overlay's table");
    }
    Bytes lobby(std::uint32_t address, std::uint32_t size) const { return overlay(lobby_, at_.lobby, address, size); }
    Bytes quest(std::uint32_t address, std::uint32_t size) const { return overlay(quest_, at_.quest, address, size); }

    void name(std::string_view key, std::size_t table, std::size_t index) {
        std::map<std::string, std::string> by_language;
        for (std::size_t l = 0; l < kLanguages.size(); ++l)
            if (index < text_[l][table].size()) by_language[kLanguages[l]] = clean_text(text_[l][table][index]);
        j_.text(key, by_language);
    }
    void materials(std::string_view key, const std::vector<Material> &list) {
        j_.begin_array(key);
        for (const auto &m : list) j_.begin_object().value("item", m.item).value("quantity", m.quantity).end_object();
        j_.end_array();
    }
    static std::vector<Material> read_materials(Bytes r, std::size_t pairs) { // item 0 for none
        std::vector<Material> out;
        for (std::size_t k = 0; k < pairs; ++k) {
            const auto item = le16(r, 4 * k), quantity = le16(r, 4 * k + 2);
            if (item >= kItems || quantity > 99) unexpected("a recipe");
            if (item && quantity) out.push_back({item, quantity});
        }
        return out;
    }

    // ---------------------------------------------------------------- icons

    // Sprite `sprite` multiplied by `colour`, onto square `square` of a sheet `columns` squares wide.
    bool draw(std::vector<std::uint32_t> &sheet, std::uint32_t columns, std::uint32_t square, std::uint32_t sprite, Bytes colour) const {
        const auto s = bytes(at_.sprites + 12 * sprite, 12);
        const std::uint32_t u = le16(s, 0), v = le16(s, 2);
        if (le16(s, 4) != kIconSize || le16(s, 6) != kIconSize || u + kIconSize > icons_.width || v + kIconSize > icons_.height) return false;
        const std::size_t stride = std::size_t{columns} * kIconSize;
        const std::size_t origin = square / columns * kIconSize * stride + square % columns * kIconSize;
        if (sheet.size() < (square / columns + 1) * kIconSize * stride) sheet.resize((square / columns + 1) * kIconSize * stride);
        for (std::uint32_t y = 0; y < kIconSize; ++y)
            for (std::uint32_t x = 0; x < kIconSize; ++x) {
                const auto p = icons_.rgba[std::size_t{v + y} * icons_.width + u + x];
                std::uint32_t q = p & 0xFF000000u;
                for (unsigned c = 0; c < 3; ++c) q |= ((p >> 8 * c & 0xFFu) * colour[c] + 127) / 255 << 8 * c;
                sheet[origin + y * stride + x] = q;
            }
        return true;
    }
    // Writes the sheet as {size, columns, count, sheet}.
    void sheet(std::string_view key, const std::vector<std::uint32_t> &rgba, std::uint32_t columns, std::uint32_t squares) {
        if (!squares) return;
        const std::uint32_t width = columns * kIconSize;
        const auto png = in_.encode_png(width, static_cast<std::uint32_t>(rgba.size() / width), rgba);
        if (png.empty()) return;
        j_.begin_object(key).value("size", kIconSize).value("columns", columns).value("count", squares);
        j_.value("sheet", "data:image/png;base64," + mhfu::wiki::base64(png)).end_object();
    }

    // ---------------------------------------------------------------- items

    void items() {
        const auto table = bytes(at_.items, kItems * kItemSize), colours = bytes(at_.item_icon_colors, kIconColours * 4);
        constexpr std::uint32_t kSheetColumns = 16;
        std::map<std::pair<std::uint8_t, std::uint8_t>, std::uint32_t> squares; // (icon, colour)
        std::vector<std::uint32_t> rgba;
        std::size_t n = 0;
        j_.begin_array("items");
        for (std::uint32_t i = 1; i < kItems; ++i) {
            const auto r = Bytes(table).subspan(i * kItemSize, kItemSize);
            const std::uint8_t icon = r[5], colour = r[6];
            if (r[1] > 2 || r[2] >= kRarities || icon >= kItemIcons || colour >= kIconColours) unexpected("the item table");
            j_.begin_object().value("id", i);
            name("name", kItemNames, i);
            name("description", kItemDescriptions, i);
            j_.value("rarity", r[2] + 1).value("maxCarry", r[3]).value("type", r[1]);
            j_.value("icon", icon).value("iconColor", colour).value("buy", le32(r, 12)).value("sell", le32(r, 16));
            const auto next = static_cast<std::uint32_t>(squares.size());
            const auto known = squares.find({icon, colour});
            if (known != squares.end()) j_.value("iconSprite", known->second);
            else if (draw(rgba, kSheetColumns, next, kItemIconSprites + icon, Bytes(colours).subspan(4u * colour, 4))) {
                squares[{icon, colour}] = next;
                j_.value("iconSprite", next);
            }
            j_.end_object();
            ++n;
        }
        j_.end_array();
        sheet("itemIcons", rgba, kSheetColumns, static_cast<std::uint32_t>(squares.size()));
        count("items", n);
        count("item icons", squares.size());
    }

    // ---------------------------------------------------------------- equipment

    // A recipe: u8 kind of equipment (0xFF ends the table), u8, u16 id, four pairs of u16 item and quantity, u32.
    void recipes() {
        for (const auto table : {at_.armor_recipes, at_.weapon_recipes})
            for (std::uint32_t k = 0;; ++k) {
                const auto r = bytes(table + k * kRecipeSize, kRecipeSize);
                if (r[0] == 0xFF) break;
                if (k > 2000 || r[0] > kGunKind) unexpected("a table of recipes");
                const auto id = le16(r, 2);
                if (id == 999) continue; // not a piece of equipment: a line that shows an item
                create_[{r[0], id}].push_back(read_materials(Bytes(r).subspan(4), 4));
            }
    }
    void create(std::uint32_t kind, std::uint32_t id) {
        j_.begin_array("create");
        if (const auto it = create_.find({kind, id}); it != create_.end())
            for (const auto &list : it->second) materials({}, list);
        j_.end_array();
    }
    // The bar's six colours (red to white), each one's length in hits, cut at the weapon's most (150 + 50 per level) and
    // with 50 more, up to 400.
    void sharpness(std::uint32_t bars, std::uint8_t bar, std::uint8_t level) {
        const auto raw = bytes(bars + 12u * bar, 12);
        const int most = std::min(400, 150 + 50 * level);
        const auto cut = [&](std::string_view key, int limit) {
            j_.begin_array(key);
            int start = 0;
            for (std::size_t k = 0; k < 6; ++k) {
                const int colour_end = le16(raw, 2 * k), end = std::min(colour_end, limit);
                if (colour_end > 400) unexpected("a sharpness bar");
                j_.item(std::max(0, end - start));
                start = std::max(start, end);
            }
            j_.end_array();
        };
        j_.begin_object("sharpness").value("max", most);
        cut("bar", most);
        cut("barPlus1", std::min(400, most + 50));
        j_.end_object();
    }

    void weapons() {
        const auto blades = bytes(at_.blade_weapons, kBlades * kWeaponSize), guns = bytes(at_.gun_weapons, kGuns * kWeaponSize);
        const auto upgrades = bytes(at_.weapon_upgrades, kBlades * kRecipeSize);
        const auto multipliers = bytes(at_.attack_multipliers, kWeaponClasses * 4), bars = bytes(at_.sharpness_bars, kWeaponClasses * 4);
        const auto class_sprites = bytes(at_.weapon_class_sprites, kWeaponClasses), rarities = bytes(at_.rarity_colors, kRarities);
        const auto palette = bytes(at_.rarity_palette, (*std::max_element(rarities.begin(), rarities.end()) + 1u) * 4);
        std::vector<std::uint32_t> rgba;
        bool drawn = icons_.width != 0;
        for (std::uint32_t c = 0; c < kWeaponClasses; ++c)
            for (std::uint32_t r = 0; r < kRarities && drawn; ++r)
                drawn = draw(rgba, kRarities, c * kRarities + r, class_sprites[c], Bytes(palette).subspan(4u * rarities[r], 4));

        // An unused id repeats its class's first weapon, name and record: the page has that weapon once.
        std::vector<std::uint32_t> same(kBlades);
        std::map<std::pair<std::string, std::vector<std::uint8_t>>, std::uint32_t> first;
        for (std::uint32_t i = 1; i < kBlades; ++i) {
            const auto r = Bytes(blades).subspan(i * kWeaponSize, kWeaponSize);
            same[i] = first.try_emplace({text_[0][kBladeNames][i], {r.begin(), r.end()}}, i).first->second;
        }
        std::vector<std::vector<std::uint32_t>> into(kBlades), from(kBlades);
        for (std::uint32_t i = 1; i < kBlades; ++i) {
            if (same[i] != i) continue;
            for (std::size_t s = 0; s < 6; ++s) {
                const auto to = le16(upgrades, i * kRecipeSize + 12 + 2 * s);
                if (to >= kBlades) unexpected("a weapon's upgrades");
                if (!to) continue;
                into[i].push_back(same[to]);
                from[same[to]].push_back(i);
            }
        }

        std::size_t n = 0;
        const auto common = [&](Bytes r, bool gun, std::uint32_t i) {
            const auto cls = bytes(at_.weapon_model_classes + r[0], 1)[0];
            if (cls >= kWeaponClasses || r[1] >= kRarities) unexpected("a weapon table");
            const std::uint32_t raw = le16(r, 8);
            j_.begin_object().value("uid", (gun ? "gun-" : "blade-") + std::to_string(i)).value("id", i).value("kind", gun ? "gun" : "blade");
            j_.value("class", cls);
            name("className", kMisc, kClassNames + cls);
            name("name", gun ? kGunNames : kBladeNames, i);
            name("description", (gun ? kGunNames : kBladeNames) + 1, i);
            j_.value("rarity", r[1] + 1).value("price", le32(r, 4)).value("rawAttack", raw).value("attack", raw * le32(multipliers, 4u * cls) / 100);
            j_.value("defense", r[10]);
            if (drawn) j_.value("iconSprite", cls * kRarities + r[1]);
            ++n;
            return cls;
        };
        j_.begin_array("weapons");
        for (std::uint32_t i = 1; i < kBlades; ++i) {
            if (same[i] != i) continue;
            const auto r = Bytes(blades).subspan(i * kWeaponSize, kWeaponSize);
            const auto cls = common(r, false, i);
            // +11: a byte per element, then per status, value / 10. No weapon has two.
            const auto special = [&](std::string_view key, std::size_t offset, std::size_t kinds, bool status) {
                for (std::size_t k = 0; k < kinds; ++k) {
                    const auto value = r[offset + k];
                    if (!value) continue;
                    j_.begin_object(key).value("type", status ? kStatus[k].type : kElements[k]).value("value", value * 10);
                    name("name", kMisc, status ? kTreeNames + kStatus[k].tree : kElementNames + k);
                    j_.end_object();
                    return;
                }
                j_.null(key);
            };
            special("element", 11, kElements.size(), false);
            special("status", 15, kStatus.size(), true);
            sharpness(le32(bars, 4u * cls), r[2], r[3]);
            j_.begin_array("upgradeFrom");
            for (const auto w : from[i]) j_.item(w);
            j_.end_array().begin_array("upgradeInto");
            for (const auto w : into[i]) j_.item(w);
            j_.end_array();
            materials("upgradeMaterials", read_materials(Bytes(upgrades).subspan(i * kRecipeSize, 12), 3));
            create(kBladeKind, i);
            j_.end_object();
        }
        for (std::uint32_t i = 1; i < kGuns; ++i) {
            common(Bytes(guns).subspan(i * kWeaponSize, kWeaponSize), true, i);
            create(kGunKind, i);
            j_.end_object();
        }
        j_.end_array();
        j_.begin_array("rarityColors");
        for (const auto r : rarities) {
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%02x%02x%02x", palette[4u * r], palette[4u * r + 1], palette[4u * r + 2]);
            j_.item(std::string_view(hex));
        }
        j_.end_array();
        if (drawn) sheet("weaponIcons", rgba, kRarities, kWeaponClasses * kRarities);
        count("weapons", n);
    }

    void armor() {
        std::uint32_t table = at_.armor;
        std::size_t n = 0;
        j_.begin_array("armor");
        for (const auto &a : kArmor) {
            const auto records = bytes(table, a.count * kArmorSize);
            table += a.count * kArmorSize;
            for (std::uint32_t i = 1; i < a.count; ++i, ++n) {
                const auto r = Bytes(records).subspan(i * kArmorSize, kArmorSize);
                if (r[2] > 15 || r[3] >= kRarities) unexpected("an armor table");
                j_.begin_object().value("uid", std::string(a.slot) + "-" + std::to_string(i)).value("id", i).value("slot", a.slot);
                name("name", a.text, i);
                name("description", a.text + 1, i);
                j_.value("male", (r[2] & 1) != 0).value("female", (r[2] & 2) != 0);
                j_.value("blademaster", (r[2] & 4) != 0).value("gunner", (r[2] & 8) != 0);
                j_.value("rarity", r[3] + 1).value("price", le32(r, 4)).value("defense", r[8]);
                j_.begin_object("resistances");
                for (std::size_t e = 0; e < kElements.size(); ++e) j_.value(kElements[e], signed8(r[9 + e]));
                j_.end_object().begin_array("skills");
                for (std::size_t s = 16; s < 28; s += 2) {
                    if (r[s] >= kSkillTrees) unexpected("an armor's skill");
                    if (r[s]) j_.begin_object().value("tree", r[s]).value("points", signed8(r[s + 1])).end_object();
                }
                j_.end_array();
                create(a.kind, i);
                j_.end_object();
            }
        }
        j_.end_array();
        count("armor", n);
    }

    // ---------------------------------------------------------------- skills, combinations, shops, the farm

    // 16 bytes per tree: u16 tree, then six pairs of s8 points and u8 skill (0 for none), from the fewest points up.
    void skills() {
        std::map<std::uint32_t, std::vector<std::pair<int, std::uint32_t>>> active;
        std::set<std::uint32_t> used;
        for (std::uint32_t k = 0;; ++k) {
            const auto r = bytes(at_.skill_activations + 16 * k, 16);
            const auto tree = le16(r, 0);
            if (tree == 0xFFFF) break;
            if (tree == 0 || tree >= kSkillTrees || active.contains(tree)) unexpected("the skill table");
            auto &list = active[tree];
            for (std::size_t p = 2; p < 14; p += 2) {
                if (r[p + 1] >= kSkills || (!list.empty() && signed8(r[p]) <= list.back().first)) unexpected("the skill table");
                list.push_back({signed8(r[p]), r[p + 1]});
                if (r[p + 1]) used.insert(r[p + 1]);
            }
        }
        j_.begin_array("skillTrees");
        for (std::uint32_t i = 1; i < kSkillTrees; ++i) {
            j_.begin_object().value("id", i);
            name("name", kMisc, kTreeNames + i);
            j_.begin_array("skills");
            if (const auto it = active.find(i); it != active.end()) {
                // From the most points to the fewest, each skill once, at the points nearest to 0 that give it.
                const auto &l = it->second;
                for (std::size_t p = l.size(); p-- > 0;) {
                    const auto [points, skill] = l[p];
                    const auto nearer = points > 0 ? p - 1 : p + 1;
                    const bool again = nearer < l.size() && (l[nearer].first > 0) == (points > 0) && l[nearer].second == skill;
                    if (skill && !again) j_.begin_object().value("points", points).value("skill", skill).end_object();
                }
            }
            j_.end_array().end_object();
        }
        j_.end_array().begin_array("skills");
        for (const auto i : used) {
            j_.begin_object().value("id", i);
            name("name", kMisc, kSkillNames + i);
            j_.end_object();
        }
        j_.end_array();
        count("skill trees", kSkillTrees - 1);
        count("skills", used.size());
    }

    void combinations() {
        const auto list = bytes(at_.combo_list, kCombos * 4), index = bytes(at_.combo_index, kItems * 2);
        const auto records = bytes(at_.combo_records, kCombos * 8), rates = bytes(at_.combo_rates, 5), amounts = bytes(at_.combo_amounts, 28);
        j_.begin_array("combinations");
        for (std::uint32_t k = 0; k < kCombos; ++k) {
            const std::uint32_t a = le16(list, 4 * k), b = le16(list, 4 * k + 2);
            if (a >= kItems || b >= kItems) unexpected("the combination list");
            // A combination is recorded under one of its two items: u16 the other, u16 the result, u8 rate, u8 quantity.
            Bytes found;
            for (const auto &[under, other] : {std::pair{a, b}, std::pair{b, a}})
                for (std::uint32_t r = 0; r < index[2 * under] && found.empty(); ++r) {
                    const auto record = part(records, 8u * (index[2 * under + 1] + r), 8, "a combination");
                    if (le16(record, 0) == other) found = record;
                }
            if (found.empty() || le16(found, 2) >= kItems || found[4] >= rates.size() || found[5] >= 7) unexpected("a combination");
            // The Combo List shows 5 more than the table's: what the game adds once the combination is in the list.
            j_.begin_object().value("number", k + 1).value("a", a).value("b", b).value("result", le16(found, 2)).value("rate", rates[found[4]] + 5);
            // The quantity: u8 the least, then the chance of it, of one more...
            const auto amount = bytes(le32(amounts, 4u * found[5]), 4);
            int most = amount[0] - 1;
            for (std::size_t p = 1, sum = 0; p < amount.size() && sum < 100; ++p) sum += amount[p], ++most;
            if (amount[0] != 1 || most != 1) j_.value("min", amount[0]).value("max", most);
            j_.end_object();
        }
        j_.end_array();
        count("combinations", kCombos);
    }

    void shops() {
        const auto stock = [&](std::uint32_t list) {
            j_.begin_array();
            for (std::uint32_t k = 0;; ++k) {
                const auto item = le32(lobby(list + 4 * k, 4), 0);
                if (item == 0xFFFF) break;
                if (item == 0 || item >= kItems || k > 200) unexpected("a shop");
                j_.item(item);
            }
            j_.end_array();
        };
        j_.begin_array("shops");
        for (const auto &[id, table] : {std::pair{"store", at_.shop_store}, std::pair{"books", at_.shop_books}}) {
            j_.begin_object().value("id", id).begin_array("stock");
            for (std::uint32_t s = 0; s < kShopStages; ++s) stock(le32(lobby(table + 4 * s, 4), 0));
            j_.end_array().end_object();
        }
        j_.begin_object().value("id", "store_87").begin_array("stock");
        stock(at_.shop_store_87);
        j_.end_array().end_object();
        // The peddler: one of lists 1 to 4, drawn again after each quest.
        j_.begin_object().value("id", "peddler").begin_array("stock");
        for (std::uint32_t s = 1; s < kShopStages; ++s) stock(le32(lobby(at_.shop_peddler + 4 * s, 4), 0));
        j_.end_array().end_object();
        j_.end_array();
        count("shops", 4);
    }

    void farm() {
        const auto write = [&](std::string_view key, const std::set<std::uint32_t> &items) {
            j_.begin_array(key);
            for (const auto i : items) j_.item(i);
            j_.end_array();
        };
        const auto add = [](std::set<std::uint32_t> &items, std::uint32_t item) {
            if (item >= kItems) unexpected("a farm list");
            if (item) items.insert(item);
        };
        // u16 item, u16 percent, up to an item 0.
        const auto picks = [&](std::uint32_t list) {
            std::set<std::uint32_t> items;
            std::uint32_t sum = 0;
            for (;; list += 4) {
                const auto r = quest(list, 4);
                if (le16(r, 0) == 0) break;
                add(items, le16(r, 0));
                if ((sum += le16(r, 2)) > 100) unexpected("a farm list");
            }
            return items;
        };
        j_.begin_object("farm").begin_array("mining");
        for (const auto stage : at_.farm_mining) {
            // Three lists the game picks from at random: u16 percent, u16 item, up to a percent 0xFFFF.
            std::set<std::uint32_t> items;
            for (std::uint32_t l = 0; l < 3; ++l)
                for (std::uint32_t k = 0;; ++k) {
                    if (k == 13) unexpected("a farm list");
                    if (le16(quest(stage + 50 * l + 4 * k, 2), 0) == 0xFFFF) break;
                    add(items, le16(quest(stage + 50 * l + 4 * k, 4), 2));
                }
            write({}, items);
        }
        j_.end_array().begin_array("bugs");
        for (auto list : at_.farm_bugs) { // u16 item, u8 percent per state of the thicket, up to an item 0
            std::set<std::uint32_t> items;
            for (; le16(quest(list, 6), 0) != 0; list += 6) add(items, le16(quest(list, 6), 0));
            write({}, items);
        }
        j_.end_array();
        write("fishing", picks(at_.farm_fishing));
        j_.begin_object("fields");
        write("any", picks(at_.farm_field));
        j_.begin_array("seeds");
        for (const auto &[seed, list] : {std::pair{kRedSeed, at_.farm_seed_red}, std::pair{kGreenSeed, at_.farm_seed_green}}) {
            j_.begin_object().value("seed", seed);
            write("items", picks(list));
            j_.end_object();
        }
        j_.end_array().end_object().end_object();
    }

    // ---------------------------------------------------------------- monsters and quests

    // Writes the monster icons' sheet, each centred in a square; false when there is none.
    bool monster_icons() {
        if (!in_.encode_png) return false;
        const auto image = mhfu::wiki::decode_icon_atlas(in_.file(at_.icons), 1);
        constexpr std::uint32_t kRows = (kMonsterIconCount + kMonsterIconColumns - 1) / kMonsterIconColumns;
        if (!image || image->width < kMonsterIconColumns * kMonsterIconWidth || image->height < kRows * kMonsterIconHeight) return false;
        constexpr std::uint32_t kSize = kMonsterIconWidth, kTop = (kSize - kMonsterIconHeight) / 2, kWidth = kMonsterIconColumns * kSize;
        std::vector<std::uint32_t> rgba(std::size_t{kWidth} * kRows * kSize);
        for (std::uint32_t cell = 0; cell < kMonsterIconCount; ++cell) {
            const std::uint32_t column = cell % kMonsterIconColumns, row = cell / kMonsterIconColumns;
            for (std::uint32_t y = 0; y < kMonsterIconHeight; ++y)
                std::copy_n(image->rgba.begin() + std::size_t{row * kMonsterIconHeight + y} * image->width + column * kSize, kSize,
                            rgba.begin() + std::size_t{row * kSize + kTop + y} * kWidth + column * kSize);
        }
        const auto png = in_.encode_png(kWidth, kRows * kSize, rgba);
        if (png.empty()) return false;
        j_.begin_object("monsterIcons").value("size", kSize).value("columns", kMonsterIconColumns).value("count", kMonsterIconCount);
        j_.value("unknown", kUnknownMonsterIcon).value("sheet", "data:image/png;base64," + mhfu::wiki::base64(png)).end_object();
        return true;
    }

    // A monster without parts of its own has no pointer, or one outside the overlay.
    void weakness(std::uint32_t monster) {
        const auto &o = at_.game;
        const auto inside = [&](std::uint32_t a) { return a >= o.address && a - o.address < game_.size(); };
        const auto states = le32(overlay(game_, o, at_.monster_parts + 400 * monster, 4), 0);
        if (!inside(states)) return;
        const auto parts = le32(overlay(game_, o, states, 4), 0);
        constexpr std::uint32_t kParts = 7, kPartSize = 8;
        if (inside(parts)) games::write_weakness(j_, overlay(game_, o, parts, kParts * kPartSize), {.size = kPartSize, .first = 1, .ice = false});
    }

    void monsters() {
        const bool icons = monster_icons();
        std::map<std::uint32_t, std::uint32_t> notes; // monster -> note
        const auto table = bytes(at_.monster_notes, kNotes * 8);
        for (std::uint32_t k = 0; k < kNotes; ++k) {
            if (table[8 * k] != k || !is_monster(table[8 * k + 3])) unexpected("the monster notes");
            notes[table[8 * k + 3]] = k;
        }
        std::size_t n = 0;
        j_.begin_array("monsters");
        for (std::uint32_t i = 1; i < kMonsters; ++i) {
            if (!is_monster(i)) continue;
            j_.begin_object().value("id", i);
            name("name", kMisc, kMonsterNames + i);
            for (const auto &[monster, cell] : kMonsterIcons)
                if (icons && monster == i) j_.value("icon", cell);
            weakness(i);
            if (const auto it = notes.find(i); it != notes.end()) {
                j_.begin_array("notes");
                name({}, kNoteTexts, it->second);
                j_.end_array();
            }
            j_.end_object();
            ++n;
        }
        j_.end_array();
        count("monsters", n);
    }

    static std::string string_at(Bytes d, std::size_t o) {
        std::string s;
        for (; o < d.size() && d[o]; ++o) s += static_cast<char>(d[o]);
        return clean_text(s);
    }
    // The quest whose header is at `o`, unless it has been written already.
    void quest_text(Bytes data, std::uint32_t o, std::uint32_t file, std::set<std::uint16_t> &known) {
        const auto h = part(data, o, 0x20, "a quest");
        const auto id = le16(h, 0x1E);
        if (!known.insert(id).second) return;
        const auto map = le32(h, 0x14);
        if (map == 0 || map >= kMaps) unexpected("a quest");
        j_.begin_object().value("id", id).value("file", file).value("level", h[2]).value("keyQuest", keys_.contains(id));
        j_.value("fee", le32(h, 4)).value("reward", le32(h, 8)).value("minutes", le32(h, 0x10) / 1800).value("map", map);
        name("mapName", kMisc, kMapNames + map);
        const auto languages = part(data, le32(h, 0x18), 4 * kLanguages.size(), "a quest's text");
        j_.begin_object("text");
        for (std::size_t l = 0; l < kLanguages.size(); ++l) {
            // Its name, its goal, its reward (left out: the number above) and its description.
            const auto fields = part(data, le32(languages, 4 * l), 16, "a quest's text");
            j_.begin_object(kLanguages[l]).value("name", string_at(data, le32(fields, 0)));
            j_.value("goal", string_at(data, le32(fields, 4))).value("description", string_at(data, le32(fields, 12))).end_object();
        }
        j_.end_object().end_object();
    }
    // The key quests, by level: the lobby asks whether all of a level's are done before the next one opens.
    void key_quests() {
        constexpr std::uint32_t kLevels = 5, kMost = 64;
        for (const auto lists : {at_.key_quests_hall, at_.key_quests_village}) {
            const auto levels = bytes(lists, 4 * kLevels);
            for (std::uint32_t l = 0; l < kLevels; ++l) {
                for (std::uint32_t k = 0;; ++k) {
                    const auto id = le16(bytes(le32(levels, 4 * l) + 2 * k, 2), 0);
                    if (!id) break;
                    if (k == kMost) unexpected("a list of key quests");
                    keys_.insert(id);
                }
            }
        }
    }
    void quests() {
        key_quests();
        std::set<std::uint16_t> known;
        j_.begin_array("quests");
        for (auto file = at_.quest_files_first; file <= at_.quest_files_last; ++file) {
            const auto data = in_.file(file);
            const auto end = le32(part(data, 0, 4, "a list of quests"), 0); // the offsets end where the first quest starts
            if (end == 0 || end % 4 || end > data.size()) unexpected("a list of quests");
            for (std::uint32_t at = 0; at < end; at += 4)
                if (const auto o = le32(data, at)) quest_text(data, o, file, known); // the last file lists some again
        }
        // Each quest's own file, not encrypted. Its header has offsets: +0 the quest, +0xC the rewards, +0x18 the large
        // monsters, +0x20 the gathering points; +0x36 is its column. The training quests are in no list.
        std::map<std::uint16_t, std::vector<std::uint8_t>> blocks;
        for (auto file = at_.quest_data_first; file <= at_.quest_data_last; ++file) {
            auto d = in_.file(file);
            part(d, 0, 0x3C, "a quest's data");
            const auto o = le32(d, 0);
            const auto id = le16(part(d, o, 0x20, "a quest's data"), 0x1E);
            if (d[0x36] >= kColumns) unexpected("a quest's data");
            quest_text(d, o, file, known);
            blocks.emplace(id, std::move(d));
        }
        j_.end_array();
        count("quests", known.size());
        quest_data(blocks);
    }

    void write(std::string_view key, const std::vector<Drop> &list, bool quantities) {
        j_.begin_array(key);
        for (const auto &d : list) {
            j_.begin_array().item(d[0]).item(d[1]);
            if (quantities) j_.item(d[2]);
            j_.end_array();
        }
        j_.end_array();
    }
    // Several lines of a list can give the same thing: they are one here, with their chances added.
    static void add(std::vector<Drop> &list, std::uint32_t item, std::uint32_t percent, std::uint32_t quantity) {
        if (percent > 100 || item >= kItems) unexpected("a list of rewards");
        if (!percent || !item) return;
        for (auto &d : list)
            if (d[0] == item && d[2] == quantity) {
                d[1] += percent;
                return;
            }
        list.push_back({item, percent, quantity});
    }

    void quest_data(const std::map<std::uint16_t, std::vector<std::uint8_t>> &blocks) {
        j_.begin_array("questRewards");
        for (const auto &[id, d] : blocks) {
            j_.begin_object().value("id", id).value("column", d[0x36]).begin_array("lists");
            for (std::size_t a = le32(d, 0xC);; a += 8) {
                const auto condition = le16(part(d, a, 2, "a quest's rewards"), 0);
                if (condition == 0xFFFF) break;
                // 0x8000 the quest's own; 1 once a part is broken, 2 to 10, 16 to 20 and 36 to 46 a part each; 11 to 15 the
                // damage done to Fatalis. The others (a count, a time, points: treasure hunts) are left out.
                const bool own = condition == 0x8000, broken = condition <= 10 || (condition >= 16 && condition <= 20) || (condition >= 36 && condition <= 46);
                if (condition == 0 || !(own || condition <= 20 || broken)) continue;
                std::vector<Drop> list;
                for (std::size_t p = le32(part(d, a, 8, "a quest's rewards"), 4); le16(part(d, p, 2, "a quest's rewards"), 0) != 0xFFFF; p += 6) {
                    const auto r = part(d, p, 6, "a quest's rewards");
                    add(list, le16(r, 2), le16(r, 0), le16(r, 4));
                }
                if (list.empty()) continue;
                j_.begin_object().value("additional", !own);
                if (!own) j_.value("condition", broken ? "part" : "damage");
                write("items", list, true);
                j_.end_object();
            }
            j_.end_array().end_object();
        }
        j_.end_array().begin_array("questMonsters");
        for (const auto &[id, d] : blocks) {
            std::vector<std::uint16_t> found;
            for (std::size_t w = le32(d, 0x18); le32(part(d, w, 4, "a quest's monsters"), 0); w += 16)
                for (std::size_t p = le32(part(d, w, 16, "a quest's monsters"), 12);; p += 0x3C) {
                    const auto monster = le16(part(d, p, 2, "a quest's monsters"), 0);
                    if (monster == 0xFFFF) break;
                    if (!is_monster(monster)) unexpected("a quest's monsters");
                    if (std::find(found.begin(), found.end(), monster) == found.end()) found.push_back(monster);
                }
            if (found.empty()) continue;
            j_.begin_object().value("id", id).begin_array("monsters");
            for (const auto m : found) j_.item(m);
            j_.end_array().end_object();
        }
        j_.end_array();

        std::map<std::pair<std::uint32_t, bool>, std::set<std::uint32_t>> gathering; // (map, high rank)
        for (const auto &[id, d] : blocks) {
            if (d[0x36] > 2) continue; // training, treasure hunts and one of an event
            const auto map = le32(part(d, le32(d, 0), 0x20, "a quest's data"), 0x14);
            if (map == 0 || map >= kMaps) unexpected("a quest's data");
            gather(d, map, gathering[{map, d[0x36] == 2 && id < 10000}]); // a village quest gathers as low rank
        }
        std::size_t places = 0;
        j_.begin_array("gathering");
        for (const auto &[at, items] : gathering) {
            if (items.empty()) continue;
            j_.begin_object().value("map", at.first);
            name("mapName", kMisc, kMapNames + at.first);
            j_.value("rank", at.second ? "high" : "low").begin_array("items");
            for (const auto item : items) j_.item(item);
            j_.end_array().end_object();
            ++places;
        }
        j_.end_array();
        count("quest data", blocks.size());
        count("gathering", places);
    }
    // A quest's file has every map's areas: an offset per area (0 for none) to its points, 24 bytes each up to one at x = -1,
    // with the number of their list at +16. The map's own areas are in the game's list of them.
    void gather(Bytes d, std::uint32_t map, std::set<std::uint32_t> &items) const {
        const auto areas = quest(at_.map_areas + 8 * map, 8);
        const auto n = le32(areas, 0);
        if (n > 16) unexpected("a map's areas");
        for (const auto area : quest(le32(areas, 4), n)) {
            if (area >= kAreas) continue; // the arena's have none
            const std::size_t table = le32(d, 0x20);
            const auto points = le32(part(d, table + 4u * area, 4, "a quest's gathering points"), 0);
            if (!points || points >= table) continue; // past the table's end in a file with fewer areas
            for (std::size_t p = points;; p += 24) {
                if (le32(part(d, p, 4, "a gathering point"), 0) == 0xBF800000) break; // -1.0f
                for (const auto &r : draw_list(le16(part(d, p, 24, "a gathering point"), 16) & 0x7FFFu)) items.insert(r[0]);
            }
        }
    }

    // ---------------------------------------------------------------- drops

    // A list the carves and the gathering points draw from: u16 percent, u16 item, up to a percent 0xFFFF.
    std::vector<Drop> draw_list(std::uint32_t index) const {
        if (index >= kDrawLists) unexpected("a drawing list");
        std::vector<Drop> out;
        for (auto p = le32(quest(at_.draw_lists + 4 * index, 4), 0);; p += 4) {
            if (le16(quest(p, 2), 0) == 0xFFFF) return out;
            const auto r = quest(p, 4);
            if (le16(r, 2) != kNoItem) add(out, le16(r, 2), le16(r, 0), 0);
        }
    }
    void drops() {
        std::array<std::array<std::uint32_t, kMonsters>, kColumns> records{};
        std::set<std::uint32_t> starts; // a monster's records end where the next ones start
        for (std::uint32_t c = 0; c < kColumns; ++c) {
            const auto column = le32(quest(at_.carve_columns + 4 * c, 4), 0);
            const auto table = quest(column, kMonsters * 4);
            starts.insert(column);
            for (std::uint32_t m = 0; m < kMonsters; ++m)
                if (const auto p = le32(table, 4 * m)) records[c][m] = p, starts.insert(p);
        }
        std::size_t n = 0;
        j_.begin_array("monsterDrops");
        for (std::uint32_t m = 1; m < kMonsters; ++m) {
            if (!is_monster(m)) continue;
            std::array<std::array<std::vector<Drop>, kColumns>, 2> lists; // the body's, the tail's
            bool any = false;
            for (std::uint32_t c = 0; c < kColumns; ++c) {
                const auto start = records[c][m];
                if (!start) continue;
                const auto next = starts.upper_bound(start);
                for (std::uint32_t k = 0; k < (m == kKelbi ? 1u : 2u); ++k) {
                    if (k && (next == starts.end() || start + 24 > *next)) break;
                    lists[k][c] = draw_list(le16(quest(start + 12 * k, 12), 0));
                    any = any || !lists[k][c].empty();
                }
            }
            if (!any) continue;
            j_.begin_object().value("monster", m);
            for (std::size_t k = 0; k < 2; ++k) {
                if (std::all_of(lists[k].begin(), lists[k].end(), [](const auto &l) { return l.empty(); })) continue;
                j_.begin_array(k ? "tail" : "carve");
                for (const auto &l : lists[k]) {
                    if (l.empty()) j_.null();
                    else write({}, l, false);
                }
                j_.end_array();
            }
            j_.end_object();
            ++n;
        }
        j_.end_array();
        count("monster drops", n);
    }
};

std::vector<std::uint8_t> read_whole(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() <= 0 || file.tellg() > 64 * 1024 * 1024) throw std::runtime_error("cannot read the executable");
    std::vector<std::uint8_t> out(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size())))
        throw std::runtime_error("cannot read the executable");
    return out;
}

} // namespace

IconImage decode_icons(Bytes b) {
    // ".TMH0.14", the image count, then at 16 the image: its size, its format at +24 (4: 4 bits a pixel), width and height
    // at +28, the pixels in blocks of 16 bytes by 8 rows, then a 16-byte header (format 3: RGBA8888, count) and the colours.
    static constexpr std::string_view kMagic = ".TMH0.14";
    if (b.size() < 48 || !std::equal(kMagic.begin(), kMagic.end(), b.begin()) || le32(b, 8) == 0 || le32(b, 40) != 4) return {};
    IconImage image{le16(b, 44), le16(b, 46), {}};
    if (!image.width || !image.height || image.width % 32 || image.height % 8 || image.width > 1024 || image.height > 1024) return {};
    const std::size_t row = image.width / 2, palette = 48 + row * image.height;
    if (b.size() < palette + 16 + 64 || le32(b, palette + 8) != 3 || le32(b, palette + 12) != 16) return {};
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::size_t at = x / 2;
            const auto v = b[48 + y / 8 * row * 8 + at / 16 * 128 + y % 8 * 16 + at % 16];
            image.rgba.push_back(le32(b, palette + 16 + 4u * (x & 1 ? v >> 4 : v & 15)));
        }
    return image;
}

Result extract(const Input &input, const Layout &layout) { return Extractor(input, layout).run(); }

int extract_file(const std::filesystem::path &iso_path, const std::filesystem::path &executable, const std::filesystem::path &out,
                 const Layout &layout, const std::string &disc_id, decltype(Input::encode_png) encode_png) {
    try {
        auto exe = read_whole(executable);
        const auto tables = mhfu::find_substitution_table_candidates(exe);
        const mhfu::wiki::ElfImage image(std::move(exe));
        psp::IsoImage iso(iso_path);
        const auto entry = iso.find("/PSP_GAME/USRDIR/DATA.BIN");
        if (!entry) throw std::runtime_error("DATA.BIN is not on the disc");
        const auto data = mhfu::DataBin::open([&](std::uint64_t offset, std::size_t size) { return iso.read_file(*entry, offset, size); },
                                              entry->size, tables);
        if (!data) throw std::runtime_error("DATA.BIN could not be opened");
        Input input;
        input.disc_id = disc_id;
        input.encode_png = std::move(encode_png);
        input.read = [&](std::uint32_t address, std::span<std::uint8_t> bytes) { return image.read(address, bytes); };
        input.file = [&](std::uint32_t id) {
            if (id >= data->files().size() || data->files()[id].size > 16u * 1024 * 1024) return std::vector<std::uint8_t>{};
            return data->read(id);
        };
        const auto result = extract(input, layout);
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        auto partial = out;
        partial += ".part";
        {
            std::ofstream o(partial, std::ios::binary | std::ios::trunc);
            o.write(result.json.data(), static_cast<std::streamsize>(result.json.size()));
            o.close(); // the last of it may still be in the stream's buffer
            if (!o) throw std::runtime_error("cannot write the file");
        }
        std::filesystem::rename(partial, out); // all or nothing: the launcher never reads a half-written file
        std::fprintf(stderr, "[mhf1] wiki: %s\n", result.summary.c_str());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[mhf1] --extract-wiki failed: %s\n", e.what());
        return 1;
    }
}

} // namespace mhf::mhf1::wiki
