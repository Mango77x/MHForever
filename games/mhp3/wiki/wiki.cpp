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
#include <optional>
#include <set>
#include <stdexcept>

namespace mhf::mhp3::wiki {
namespace {

using Json = mh4u::wiki::Json;
using Bytes = std::span<const std::uint8_t>;
using mhfu::wiki::clean_text;

// The game's own layout, the same wherever the tables are.
constexpr std::uint32_t kItems = 979, kItemSize = 20, kMonsters = 75, kSkillTrees = 101, kRarities = 7;
constexpr std::uint32_t kRangedSize = 80, kBladeSize = 28, kArmorSize = 40, kRecipeSize = 36, kIconSize = 24;
constexpr std::uint32_t kShopStages = 8, kRewardLists = 504, kCombos = 117, kDecorations = 165, kItemIcons = 64, kColours = 31;
// A kind of weapon: the class (the order of the class names in the text), its number in the recipes, its table of names in
// the menu text (the descriptions are the next one).
struct WeaponKind {
    std::uint32_t cls, kind, text, count;
};
constexpr std::array<WeaponKind, 3> kRanged{{{10, 15, 21, 81}, {4, 9, 11, 67}, {6, 11, 13, 68}}};
constexpr std::array<WeaponKind, 9> kBlades{{{8, 13, 17, 72}, {12, 17, 25, 86}, {2, 7, 7, 94}, {11, 16, 23, 83}, {1, 6, 5, 95},
                                             {9, 14, 19, 78}, {3, 8, 9, 97}, {7, 12, 15, 86}, {0, 5, 3, 92}}};
constexpr std::uint32_t kWeaponClasses = 13, kSwitchAxe = 8, kGunlance = 9, kBow = 10;
struct ArmorKind {
    const char *slot;
    std::uint32_t kind, text, count;
};
constexpr std::array<ArmorKind, 5> kArmor{
    {{"arms", 1, 31, 213}, {"chest", 0, 29, 233}, {"head", 4, 27, 256}, {"waist", 2, 33, 214}, {"legs", 3, 35, 220}}};
// The order of the description tables (each starts 4-byte aligned): armor, then weapons.
constexpr std::array<std::size_t, 5> kArmorDescriptions{4, 3, 0, 1, 2};

// The menu text: its first tables, then where the names start in the first one.
constexpr std::size_t kMisc = 0, kItemNames = 1, kItemDescriptions = 2, kTextTables = 37;
constexpr std::size_t kMonsterNames = 383, kClassNames = 569, kElementNames = 724, kStatusNames = 729, kShellingNames = 734,
                      kPhialNames = 737, kMapNames = 880, kTreeNames = 923, kSkillNames = 1024;
constexpr std::uint32_t kMaps = 20;
constexpr std::array<const char *, 6> kElements{"", "fire", "water", "thunder", "dragon", "ice"};
constexpr std::array<const char *, 4> kStatus{"", "poison", "paralysis", "sleep"};
constexpr std::array<const char *, 5> kResistances{"fire", "water", "thunder", "dragon", "ice"};
// Ids that are not monsters: an egg, the cart's Felyne, two of the village's and the rocks.
constexpr bool is_monster(std::uint32_t id) { return id != 0 && id != 35 && (id < 65 || id == 68); }
// The monsters whose last reward slot the game gives under a condition of its own, not known: that slot is left out.
constexpr std::array<std::uint32_t, 8> kConditionalSlot{2, 7, 18, 23, 32, 40, 58, 59};

// Each monster's parts (games/shared/monster_weakness.hpp), which are in its own overlay (emNNNm0.ovl, loaded at kMonsterOverlay):
// the overlay's DATA.BIN file and the address. A subspecies is in its species' overlay. Found by the monster's health, which
// the structure that points to the parts starts with.
struct MonsterParts {
    std::uint32_t monster, file, address;
};
constexpr std::uint32_t kMonsterOverlay = 0x0A1BB000;
constexpr std::array<MonsterParts, 64> kMonsterParts{{
    {1, 5227, 0x0A1D4A18}, {2, 5227, 0x0A1D48E0}, {3, 5235, 0x0A1CD01C}, {4, 5240, 0x0A1CF54C},
    {5, 5245, 0x0A1D20A8}, {6, 5250, 0x0A1C8D3C}, {7, 5255, 0x0A1CA1DC}, {8, 5260, 0x0A1CBB40},
    {9, 5265, 0x0A1CC364}, {10, 5270, 0x0A1C7FDC}, {11, 5277, 0x0A1C41A0}, {12, 5284, 0x0A1CBFF0},
    {13, 5270, 0x0A1C7FDC}, {14, 5284, 0x0A1CBD24}, {15, 5227, 0x0A1D4654}, {16, 5298, 0x0A1CB114},
    {17, 5303, 0x0A1C177C}, {18, 5227, 0x0A1D43C8}, {19, 5313, 0x0A1D7BF4}, {20, 5250, 0x0A1C8B48},
    {21, 5321, 0x0A1C0B1C}, {22, 5328, 0x0A1C5550}, {23, 5335, 0x0A1C90D8}, {24, 5340, 0x0A1CA9B4},
    {25, 5345, 0x0A1CCF64}, {26, 5350, 0x0A1BFDA4}, {27, 5357, 0x0A1C6384}, {28, 5357, 0x0A1C62D0},
    {29, 5367, 0x0A1BF044}, {30, 5374, 0x0A1BFF18}, {31, 5374, 0x0A1BFF18}, {32, 5384, 0x0A1CBAE0},
    {33, 5389, 0x0A1C1928}, {34, 5396, 0x0A1C21E0}, {36, 5410, 0x0A1BEFD4}, {37, 5410, 0x0A1BEFD4},
    {38, 5410, 0x0A1BEFD4}, {39, 5410, 0x0A1BEFD4}, {40, 5426, 0x0A1D9FCC}, {41, 5431, 0x0A1C5BD8},
    {42, 5436, 0x0A1D3CEC}, {43, 5441, 0x0A1D272C}, {44, 5446, 0x0A1D397C}, {45, 5284, 0x0A1CBA18},
    {46, 5454, 0x0A1CAB48}, {47, 5459, 0x0A1CB530}, {48, 5277, 0x0A1C4090}, {49, 5357, 0x0A1C6200},
    {50, 5470, 0x0A1BF890}, {51, 5235, 0x0A1CCDDC}, {52, 5240, 0x0A1CF334}, {53, 5245, 0x0A1D1E28},
    {54, 5260, 0x0A1CB8AC}, {55, 5265, 0x0A1CC19C}, {56, 5298, 0x0A1CAF00}, {57, 5313, 0x0A1D6834},
    {58, 5335, 0x0A1C93AC}, {59, 5384, 0x0A1CB808}, {60, 5504, 0x0A1C50D8}, {61, 5509, 0x0A1C35E8},
    {62, 5514, 0x0A1C1640}, {63, 5519, 0x0A1BD5AC}, {64, 5396, 0x0A1C208C}, {68, 5357, 0x0A1C6200},
}};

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
using Drop = std::array<std::uint16_t, 3>; // item, percent, quantity

class Extractor {
public:
    Extractor(const Input &in, const Layout &layout) : in_(in), at_(layout) {
        text_ = mhfu::wiki::parse_text(in.file(layout.text));
        if (text_.size() < kTextTables || text_[kItemNames].size() < kItems || text_[kMisc].size() <= kSkillNames)
            throw std::runtime_error("the menu text is not the expected one");
        // The release's own text is Japanese; a translated copy has the same tables. Kana and kanji start at 0xE3 in UTF-8.
        std::size_t japanese = 0;
        for (std::size_t i = 1; i <= 100; ++i)
            japanese += std::any_of(text_[kItemNames][i].begin(), text_[kItemNames][i].end(),
                                    [](char c) { const auto b = static_cast<std::uint8_t>(c); return b >= 0xE3 && b < 0xEF; });
        language_ = japanese > 50 ? "ja" : "en";
        lobby_ = in.file(layout.lobby.file);
        quest_ = in.file(layout.quest.file);
        icons_ = decode_icons(in.file(layout.icons));
        if (!in.encode_png) icons_ = {};
    }

    Result run() {
        j_.begin_object().value("schema", kSchemaVersion).value("game", "mhp3").value("disc", in_.disc_id);
        j_.begin_array("languages").item(std::string_view(language_)).end_array();
        items();
        recipes();
        weapons();
        armor();
        skills();
        decorations();
        combinations();
        shops();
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
    std::string summary_, language_;
    std::vector<std::vector<std::string>> text_;
    std::vector<std::uint8_t> lobby_, quest_;
    IconImage icons_;
    std::map<std::uint32_t, std::uint16_t> decoration_items_;                                  // index -> item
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

    std::string string(std::size_t table, std::size_t index) const {
        return index < text_[table].size() ? clean_text(text_[table][index]) : std::string();
    }
    void name(std::string_view key, std::size_t table, std::size_t index) { name(key, string(table, index)); }
    void name(std::string_view key, const std::string &text) { j_.text(key, {{language_, text}}); }
    void materials(std::string_view key, const std::vector<Material> &list) {
        j_.begin_array(key);
        for (const auto &m : list) j_.begin_object().value("item", m.item).value("quantity", m.quantity).end_object();
        j_.end_array();
    }
    static std::vector<Material> read_materials(Bytes r) { // four pairs, 0 for none
        std::vector<Material> out;
        for (std::size_t k = 0; k < 4; ++k) {
            const auto item = le16(r, 4 * k), quantity = le16(r, 4 * k + 2);
            if (item >= kItems) unexpected("a recipe");
            if (item && quantity) out.push_back({item, quantity});
        }
        return out;
    }

    // ---------------------------------------------------------------- icons

    // Sprite `sprite` with palette `palette`, onto square `square` of a sheet `columns` squares wide.
    bool draw(std::vector<std::uint32_t> &sheet, std::uint32_t columns, std::uint32_t square, std::uint32_t sprite, std::uint32_t palette) const {
        if (sprite >= 256 || (palette + 1u) * 16u > icons_.palettes.size()) return false;
        const auto s = bytes(at_.sprites + 8 * sprite, 8);
        const std::uint32_t u = le16(s, 0), v = le16(s, 2);
        if (le16(s, 4) != kIconSize || le16(s, 6) != kIconSize || u + kIconSize > icons_.width || v + kIconSize > icons_.height) return false;
        const std::size_t stride = std::size_t{columns} * kIconSize;
        const std::size_t origin = square / columns * kIconSize * stride + square % columns * kIconSize;
        if (sheet.size() < (square / columns + 1) * kIconSize * stride) sheet.resize((square / columns + 1) * kIconSize * stride);
        for (std::uint32_t y = 0; y < kIconSize; ++y)
            for (std::uint32_t x = 0; x < kIconSize; ++x)
                sheet[origin + y * stride + x] = icons_.palettes[palette * 16u + icons_.pixels[std::size_t{v + y} * icons_.width + u + x]];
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
        const auto table = bytes(at_.items, kItems * kItemSize);
        const auto sprites = bytes(at_.item_icon_sprites, kItemIcons * 4), palettes = bytes(at_.color_palettes, kColours * 4);
        constexpr std::uint32_t kColumns = 16;
        std::map<std::pair<std::uint8_t, std::uint8_t>, std::uint32_t> squares; // (icon, colour)
        std::vector<std::uint32_t> rgba;
        j_.begin_array("items");
        for (std::uint32_t i = 1; i < kItems; ++i) {
            const auto r = Bytes(table).subspan(i * kItemSize, kItemSize);
            const std::uint8_t kind = r[0], icon = r[4], colour = r[5];
            if (kind > 3) unexpected("the item table");
            if (kind == 3) decoration_items_[le16(r, 16)] = static_cast<std::uint16_t>(i);
            j_.begin_object().value("id", i);
            name("name", kItemNames, i);
            name("description", kItemDescriptions, i);
            // The page's types: 2 ammunition, 4 a coating, 1 used in the field (bit 3 of the flags), 0 the others.
            j_.value("rarity", r[1] + 1).value("maxCarry", r[2]).value("type", kind == 1 ? 2 : kind == 2 ? 4 : r[3] & 8 ? 1 : 0);
            j_.value("icon", icon).value("iconColor", colour).value("buy", le32(r, 8)).value("sell", le32(r, 12));
            if (icon < kItemIcons && colour < kColours) {
                const auto next = static_cast<std::uint32_t>(squares.size());
                const auto known = squares.find({icon, colour});
                if (known != squares.end()) j_.value("iconSprite", known->second);
                else if (draw(rgba, kColumns, next, le32(sprites, 4u * icon), le32(palettes, 4u * colour))) {
                    squares[{icon, colour}] = next;
                    j_.value("iconSprite", next);
                }
            }
            j_.end_object();
        }
        j_.end_array();
        sheet("itemIcons", rgba, kColumns, static_cast<std::uint32_t>(squares.size()));
        count("items", kItems - 1);
        count("item icons", squares.size());
    }

    // ---------------------------------------------------------------- equipment

    // A recipe: u8 kind of equipment (0xFF ends the table), u8, u16 id, four pairs of u16 item and quantity.
    template <class Each> void each_recipe(std::uint32_t table, Each each) const {
        for (std::uint32_t k = 0;; ++k) {
            const auto r = bytes(table + k * kRecipeSize, kRecipeSize);
            if (r[0] == 0xFF) return;
            if (k > 1500) unexpected("a table of recipes");
            each(r[0], le16(r, 2), read_materials(Bytes(r).subspan(4)));
        }
    }
    void recipes() {
        const auto add = [&](std::uint32_t kind, std::uint32_t id, std::vector<Material> list) {
            create_[{kind, id}].push_back(std::move(list));
        };
        each_recipe(at_.weapon_recipes, add); // kinds 5 to 17
        each_recipe(at_.armor_recipes, add);  // kinds 0 to 4
    }
    void create(std::uint32_t kind, std::uint32_t id) {
        j_.begin_array("create");
        if (const auto it = create_.find({kind, id}); it != create_.end())
            for (const auto &list : it->second) materials({}, list);
        j_.end_array();
    }

    void element(std::string_view key, std::uint32_t type, std::uint32_t value, std::span<const char *const> types, std::size_t names) {
        if (type == 0 || type >= types.size()) {
            j_.null(key);
            return;
        }
        j_.begin_object(key).value("type", types[type]).value("value", value * 10);
        name("name", kMisc, names + type - 1);
        j_.end_object();
    }
    // The bar's six colours (red to white), each one's length in hits, cut at the weapon's most (150 + 50 per level) and
    // with 50 more, up to 400.
    void sharpness(std::uint8_t bar, std::uint8_t level) {
        const auto raw = bytes(at_.sharpness_bars + 12u * bar, 12);
        const int most = 150 + 50 * level;
        const auto cut = [&](std::string_view key, int limit) {
            j_.begin_array(key);
            int start = 0;
            for (std::size_t k = 0; k < 6; ++k) {
                const int end = std::min<int>(le16(raw, 2 * k), limit);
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
        const auto upgrades = bytes(at_.weapon_upgrades, 18 * 4);
        const auto rarities = bytes(at_.rarity_colors, kRarities * 4), palettes = bytes(at_.color_palettes, kColours * 4);
        const auto class_sprites = bytes(at_.weapon_icon_sprites, kWeaponClasses * 4);
        const auto palette = [&](std::uint32_t rarity) {
            const auto colour = le32(rarities, 4 * rarity);
            if (colour >= kColours) unexpected("the rarity colours");
            return le32(palettes, 4 * colour);
        };
        std::vector<std::uint32_t> rgba;
        bool drawn = !icons_.palettes.empty();
        for (std::uint32_t c = 0; c < kWeaponClasses && drawn; ++c)
            for (std::uint32_t r = 0; r < kRarities && drawn; ++r)
                drawn = c == 5 || draw(rgba, kRarities, c * kRarities + r, le32(class_sprites, 4 * c), palette(r)); // 5: no weapons

        std::uint32_t descriptions = at_.descriptions, n = 0;
        for (const auto k : kArmorDescriptions) descriptions += (kArmor[k].count * 2 + 3) & ~3u;
        j_.begin_array("weapons");
        const auto kinds = [&](std::uint32_t table, std::span<const WeaponKind> list, bool ranged) {
            const std::uint32_t size = ranged ? kRangedSize : kBladeSize;
            for (const auto &k : list) {
                const auto records = bytes(table, k.count * size), described = bytes(descriptions, k.count * 2);
                table += k.count * size;
                descriptions += (k.count * 2 + 3) & ~3u;
                const auto next = bytes(le32(upgrades, 4 * k.kind), k.count * kRecipeSize);
                // The game numbers each class from 1: the page needs one number per weapon.
                const auto unique = [&](std::uint32_t id) { return k.cls * 1000 + id; };
                std::vector<std::vector<std::uint16_t>> into(k.count), from(k.count);
                for (std::uint32_t i = 1; i < k.count; ++i)
                    for (std::size_t s = 8; s < 12; ++s)
                        if (const auto to = le16(next, i * kRecipeSize + 2 * s)) {
                            if (to >= k.count) unexpected("a weapon's upgrades");
                            into[i].push_back(to);
                            from[to].push_back(static_cast<std::uint16_t>(i));
                        }
                for (std::uint32_t i = 1; i < k.count; ++i, ++n) {
                    const auto r = Bytes(records).subspan(i * size, size);
                    if (r[2] >= kRarities) unexpected("a weapon table");
                    j_.begin_object().value("uid", "w" + std::to_string(k.cls) + "-" + std::to_string(i));
                    j_.value("id", unique(i)).value("kind", ranged ? "gun" : "blade").value("class", k.cls);
                    name("className", kMisc, kClassNames + k.cls);
                    name("name", k.text, i);
                    name("description", k.text + 1, le16(described, 2 * i));
                    const auto attack = le16(r, ranged ? 12 : 10);
                    j_.value("rarity", r[2] + 1).value("price", le32(r, ranged ? 8 : 4)).value("rawAttack", attack).value("attack", attack);
                    j_.value("defense", r[ranged ? 14 : 12]).value("affinity", signed8(r[ranged ? 17 : 13])).value("slots", r[ranged ? 16 : 18]);
                    if (drawn) j_.value("iconSprite", k.cls * kRarities + r[2]);
                    if (ranged) {
                        element("element", k.cls == kBow ? r[18] : 0u, r[19], kElements, kElementNames);
                        j_.null("status");
                    } else {
                        // A switch axe's element or status with the sign bit set is its phial's alone: not the weapon's.
                        element("element", r[15] < 128 ? r[14] : 0u, r[15], kElements, kElementNames);
                        element("status", r[17] < 128 ? r[16] : 0u, r[17], kStatus, kStatusNames);
                        sharpness(r[8], r[9]);
                        if (k.cls == kSwitchAxe && r[19] < 6) name("phial", kMisc, kPhialNames + r[19]);
                        if (k.cls == kGunlance) {
                            j_.begin_object("shelling");
                            auto type = string(kMisc, kShellingNames + r[19] % 3);
                            std::erase_if(type, [](char c) { return c == '[' || c == ']'; });
                            name("type", type);
                            j_.value("level", r[19] / 3 + 1).end_object();
                        }
                    }
                    j_.begin_array("upgradeFrom");
                    for (const auto w : from[i]) j_.item(unique(w));
                    j_.end_array().begin_array("upgradeInto");
                    for (const auto w : into[i]) j_.item(unique(w));
                    j_.end_array();
                    materials("upgradeMaterials", read_materials(Bytes(next).subspan(i * kRecipeSize, 16)));
                    create(k.kind, i);
                    j_.end_object();
                }
            }
        };
        kinds(at_.ranged_weapons, kRanged, true);
        kinds(at_.blade_weapons, kBlades, false);
        j_.end_array();
        if (drawn) {
            // A palette's last colour is the one the icon is mostly drawn with.
            j_.begin_array("rarityColors");
            for (std::uint32_t r = 0; r < kRarities; ++r) {
                const auto c = icons_.palettes[palette(r) * 16u + 15];
                char hex[8];
                std::snprintf(hex, sizeof hex, "#%02x%02x%02x", c & 255, c >> 8 & 255, c >> 16 & 255);
                j_.item(std::string_view(hex));
            }
            j_.end_array();
            sheet("weaponIcons", rgba, kRarities, kWeaponClasses * kRarities);
        }
        count("weapons", n);
    }

    void armor() {
        std::array<std::uint32_t, kArmor.size()> described{};
        std::uint32_t at = at_.descriptions, table = at_.armor, n = 0;
        for (const auto k : kArmorDescriptions) described[k] = at, at += (kArmor[k].count * 2 + 3) & ~3u;
        j_.begin_array("armor");
        for (std::size_t k = 0; k < kArmor.size(); ++k) {
            const auto &a = kArmor[k];
            const auto records = bytes(table, a.count * kArmorSize), descriptions = bytes(described[k], a.count * 2);
            table += a.count * kArmorSize;
            for (std::uint32_t i = 1; i < a.count; ++i, ++n) {
                const auto r = Bytes(records).subspan(i * kArmorSize, kArmorSize);
                if (r[5] >= kRarities) unexpected("an armor table");
                j_.begin_object().value("uid", std::string(a.slot) + "-" + std::to_string(i)).value("id", i).value("slot", a.slot);
                name("name", a.text, i);
                name("description", a.text + 1, le16(descriptions, 2 * i));
                j_.value("male", (r[4] & 1) != 0).value("female", (r[4] & 2) != 0);
                j_.value("blademaster", (r[4] & 4) != 0).value("gunner", (r[4] & 8) != 0);
                j_.value("rarity", r[5] + 1).value("price", le32(r, 8)).value("defense", r[12]).value("slots", r[18]);
                j_.begin_object("resistances");
                for (std::size_t e = 0; e < kResistances.size(); ++e) j_.value(kResistances[e], signed8(r[13 + e]));
                j_.end_object().begin_array("skills");
                for (std::size_t s = 28; s < 38; s += 2) points(r[s], r[s + 1]);
                j_.end_array();
                create(a.kind, i);
                j_.end_object();
            }
        }
        j_.end_array();
        count("armor", n);
    }
    void points(std::uint8_t tree, std::uint8_t value) {
        if (tree >= kSkillTrees) unexpected("an equipment's skill");
        if (tree) j_.begin_object().value("tree", tree).value("points", signed8(value)).end_object();
    }

    // ---------------------------------------------------------------- skills, decorations, combinations, shops

    // 7 bytes per tree: the tree, then the skill at -20, -15, -10, +10, +15 and +20 points or more, 0 for none.
    void skills() {
        std::map<std::uint32_t, std::vector<std::uint8_t>> active;
        unsigned last = 0;
        for (std::uint32_t k = 0;; ++k) {
            const auto r = bytes(at_.skill_activations + 7 * k, 7);
            if (r[0] == 0xFF) break;
            if (r[0] >= kSkillTrees) unexpected("the skill table");
            active[r[0]].assign(r.begin() + 1, r.end());
            last = std::max<unsigned>(last, *std::max_element(r.begin() + 1, r.end()));
        }
        j_.begin_array("skillTrees");
        for (std::uint32_t i = 1; i < kSkillTrees; ++i) {
            j_.begin_object().value("id", i);
            name("name", kMisc, kTreeNames + i);
            j_.begin_array("skills");
            if (const auto it = active.find(i); it != active.end()) {
                // From the most points to the fewest, each skill once, at the points it starts at.
                const auto &s = it->second;
                const auto skill = [&](std::size_t k, int at, bool first) {
                    if (s[k] && first) j_.begin_object().value("points", at).value("skill", s[k]).end_object();
                };
                skill(5, 20, s[5] != s[4]), skill(4, 15, s[4] != s[3]), skill(3, 10, true);
                skill(2, -10, true), skill(1, -15, s[1] != s[2]), skill(0, -20, s[0] != s[1]);
            }
            j_.end_array().end_object();
        }
        j_.end_array().begin_array("skills");
        for (unsigned i = 1; i <= last; ++i) {
            j_.begin_object().value("id", i);
            name("name", kMisc, kSkillNames + i);
            j_.end_object();
        }
        j_.end_array();
        count("skill trees", kSkillTrees - 1);
    }

    void decorations() {
        std::map<std::uint32_t, std::vector<std::vector<Material>>> made;
        each_recipe(at_.decoration_recipes, [&](std::uint32_t, std::uint32_t item, std::vector<Material> list) { made[item].push_back(std::move(list)); });
        const auto table = bytes(at_.decorations, kDecorations * 9);
        j_.begin_array("decorations");
        for (const auto &[index, item] : decoration_items_) {
            if (index >= kDecorations) unexpected("a decoration");
            const auto r = Bytes(table).subspan(index * 9, 9);
            j_.begin_object().value("item", item).value("slots", r[0]).begin_array("skills");
            points(r[1], r[2]);
            points(r[3], r[4]);
            j_.end_array().begin_array("create");
            for (const auto &list : made[item]) materials({}, list);
            j_.end_array().end_object();
        }
        j_.end_array();
        count("decorations", decoration_items_.size());
    }

    void combinations() {
        const auto list = bytes(at_.combo_list, kCombos * 4), index = bytes(at_.combo_index, kItems * 2);
        const auto rates = bytes(at_.combo_rates, 7), most = bytes(at_.combo_most, 8), least = bytes(at_.combo_least, 32);
        j_.begin_array("combinations");
        for (std::uint32_t k = 0; k < kCombos; ++k) {
            const std::uint32_t a = le16(list, 4 * k), b = le16(list, 4 * k + 2);
            if (a >= kItems || b >= kItems) unexpected("the combination list");
            // A combination is recorded under one of its two items: u16 the other, u16 the result, u8 rate, u8 quantity.
            std::vector<std::uint8_t> found;
            for (const auto &[under, other] : {std::pair{a, b}, std::pair{b, a}})
                for (std::uint32_t r = 0; r < index[2 * under] && found.empty(); ++r) {
                    const auto record = bytes(at_.combo_records + 10u * (index[2 * under + 1] + r), 10);
                    if (le16(record, 0) == other) found = record;
                }
            if (found.empty() || le16(found, 2) >= kItems || found[4] >= rates.size() || found[5] >= most.size()) unexpected("a combination");
            j_.begin_object().value("number", k + 1).value("a", a).value("b", b).value("result", le16(found, 2)).value("rate", rates[found[4]]);
            const int low = bytes(le32(least, 4u * found[5]), 1)[0], high = most[found[5]];
            if (low != 1 || high != 1) j_.value("min", low).value("max", high);
            j_.end_object();
        }
        j_.end_array();
        count("combinations", kCombos);
    }

    void shops() {
        j_.begin_array("shops");
        for (const auto &[id, table] : {std::pair{"village", at_.shop_village}, std::pair{"guild", at_.shop_guild}}) {
            j_.begin_object().value("id", id).begin_array("stock");
            for (std::uint32_t s = 0; s < kShopStages; ++s) {
                j_.begin_array();
                const auto list = le32(lobby(table + 4 * s, 4), 0);
                for (std::uint32_t k = 0;; ++k) {
                    const auto item = le16(lobby(list + 2 * k, 2), 0);
                    if (item == 0xFFFF) break;
                    if (item == 0 || item >= kItems || k > 200) unexpected("a shop");
                    j_.item(item);
                }
                j_.end_array();
            }
            j_.end_array().end_object();
        }
        j_.end_array();
        count("shops", 2);
    }

    // ---------------------------------------------------------------- monsters and quests

    // Image 3 of the icons' container: the monsters', 42 pixels each, eight to a row, with a palette each. They are in the order
    // of the monsters' ids, one icon for the four Bnahabra; the 61st is the question mark. Two have no palette of their own: they
    // take the one before (told by the pictures, as the code that draws them was not found).
    static constexpr std::uint32_t kMonsterIcon = 42, kMonsterColumns = 8, kUnknownIcon = 60;
    static std::optional<std::uint32_t> monster_icon(std::uint32_t id) {
        if (id >= 1 && id <= 34) return id - 1;
        if (id >= 36 && id <= 39) return 34;
        if (id >= 40 && id <= 64) return id - 5;
        return std::nullopt;
    }
    bool monster_icons() {
        if (!in_.encode_png) return false;
        const auto image = decode_icons(in_.file(at_.icons), 3);
        constexpr std::uint32_t kRows = kUnknownIcon / kMonsterColumns + 1, kWidth = kMonsterColumns * kMonsterIcon, kHeight = kRows * kMonsterIcon;
        if (image.width < kWidth || image.height < kHeight || image.palettes.size() < kUnknownIcon * 16) return false;
        std::vector<std::uint32_t> rgba(std::size_t{kWidth} * kHeight);
        for (std::uint32_t y = 0; y < kHeight; ++y)
            for (std::uint32_t x = 0; x < kWidth; ++x) {
                const auto cell = y / kMonsterIcon * kMonsterColumns + x / kMonsterIcon;
                if (cell > kUnknownIcon) continue;
                const auto palette = cell - (cell >= 23) - (cell >= kUnknownIcon);
                rgba[std::size_t{y} * kWidth + x] = image.palettes[palette * 16 + image.pixels[std::size_t{y} * image.width + x]];
            }
        const auto png = in_.encode_png(kWidth, kHeight, rgba);
        if (png.empty()) return false;
        j_.begin_object("monsterIcons").value("size", kMonsterIcon).value("columns", kMonsterColumns).value("count", kUnknownIcon + 1);
        j_.value("unknown", kUnknownIcon).value("sheet", "data:image/png;base64," + mhfu::wiki::base64(png)).end_object();
        return true;
    }

    void weakness(std::uint32_t monster) {
        const auto at = std::find_if(kMonsterParts.begin(), kMonsterParts.end(), [&](const auto &p) { return p.monster == monster; });
        if (at == kMonsterParts.end()) return;
        const auto overlay = in_.file(at->file);
        constexpr std::size_t kParts = 8, kPartSize = 10;
        if (!overlay.empty()) games::write_weakness(j_, part(overlay, at->address - kMonsterOverlay, kParts * kPartSize, "a monster's parts"));
    }

    void monsters() {
        const bool icons = monster_icons();
        std::size_t n = 0;
        j_.begin_array("monsters");
        for (std::uint32_t i = 1; i < kMonsters; ++i) {
            if (!is_monster(i) || string(kMisc, kMonsterNames + i).empty()) continue;
            j_.begin_object().value("id", i);
            name("name", kMisc, kMonsterNames + i);
            if (const auto icon = monster_icon(i); icons && icon) j_.value("icon", *icon);
            weakness(i);
            j_.end_object();
            ++n;
        }
        j_.end_array();
        count("monsters", n);
    }

    void map_name(std::uint32_t map) {
        if (map >= 1 && map < kMaps) name("mapName", kMisc, kMapNames + map);
    }
    void quests() {
        static constexpr std::array<const char *, 6> kFields{"name", "goal", "failure", "description", "monsters", "client"};
        std::set<std::uint16_t> known;
        j_.begin_array("quests");
        for (auto file = at_.quest_files_first; file <= at_.quest_files_last; ++file) {
            const auto data = in_.file(file);
            if (data.size() < 4) continue;
            const auto end = le32(data, 0); // the offsets end where the first quest starts
            if (end == 0 || end % 4 || end > 4096 || end > data.size()) continue; // not a list of quests
            for (std::uint32_t at = 0; at < end; at += 4) {
                const auto o = le32(data, at);
                if (!o) continue;
                const auto h = part(data, o, 0x48, "a quest");
                const auto id = le16(h, 0x1C);
                if (!known.insert(id).second) continue; // another list of some of the quests
                j_.begin_object().value("id", id).value("file", file).value("level", h[0x1E]);
                j_.value("keyQuest", (le32(h, 0) & (1u << 14)) != 0); // the same quests as the executable's two tables
                j_.value("fee", le32(h, 4)).value("reward", le32(h, 8)).value("minutes", le32(h, 0x10) / 1800).value("map", h[0x20]);
                map_name(h[0x20]);
                if (h[0x28] == 1 || h[0x28] == 2)
                    j_.begin_object("target").value("kind", h[0x28] == 1 ? "monster" : "item").value("id", le16(h, 0x2C))
                        .value("count", le16(h, 0x2E)).end_object();
                const auto block = le32(part(data, le32(h, 0x18), 4, "a quest's text"), 0);
                const auto fields = part(data, block, 24, "a quest's text");
                j_.begin_object("text").begin_object(language_);
                for (std::size_t f = 0; f < kFields.size(); ++f) {
                    std::string s;
                    for (std::size_t c = le32(fields, 4 * f); c < data.size() && data[c]; ++c) s += static_cast<char>(data[c]);
                    j_.value(kFields[f], std::string_view(clean_text(s)));
                }
                j_.end_object().end_object().end_object();
            }
        }
        j_.end_array();
        if (known.empty()) unexpected("the quest list");
        count("quests", known.size());
        quest_data(known);
    }

    static void write(Json &j, const std::vector<Drop> &list) {
        j.begin_array();
        for (const auto &d : list) j.begin_array().item(d[0]).item(d[1]).item(d[2]).end_array();
        j.end_array();
    }
    static void add(std::vector<Drop> &list, unsigned item, unsigned percent, unsigned quantity) {
        if (percent > 100 || item >= kItems) unexpected("a list of rewards");
        if (percent && item) list.push_back({static_cast<std::uint16_t>(item), static_cast<std::uint16_t>(percent), static_cast<std::uint16_t>(quantity)});
    }

    // Each quest's own file, encrypted as Freedom Unite's: its rewards, its large monsters, what its areas give.
    void quest_data(const std::set<std::uint16_t> &known) {
        auto key = bytes(at_.quest_multipliers, 16);
        for (const auto &more : {bytes(at_.quest_moduli, 16), bytes(at_.quest_salt, 16)}) key.insert(key.end(), more.begin(), more.end());
        std::map<std::uint16_t, std::vector<std::uint8_t>> blocks;
        for (auto file = at_.quest_data_first; file <= at_.quest_data_last; ++file) {
            const auto data = in_.file(file);
            if (data.size() < 0xC0 || data.size() > 0x10000) continue;
            std::vector<std::uint8_t> head(data.begin(), data.begin() + 0x28);
            mhfu::wiki::quest_cipher(head, key);
            static constexpr std::string_view kVersion = "v005";
            if (!std::equal(kVersion.begin(), kVersion.end(), head.begin() + 0x24)) continue; // the files between the quests
            auto block = mhfu::wiki::decrypt_quest(data, key);
            if (!block) throw std::runtime_error("quest data file " + std::to_string(file) + " does not decrypt");
            if (block->size() < 0x94) unexpected("a quest's data");
            const auto id = le16(part(*block, le32(*block, 0), 0x24, "a quest's data"), 0x1C);
            if (known.contains(id)) blocks.emplace(id, std::move(*block));
        }
        j_.begin_array("questRewards");
        for (const auto &[id, d] : blocks) {
            j_.begin_object().value("id", id).value("column", d[0x91]).begin_array("lists");
            for (std::size_t a = le32(d, 0x1C);; a += 12) {
                if (le16(part(d, a, 2, "a quest's rewards"), 0) == 0xFFFF) break;
                const auto r = part(d, a, 12, "a quest's rewards");
                if (r[0] > 1 || !(r[1] & 0x80)) continue; // other kinds: given on conditions that are not known
                std::vector<Drop> list;
                for (std::size_t p = le32(r, 8); le16(part(d, p, 2, "a quest's rewards"), 0) != 0xFFFF; p += 6) {
                    const auto e = part(d, p, 6, "a quest's rewards");
                    add(list, le16(e, 2), le16(e, 0), le16(e, 4));
                }
                if (list.empty()) continue;
                j_.begin_object().value("additional", r[0] == 1).begin_array("items");
                for (const auto &e : list) j_.begin_array().item(e[0]).item(e[1]).item(e[2]).end_array();
                j_.end_array().end_object();
            }
            j_.end_array().end_object();
        }
        j_.end_array().begin_array("questMonsters");
        for (const auto &[id, d] : blocks) {
            std::vector<std::uint16_t> found;
            for (std::size_t w = le32(d, 0x20); le32(part(d, w, 4, "a quest's monsters"), 0); w += 16)
                for (std::size_t p = le32(part(d, w, 16, "a quest's monsters"), 12);; p += 0x30) {
                    const auto monster = le16(part(d, p, 2, "a quest's monsters"), 0);
                    if (monster == 0xFFFF) break;
                    if (monster >= kMonsters) unexpected("a quest's monsters");
                    if (std::find(found.begin(), found.end(), monster) == found.end()) found.push_back(monster);
                }
            if (found.empty()) continue;
            j_.begin_object().value("id", id).begin_array("monsters");
            for (const auto m : found) j_.item(m);
            j_.end_array().end_object();
        }
        j_.end_array();
        std::map<std::pair<std::uint32_t, bool>, std::set<std::uint16_t>> gathering; // (map, high rank)
        for (const auto &[id, d] : blocks) {
            if (d[0x91] > 2 || id / 1000 == 20) continue; // training
            gather(d, gathering[{le32(part(d, le32(d, 0), 0x24, "a quest's data"), 0x20) & 0xFF, d[0x91] == 2}]);
        }
        std::size_t places = 0;
        j_.begin_array("gathering");
        for (const auto &[at, items] : gathering) {
            if (items.empty()) continue;
            j_.begin_object().value("map", at.first);
            map_name(at.first);
            j_.value("rank", at.second ? "high" : "low").begin_array("items");
            for (const auto item : items) j_.item(item);
            j_.end_array().end_object();
            ++places;
        }
        j_.end_array();
        count("quest data", blocks.size());
        count("gathering", places);
    }
    // The areas' table is after their gathering points: an offset per area (0 for none) to 8-byte points up to the next
    // area's, each a u32 offset to records of u8 percent, u8 quantity, u16 item up to a 0xFFFFFFFF.
    static void gather(Bytes d, std::set<std::uint16_t> &items) {
        const std::size_t table = le32(d, 0x60);
        if (!table) return;
        std::vector<std::size_t> areas;
        for (std::size_t a = table; a + 4 <= d.size() && areas.size() < 32; a += 4) {
            const auto v = le32(d, a);
            if (v && (v <= 0x94 || v >= table)) break;
            if (v) areas.push_back(v);
        }
        for (const auto area : areas) {
            std::size_t end = table;
            for (const auto other : areas)
                if (other > area) end = std::min(end, other);
            for (std::size_t p = area; p + 8 <= end; p += 8) {
                std::size_t list = le32(d, p);
                if (!list) continue;
                for (;; list += 4) {
                    const auto r = part(d, list, 4, "a gathering point");
                    if (le32(r, 0) == 0xFFFFFFFF) break;
                    if (r[0] > 100 || le16(r, 2) >= kItems) unexpected("a gathering point");
                    if (r[0] && le16(r, 2)) items.insert(le16(r, 2));
                }
            }
        }
    }

    // ---------------------------------------------------------------- drops

    // Columns: 0 the first quests, 1 low rank, 2 high rank.
    void drops() {
        const auto first = quest(at_.reward_first, kMonsters * 4), lists = quest(at_.reward_lists, kRewardLists * 4);
        const auto columns = quest(at_.carve_columns, 12), carves = quest(at_.monster_carves, kMonsters * 4);
        const auto shiny = quest(at_.shiny_drops, kMonsters * 2);
        using Lists = std::array<std::vector<Drop>, 3>;
        const auto carve = [&](std::uint32_t index) { // u8 percent, u8 quantity, u16 item, up to a percent 0xFF
            Lists out;
            for (std::size_t c = 0; c < 3; ++c)
                if (auto p = le32(quest(le32(columns, 4 * c) + 4 * index, 4), 0))
                    for (; quest(p, 1)[0] != 0xFF; p += 4) {
                        const auto r = quest(p, 4);
                        add(out[c], le16(r, 2), r[0], r[1]);
                    }
            return out;
        };
        const auto write_lists = [&](std::string_view key, const Lists &l) {
            if (std::all_of(l.begin(), l.end(), [](const auto &v) { return v.empty(); })) return;
            j_.begin_array(key);
            for (const auto &v : l) {
                if (v.empty()) j_.null();
                else write(j_, v);
            }
            j_.end_array();
        };
        // A monster's records end where the next ones start.
        const auto end_of = [](Bytes table, std::uint32_t start, std::uint32_t none, std::uint32_t end) {
            for (std::uint32_t i = 0; i < kMonsters; ++i)
                if (const auto v = le32(table, 4 * i); v != none && v > start) end = std::min(end, v);
            return end;
        };
        std::size_t n = 0;
        j_.begin_array("monsterDrops");
        for (std::uint32_t m = 1; m < kMonsters; ++m) {
            const auto records = le32(carves, 4 * m), slots = le32(first, 4 * m);
            if (!is_monster(m) || (!records && slots == 0xFFFFFFFF)) continue;
            j_.begin_object().value("monster", m);
            if (records) {
                // u16 list, u8 times. The body's list has the monster's number, the tail's 68 more; the others are not named.
                const auto end = end_of(carves, records, 0, at_.shiny_drops);
                bool body = false, tail = false;
                for (auto a = records; a + 16 <= end; a += 16) {
                    const auto index = le16(quest(a, 16), 0);
                    if (index == m && !body) write_lists("carve", carve(index)), body = true;
                    else if (index == m + 68 && !tail) write_lists("tail", carve(index)), tail = true;
                }
            }
            if (const auto index = le16(shiny, 2 * m)) write_lists("shiny", carve(index));
            if (slots != 0xFFFFFFFF) {
                auto count_slots = (end_of(first, slots, 0xFFFFFFFF, kRewardLists) - slots) / 4;
                if (count_slots && std::find(kConditionalSlot.begin(), kConditionalSlot.end(), m) != kConditionalSlot.end()) --count_slots;
                j_.begin_array("rewards");
                for (std::uint32_t s = 0; s < count_slots; ++s) {
                    Lists l;
                    for (std::uint32_t c = 0; c < 3; ++c)
                        if (auto p = le32(lists, 4 * (slots + 4 * s + c)))
                            for (; le16(quest(p, 2), 0) != 0xFFFF; p += 6) {
                                const auto r = quest(p, 6);
                                add(l[c], le16(r, 2), le16(r, 0), le16(r, 4));
                            }
                    if (std::all_of(l.begin(), l.end(), [](const auto &v) { return v.empty(); })) continue;
                    j_.begin_object();
                    if (s == 0) j_.value("capture", true);
                    else j_.value("part", s);
                    write_lists("lists", l);
                    j_.end_object();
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

IconImage decode_icons(Bytes b, std::uint32_t number) {
    // ".TMH0.14", the image count, then at 16 the images: the size, its format at +24 (4: 4 bits a pixel), width and height
    // at +28, the pixels in blocks of 16 bytes by 8 rows, then a 16-byte header (format 3: RGBA8888, count) and the colours.
    static constexpr std::string_view kMagic = ".TMH0.14";
    if (b.size() < 48 || !std::equal(kMagic.begin(), kMagic.end(), b.begin()) || le32(b, 8) <= number) return {};
    for (; number; --number) {
        const auto size = le32(b, 16);
        if (size < 32 || size > b.size() - 48) return {};
        b = b.subspan(size); // so that the next image is at 16
    }
    if (le32(b, 40) != 4) return {};
    IconImage image{le16(b, 44), le16(b, 46), {}, {}};
    if (!image.width || !image.height || image.width % 32 || image.height % 8 || image.width > 1024 || image.height > 1024) return {};
    const std::size_t row = image.width / 2, palette = 48 + row * image.height;
    if (b.size() < palette + 16 || le32(b, palette + 8) != 3) return {};
    const auto colours = le32(b, palette + 12);
    if (colours == 0 || colours % 16 || colours > 4096 || b.size() - palette - 16 < colours * 4u) return {};
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::size_t at = x / 2;
            const auto v = b[48 + y / 8 * row * 8 + at / 16 * 128 + y % 8 * 16 + at % 16];
            image.pixels.push_back(static_cast<std::uint8_t>(x & 1 ? v >> 4 : v & 15));
        }
    for (std::uint32_t c = 0; c < colours; ++c) image.palettes.push_back(le32(b, palette + 16 + 4u * c));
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
        std::fprintf(stderr, "[mhp3] wiki: %s\n", result.summary.c_str());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[mhp3] --extract-wiki failed: %s\n", e.what());
        return 1;
    }
}

} // namespace mhf::mhp3::wiki
