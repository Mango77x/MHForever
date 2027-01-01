#include "wiki.hpp"

#include "../../mh4u/wiki/json.hpp"
#include "../../shared/monster_weakness.hpp"
#include "iso9660.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace mhf::mhdos::wiki {
namespace {

using Json = mh4u::wiki::Json;
using Bytes = std::span<const std::uint8_t>;
using Buffer = std::vector<std::uint8_t>;

// The game's own counts and sizes.
constexpr std::uint32_t kItems = 921, kItemSize = 24, kBlades = 486, kGuns = 128, kWeaponSize = 24, kArmorSize = 40;
constexpr std::uint32_t kModels = 512, kClasses = 11, kBow = 10, kRarities = 7, kSkillTrees = 82, kSkills = 202;
constexpr std::uint32_t kDecorations = 125, kRecipeSize = 24, kCombos = 189, kTripleCombos = 48, kTriplePairs = 44;
constexpr std::uint32_t kRates = 6, kQuantities = 9, kMonsters = 74, kMaps = 26, kVariants = 6;
constexpr std::uint32_t kStone = 215; // what the lists a monster never gives hold, alone
// A piece's slot, its number in the recipes and how many there are.
struct ArmorKind {
    const char *slot;
    std::uint32_t kind, count;
};
constexpr std::array<ArmorKind, 5> kArmor{{{"head", 2, 253}, {"chest", 3, 243}, {"arms", 4, 238}, {"waist", 5, 237}, {"legs", 0, 236}}};
constexpr std::uint32_t kBladeKind = 6, kGunKind = 7;
constexpr std::array<const char *, 6> kElements{"", "fire", "water", "thunder", "dragon", "ice"};
constexpr std::array<const char *, 4> kStatus{"", "poison", "paralysis", "sleep"};
constexpr std::array<const char *, 5> kResistances{"fire", "water", "thunder", "dragon", "ice"};
constexpr std::array<const char *, 3> kColumns{"low", "high", "training"};

// The shops, by the number the town's code gives the shopkeeper (lobby 0x7A1DD0). A staged one has pairs of u32 stage and
// u32 list, the last stage first, down to a stage 0; the others are lists the code chooses from by what the player has done.
struct Shop {
    const char *id;
    std::uint32_t stages;
    std::array<std::uint32_t, 6> lists;
};
constexpr std::array<Shop, 15> kShops{{
    {"village", 0x80B570, {}},
    {"village_market", 0x80B6D0, {}},
    {"town", 0x80BD70, {}},
    {"shop_10", 0, {0x80B700, 0x80B730}},
    {"shop_11", 0, {0x80B770, 0x80B790, 0x80B7C0}},
    {"shop_12", 0, {0x80B7F0, 0x80B830}},
    {"shop_18", 0, {0x80B870, 0x80B8A0, 0x80B8E0, 0x80B920, 0x80B960, 0x80B9A0}},
    {"shop_40", 0x80BA30, {}},
    {"shop_44", 0, {0x80BA50, 0x80BA80}},
    {"shop_45", 0, {0x80BAD0, 0x80BB00}},
    {"shop_46", 0, {0x80BB40, 0x80BB70}},
    {"shop_66", 0x80BDC8, {}},
    {"shop_80", 0, {0x80BDD0, 0x80BE60}},
    {"shop_93", 0x80BF40, {}},
    {"shop_106", 0x80C030, {}},
}};

// The monsters' icons, six to a row. The table from a monster to its icon was not found: each was told by its picture, which
// is Freedom 2's too (Yama Tsukami's is Freedom Unite's).
constexpr std::uint32_t kMonsterIconSize = 42, kMonsterIconColumns = 6, kMonsterIconCount = 36, kUnknownMonsterIcon = 31;
constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 34> kMonsterIcons{{
    {1, 11},  {5, 20},  {6, 6},   {7, 18},  {11, 10}, {13, 1},  {14, 16}, {15, 12}, {16, 0},
    {17, 13}, {20, 7},  {21, 9},  {22, 14}, {26, 15}, {27, 3},  {28, 4},  {30, 2},  {31, 5},
    {33, 17}, {34, 8},  {40, 19}, {48, 24}, {51, 21}, {52, 22}, {53, 23}, {54, 26}, {58, 30},
    {59, 27}, {60, 26}, {61, 34}, {62, 35}, {64, 28}, {65, 29}, {67, 25}}};

// The icon image: cells of 32 pixels, eight a row, the icon in the 30 in the middle; an item's icon n is in cell n + 1, a
// weapon class's in cell n + 63.
constexpr std::uint32_t kCell = 32, kIconSize = 30, kCellsPerRow = 8, kWeaponCells = 63;

std::uint16_t le16(Bytes b, std::size_t o) { return static_cast<std::uint16_t>(b[o] | b[o + 1] << 8); }
std::uint32_t le32(Bytes b, std::size_t o) { return le16(b, o) | static_cast<std::uint32_t>(le16(b, o + 2)) << 16; }
int signed8(std::uint8_t v) { return static_cast<std::int8_t>(v); }
[[noreturn]] void unexpected(const char *what) { throw std::runtime_error(std::string(what) + " does not look as expected"); }
// `size` bytes of `b` at `o`, checked.
Bytes part(Bytes b, std::size_t o, std::size_t size, const char *what) {
    if (o > b.size() || b.size() - o < size) unexpected(what);
    return b.subspan(o, size);
}
// A string up to its zero.
Bytes string_at(Bytes b, std::size_t o, const char *what) {
    if (o >= b.size()) unexpected(what);
    const auto end = std::find(b.begin() + static_cast<std::ptrdiff_t>(o), b.end(), std::uint8_t{0});
    if (end == b.end()) unexpected(what);
    return b.subspan(o, static_cast<std::size_t>(end - b.begin()) - o);
}

struct Material {
    std::uint16_t item, quantity;
};
using Drop = std::array<std::uint16_t, 3>; // item, percent, quantity
using Lists = std::array<std::vector<Drop>, 3>;

class Module {
public:
    Module(Buffer data, const ModuleAt &at) : data_(std::move(data)), address_(at.address) {
        // "MOW3", the module's number, its address, then the sizes of its code, data and cleared memory.
        if (data_.size() < 64 || le32(data_, 0) != 0x336F574D || le32(data_, 8) != at.address) unexpected("a code module");
    }
    Bytes read(std::uint32_t address, std::size_t size) const {
        if (address < address_) unexpected("a table's address");
        return part(data_, address - address_, size, "a table");
    }
    std::uint32_t word(std::uint32_t address) const { return le32(read(address, 4), 0); }
    std::uint16_t half(std::uint32_t address) const { return le16(read(address, 2), 0); }
    Bytes string(std::uint32_t address) const {
        if (address < address_) unexpected("a text's address");
        return string_at(data_, address - address_, "a text");
    }

private:
    Buffer data_;
    std::uint32_t address_;
};

// A TIM2 image of 4 bits a pixel and 16 colours.
struct Image {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> pixels; // bytes R, G, B, A
};
Image decode_icons(Bytes b) {
    // One entry: u32 count, offset and size.
    const auto head = part(b, 0, 12, "the icon file");
    const auto t = part(b, le32(head, 4), 64, "the icon image");
    static constexpr std::string_view kMagic = "TIM2";
    if (le32(head, 0) != 1 || !std::equal(kMagic.begin(), kMagic.end(), t.begin()) || t[5] != 0) unexpected("the icon image");
    const auto picture = t.subspan(16);
    const std::uint32_t colour_bytes = le32(picture, 4), pixel_bytes = le32(picture, 8), header = le16(picture, 12);
    Image image{le16(picture, 20), le16(picture, 22), {}};
    if (picture[19] != 4 || (picture[18] & 0x3F) != 3 || colour_bytes < 64 || image.width != kCell * kCellsPerRow || image.height > 1024 ||
        pixel_bytes < image.width * image.height / 2)
        unexpected("the icon image");
    const std::size_t at = std::size_t{le32(head, 4)} + 16 + header;
    const auto pixels = part(b, at, pixel_bytes, "the icon image"), colours = part(b, at + pixel_bytes, 64, "the icon image");
    for (std::size_t i = 0; i < std::size_t{image.width} * image.height; ++i) {
        const auto c = le32(colours, 4u * (i & 1 ? pixels[i / 2] >> 4 : pixels[i / 2] & 15));
        // The console's alpha goes up to 0x80; this image has 0xFF for the opaque colours.
        image.pixels.push_back((c & 0xFFFFFF) | std::min<std::uint32_t>(255, (c >> 24) * 2) << 24);
    }
    return image;
}

// The monsters' icons: a TIM2 of 8 bits a pixel and 256 colours, 256 by 256. The console keeps the colours of such a palette
// with the second and third eight of every 32 exchanged.
Image decode_monster_icons(Bytes b) {
    static constexpr std::string_view kMagic = "TIM2";
    const auto head = part(b, 0, 64, "the monster icons");
    if (!std::equal(kMagic.begin(), kMagic.end(), head.begin()) || head[5] != 0) unexpected("the monster icons");
    const auto picture = head.subspan(16);
    const std::uint32_t pixel_bytes = le32(picture, 8), header = le16(picture, 12);
    Image image{le16(picture, 20), le16(picture, 22), {}};
    if (picture[19] != 5 || picture[18] != 3 || le32(picture, 4) != 1024 || image.width != 256 || image.height != 256 || pixel_bytes != 65536)
        unexpected("the monster icons");
    const auto pixels = part(b, 16 + header, pixel_bytes, "the monster icons");
    const auto colours = part(b, std::size_t{16} + header + pixel_bytes, 1024, "the monster icons");
    for (const std::uint32_t p : pixels) {
        const std::uint32_t half = p & 0x18, c = le32(colours, 4 * (half == 8 || half == 16 ? p ^ 0x18 : p));
        image.pixels.push_back((c & 0xFFFFFF) | std::min<std::uint32_t>(255, (c >> 24) * 2) << 24);
    }
    return image;
}

class Extractor {
public:
    Extractor(const Input &in, const Layout &layout)
        : in_(in), at_(layout), menu_(in.module(layout.menu.file), layout.menu), town_(in.module(layout.town.file), layout.town),
          field_(in.module(layout.field.file), layout.field) {
        if (in.jis_table.size() != 0x20000) unexpected("the disc's character table");
        // The release's own names are in Shift-JIS, whose double bytes start at 0x81; the translation's are mostly ASCII.
        std::size_t japanese = 0;
        for (std::uint32_t i = 1; i <= 100; ++i) {
            const auto s = menu_.string(menu_.word(at_.item_names + 4 * i));
            japanese += !s.empty() && s[0] >= 0x81;
        }
        language_ = japanese > 50 ? "ja" : "en";
        if (in.encode_png) icons_ = decode_icons(unpack(in.file(layout.icons)));
    }

    Result run() {
        j_.begin_object().value("schema", kSchemaVersion).value("game", "mhdos");
        j_.value("disc", language_ == "ja" ? "SLPM-66280" : "SLPM-66280-EN");
        j_.begin_array("languages").item(std::string_view(language_)).end_array();
        items();
        recipes();
        weapons();
        armor();
        skills();
        decorations();
        combinations();
        shops();
        quests();
        drops();
        monsters();
        j_.end_object();
        return {j_.str(), summary_};
    }

private:
    const Input &in_;
    const Layout &at_;
    Module menu_, town_, field_;
    Json j_;
    std::string summary_, language_;
    Image icons_;
    std::map<std::uint32_t, std::uint16_t> decoration_items_;                                            // index -> item
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::vector<Material>>> create_; // (kind, id)
    std::set<std::uint32_t> known_monsters_; // those that give something or are in a quest

    void count(const char *what, std::size_t n) {
        summary_ += (summary_.empty() ? "" : ", ") + std::string(what) + " " + std::to_string(n);
    }

    // ---------------------------------------------------------------- text

    std::string string(std::uint32_t table, std::uint32_t index) const {
        const auto address = menu_.word(table + 4 * index);
        return address ? to_utf8(menu_.string(address), in_.jis_table) : std::string();
    }
    void name(std::string_view key, const std::string &text) { j_.text(key, {{language_, text}}); }
    // The entries the game keeps for nothing: "dummy" in both copies.
    static bool dummy(const std::string &text) {
        return text.empty() || text.find("ダミー") != std::string::npos || text.starts_with("Dummy") || text.starts_with("dummy") ||
               text.starts_with("－－");
    }
    void equipment_description(std::uint32_t index) {
        std::string text;
        for (std::uint32_t line = 0; line < 4; ++line) {
            const auto s = string(at_.equipment_descriptions + 16 * index, line);
            if (!s.empty()) text += (text.empty() ? "" : "\n") + s;
        }
        name("description", text);
    }

    // ---------------------------------------------------------------- icons

    // Cell `cell` of the icon image in `colour` (0xRRGGBB), onto square `square` of a sheet `columns` squares wide.
    void draw(std::vector<std::uint32_t> &sheet, std::uint32_t columns, std::uint32_t square, std::uint32_t cell, std::uint32_t colour) const {
        const std::uint32_t x0 = cell % kCellsPerRow * kCell + 1, y0 = cell / kCellsPerRow * kCell + 1;
        if (y0 + kIconSize > icons_.height) unexpected("an icon");
        const std::size_t stride = std::size_t{columns} * kIconSize;
        const std::size_t origin = square / columns * kIconSize * stride + square % columns * kIconSize;
        if (sheet.size() < (square / columns + 1) * kIconSize * stride) sheet.resize((square / columns + 1) * kIconSize * stride);
        for (std::uint32_t y = 0; y < kIconSize; ++y)
            for (std::uint32_t x = 0; x < kIconSize; ++x) {
                const auto p = icons_.pixels[std::size_t{y0 + y} * icons_.width + x0 + x];
                const auto by = [&](unsigned from, unsigned with) { return (p >> from & 255) * (colour >> with & 255) / 255 << from; };
                sheet[origin + y * stride + x] = (p & 0xFF000000) | by(0, 16) | by(8, 8) | by(16, 0);
            }
    }
    void sheet(std::string_view key, const std::vector<std::uint32_t> &rgba, std::uint32_t columns, std::uint32_t squares) {
        if (!squares) return;
        const std::uint32_t width = columns * kIconSize;
        const auto png = in_.encode_png(width, static_cast<std::uint32_t>(rgba.size() / width), rgba);
        if (png.empty()) return;
        j_.begin_object(key).value("size", kIconSize).value("columns", columns).value("count", squares);
        j_.value("sheet", "data:image/png;base64," + base64(png)).end_object();
    }

    // ---------------------------------------------------------------- items

    void items() {
        constexpr std::uint32_t kSheetColumns = 16, kColours = 11, kIcons = 54;
        const auto table = menu_.read(at_.items, kItems * kItemSize);
        std::map<std::pair<std::uint8_t, std::uint8_t>, std::uint32_t> squares; // (icon, colour)
        std::vector<std::uint32_t> rgba;
        std::size_t n = 0;
        j_.begin_array("items");
        for (std::uint32_t i = 1; i < kItems; ++i) {
            const auto r = table.subspan(i * kItemSize, kItemSize);
            if (r[1] > 4 || r[2] > 7 || r[5] >= kIcons || r[6] >= kColours) unexpected("the item table");
            if (const auto index = le16(r, 22)) decoration_items_[index] = static_cast<std::uint16_t>(i);
            const auto text = string(at_.item_names, i);
            if (dummy(text)) continue;
            j_.begin_object().value("id", i);
            name("name", text);
            name("description", string(at_.item_descriptions, i));
            j_.value("rarity", r[2] + 1);
            if (r[3] != 255) j_.value("maxCarry", r[3]); // 255: no limit
            j_.value("type", r[1]).value("icon", r[5]).value("iconColor", r[6]).value("buy", le32(r, 12)).value("sell", le32(r, 16));
            if (in_.encode_png) {
                const auto [square, added] = squares.try_emplace({r[5], r[6]}, static_cast<std::uint32_t>(squares.size()));
                if (added) draw(rgba, kSheetColumns, square->second, r[5] + 1u, menu_.word(at_.item_colours + 4u * r[6]) & 0xFFFFFF);
                j_.value("iconSprite", square->second);
            }
            j_.end_object();
            ++n;
        }
        j_.end_array();
        if (in_.encode_png) sheet("itemIcons", rgba, kSheetColumns, static_cast<std::uint32_t>(squares.size()));
        count("items", n);
        count("item icons", squares.size());
    }

    // ---------------------------------------------------------------- equipment

    void materials(std::string_view key, const std::vector<Material> &list) {
        j_.begin_array(key);
        for (const auto &m : list) j_.begin_object().value("item", m.item).value("quantity", m.quantity).end_object();
        j_.end_array();
    }
    // `most` pairs of u16 item and u16 quantity, 0 for none. The high byte of a quantity is `flag` at most.
    static std::vector<Material> read_materials(Bytes r, std::size_t most, unsigned flag = 0) {
        std::vector<Material> out;
        for (std::size_t k = 0; k < most; ++k) {
            const unsigned item = le16(r, 4 * k), quantity = r[4 * k + 2];
            if (item >= kItems || quantity > 99 || r[4 * k + 3] > flag) unexpected("a recipe");
            if (item && quantity) out.push_back({static_cast<std::uint16_t>(item), static_cast<std::uint16_t>(quantity)});
        }
        return out;
    }
    // A recipe: u8 kind of equipment (0xFF ends the table), u8, u16 id, four materials, then a u8 not known.
    void recipes() {
        for (const auto table : {at_.armor_recipes, at_.weapon_recipes})
            for (std::uint32_t k = 0;; ++k) {
                if (k > 2000) unexpected("a table of recipes");
                const auto r = town_.read(table + k * kRecipeSize, kRecipeSize);
                if (r[0] == 0xFF) break;
                if (r[0] > kGunKind) unexpected("a recipe");
                create_[{r[0], le16(r, 2)}].push_back(read_materials(r.subspan(4), 4));
            }
    }
    void create(std::uint32_t kind, std::uint32_t id) {
        j_.begin_array("create");
        if (const auto it = create_.find({kind, id}); it != create_.end())
            for (const auto &list : it->second) materials({}, list);
        j_.end_array();
    }
    void points(std::uint8_t tree, std::uint8_t value) {
        if (tree >= kSkillTrees) unexpected("an equipment's skill");
        if (tree) j_.begin_object().value("tree", tree).value("points", signed8(value)).end_object();
    }

    void element(std::string_view key, std::uint32_t type, std::uint32_t value, std::span<const char *const> types, std::uint32_t names) {
        if (type >= types.size()) unexpected("a weapon's element");
        if (type == 0) {
            j_.null(key);
            return;
        }
        j_.begin_object(key).value("type", types[type]).value("value", value * 10);
        name("name", string(names, type - 1));
        j_.end_object();
    }
    // The bar's six colours (red to purple), each one's length in hits, cut at the weapon's most (150 + 50 per level) and
    // with 50 more, up to 400.
    void sharpness(std::uint32_t cls, std::uint32_t bar, int level) {
        const auto raw = menu_.read(menu_.word(at_.sharpness_bars + 4 * cls) + 12 * bar, 12);
        const int most = 150 + 50 * level;
        if (bar > 7 || most > 400) unexpected("a weapon's sharpness");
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

    std::uint32_t rarity_colour(std::uint32_t rarity) const {
        return menu_.word(at_.rarity_palette + 4u * menu_.read(at_.rarity_colours + rarity, 1)[0]) & 0xFFFFFF;
    }

    void weapons() {
        const auto classes = menu_.read(at_.weapon_classes, kModels);
        std::size_t n = 0;
        j_.begin_array("weapons");
        for (const bool blade : {true, false}) {
            const std::uint32_t total = blade ? kBlades : kGuns, names = blade ? at_.blade_names : at_.gun_names;
            const auto table = menu_.read(blade ? at_.blades : at_.guns, total * kWeaponSize);
            const auto upgrades = town_.read(blade ? at_.blade_upgrades : at_.gun_upgrades, total * kRecipeSize);
            // Three materials, then the weapons this one becomes (four u16, 0 for none).
            std::vector<std::vector<std::uint16_t>> into(total), from(total);
            for (std::uint32_t i = 1; i < total; ++i)
                for (std::size_t s = 6; s < 10; ++s)
                    if (const auto to = le16(upgrades, i * kRecipeSize + 2 * s)) {
                        if (to >= total) unexpected("a weapon's upgrades");
                        into[i].push_back(to);
                        from[to].push_back(static_cast<std::uint16_t>(i));
                    }
            for (std::uint32_t i = 1; i < total; ++i) {
                const auto text = string(names, i);
                if (dummy(text)) continue;
                const auto r = table.subspan(i * kWeaponSize, kWeaponSize);
                const auto model = le16(r, 0);
                if (model >= kModels || r[2] >= kRarities) unexpected("a weapon table");
                const std::uint32_t cls = classes[model];
                if (cls >= kClasses) unexpected("a weapon's class");
                const std::uint32_t attack = le16(r, blade ? 10 : 8);
                j_.begin_object().value("uid", (blade ? "b" : "g") + std::to_string(i)).value("id", i);
                j_.value("kind", blade ? "blade" : "gun").value("class", cls);
                name("className", string(at_.class_names, cls));
                name("name", text);
                equipment_description((blade ? 0 : kBlades) + i);
                j_.value("rarity", r[2] + 1).value("price", le32(r, 4)).value("rawAttack", attack);
                j_.value("attack", attack * menu_.word(at_.attack_multipliers + 4 * cls) / 100);
                j_.value("defense", r[blade ? 12 : 10]).value("affinity", signed8(r[13])).value("slots", r[blade ? 18 : 12]);
                if (in_.encode_png) j_.value("iconSprite", cls * kRarities + r[2]);
                if (blade) {
                    element("element", r[14], r[15], kElements, at_.element_names);
                    element("status", r[16], r[17], kStatus, at_.element_names + 4 * (kElements.size() - 1));
                    sharpness(cls, r[8], r[9]);
                } else {
                    element("element", cls == kBow ? r[16] : 0u, r[17], kElements, at_.element_names);
                    j_.null("status");
                }
                j_.begin_array("upgradeFrom");
                for (const auto w : from[i]) j_.item(w);
                j_.end_array().begin_array("upgradeInto");
                for (const auto w : into[i]) j_.item(w);
                j_.end_array();
                materials("upgradeMaterials", read_materials(upgrades.subspan(i * kRecipeSize, 12), 3));
                create(blade ? kBladeKind : kGunKind, i);
                j_.end_object();
                ++n;
            }
        }
        j_.end_array().begin_array("rarityColors");
        for (std::uint32_t r = 0; r < kRarities; ++r) {
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%06x", static_cast<unsigned>(rarity_colour(r)));
            j_.item(std::string_view(hex));
        }
        j_.end_array();
        if (in_.encode_png) {
            std::vector<std::uint32_t> rgba;
            for (std::uint32_t k = 0; k < kClasses * kRarities; ++k) draw(rgba, kRarities, k, kWeaponCells + k / kRarities, rarity_colour(k % kRarities));
            sheet("weaponIcons", rgba, kRarities, kClasses * kRarities);
        }
        count("weapons", n);
    }

    void armor() {
        std::uint32_t described = kBlades + kGuns;
        std::size_t n = 0;
        j_.begin_array("armor");
        for (std::size_t k = 0; k < kArmor.size(); ++k) {
            const auto &a = kArmor[k];
            const auto table = menu_.read(at_.armor[k], a.count * kArmorSize);
            for (std::uint32_t i = 1; i < a.count; ++i) {
                const auto text = string(at_.armor_names[k], i);
                if (dummy(text)) continue;
                const auto r = table.subspan(i * kArmorSize, kArmorSize);
                if (r[2] > 15 || r[3] >= kRarities || r[17] > 3) unexpected("an armor table");
                j_.begin_object().value("uid", std::string(a.slot) + "-" + std::to_string(i)).value("id", i).value("slot", a.slot);
                name("name", text);
                equipment_description(described + i);
                j_.value("male", (r[2] & 1) != 0).value("female", (r[2] & 2) != 0);
                j_.value("blademaster", (r[2] & 4) != 0).value("gunner", (r[2] & 8) != 0);
                j_.value("rarity", r[3] + 1).value("price", le32(r, 4)).value("defense", r[8]).value("slots", r[17]);
                j_.begin_object("resistances");
                for (std::size_t e = 0; e < kResistances.size(); ++e) j_.value(kResistances[e], signed8(r[9 + e]));
                j_.end_object().begin_array("skills");
                for (std::size_t s = 30; s < 40; s += 2) points(r[s], r[s + 1]);
                j_.end_array();
                create(a.kind, i);
                j_.end_object();
                ++n;
            }
            described += a.count;
        }
        j_.end_array();
        count("armor", n);
    }

    // ---------------------------------------------------------------- skills, decorations, combinations, shops

    // u16 tree, then six pairs of s8 points and u8 skill: three below zero, the lowest first, and three above.
    void skills() {
        std::map<std::uint32_t, std::vector<std::pair<int, unsigned>>> active;
        for (std::uint32_t k = 0;; ++k) {
            const auto r = menu_.read(at_.skill_activations + 16 * k, 16);
            const auto tree = le16(r, 0);
            if (tree == 0xFFFF) break;
            if (tree >= kSkillTrees || k >= kSkillTrees) unexpected("the skill table");
            // Each skill once, at the points it starts at, from the most points to the fewest.
            std::vector<std::pair<int, unsigned>> above, below;
            const auto add = [&](std::vector<std::pair<int, unsigned>> &list, std::size_t pair) {
                const unsigned skill = r[3 + 2 * pair];
                if (skill >= kSkills) unexpected("a skill");
                if (skill && (list.empty() || list.back().second != skill)) list.emplace_back(signed8(r[2 + 2 * pair]), skill);
            };
            for (const std::size_t pair : {3, 4, 5}) add(above, pair);
            for (const std::size_t pair : {2, 1, 0}) add(below, pair);
            std::reverse(above.begin(), above.end());
            above.insert(above.end(), below.begin(), below.end());
            active[tree] = std::move(above);
        }
        j_.begin_array("skillTrees");
        for (std::uint32_t i = 1; i < kSkillTrees; ++i) {
            j_.begin_object().value("id", i);
            name("name", string(at_.tree_names, i));
            j_.begin_array("skills");
            for (const auto &[at, skill] : active[i]) j_.begin_object().value("points", at).value("skill", skill).end_object();
            j_.end_array().end_object();
        }
        j_.end_array().begin_array("skills");
        for (std::uint32_t i = 1; i < kSkills; ++i) {
            j_.begin_object().value("id", i);
            name("name", string(at_.skill_names, i));
            j_.end_object();
        }
        j_.end_array();
        count("skill trees", kSkillTrees - 1);
        count("skills", kSkills - 1);
    }

    void decorations() {
        std::map<std::uint32_t, std::vector<std::vector<Material>>> made;
        for (std::uint32_t k = 0;; ++k) {
            const auto r = town_.read(at_.decoration_recipes + 18 * k, 18);
            if (le16(r, 0) == 0) break;
            if (k > 500 || le16(r, 0) >= kItems) unexpected("a decoration's recipe");
            made[le16(r, 0)].push_back(read_materials(r.subspan(2), 4, 1));
        }
        std::size_t n = 0;
        j_.begin_array("decorations");
        for (const auto &[index, item] : decoration_items_) {
            if (index >= kDecorations) unexpected("a decoration");
            const auto r = menu_.read(at_.decorations + 16 * index, 16);
            if (r[0] < 1 || r[0] > 3) unexpected("a decoration");
            if (!r[8] && !r[10]) continue; // a plain jewel, and two the game does not use
            j_.begin_object().value("item", item).value("slots", r[0]).begin_array("skills");
            points(r[8], r[9]);
            points(r[10], r[11]);
            j_.end_array().begin_array("create");
            for (const auto &list : made[item]) materials({}, list);
            j_.end_array().end_object();
            ++n;
        }
        j_.end_array();
        count("decorations", n);
    }

    // The rest of a combination, from its record: u16 other item, u16 result, u8 rate, u8 quantity.
    void combination(Bytes r) {
        if (le16(r, 0) >= kItems || le16(r, 2) >= kItems || r[4] >= kRates || r[5] >= kQuantities) unexpected("a combination");
        j_.value("result", le16(r, 2)).value("rate", menu_.read(at_.combo_rates + r[4], 1)[0]);
        const int least = menu_.read(menu_.word(at_.combo_least + 4u * r[5]), 1)[0], most = menu_.read(at_.combo_most + r[5], 1)[0];
        if (least != 1 || most != 1) j_.value("min", least).value("max", most);
        j_.end_object();
    }
    void combinations() {
        // Each is recorded under the first of its items.
        std::uint32_t n = 0;
        j_.begin_array("combinations");
        for (std::uint32_t i = 1; i < kItems; ++i) {
            const auto [records, first] = pair_at(at_.combo_index + 2 * i);
            for (std::uint32_t k = first; k < first + records; ++k) {
                if (k >= kCombos) unexpected("a combination");
                const auto r = menu_.read(at_.combos + 8 * k, 8);
                j_.begin_object().value("number", k + 1).value("a", i).value("b", le16(r, 0));
                combination(r);
                ++n;
            }
        }
        j_.end_array();
        if (n != kCombos) unexpected("the combinations");
        count("combinations", n);
        n = 0;
        j_.begin_array("tripleCombinations");
        for (std::uint32_t i = 1; i < kItems; ++i) {
            const auto [pairs, first] = pair_at(at_.triple_index + 2 * i);
            for (std::uint32_t p = first; p < first + pairs; ++p) {
                if (p >= kTriplePairs + kTripleCombos) unexpected("a combination of three items");
                const auto second = menu_.read(at_.triple_pairs + 4 * p, 4);
                if (le16(second, 0) >= kItems) unexpected("a combination of three items");
                for (std::uint32_t k = second[3]; k < std::uint32_t{second[3]} + second[2]; ++k) {
                    if (k >= kTripleCombos) unexpected("a combination of three items");
                    const auto r = menu_.read(at_.triple_combos + 8 * k, 8);
                    if (le16(r, 0) == 0) continue;
                    j_.begin_object().value("number", k + 1).value("a", i).value("b", le16(second, 0)).value("c", le16(r, 0));
                    combination(r);
                    ++n;
                }
            }
        }
        j_.end_array();
        count("combinations of three", n);
    }
    std::pair<std::uint32_t, std::uint32_t> pair_at(std::uint32_t address) const {
        const auto r = menu_.read(address, 2);
        return {r[0], r[1]};
    }

    void stock(std::uint32_t list) {
        j_.begin_array();
        for (std::uint32_t k = 0;; ++k) {
            const auto item = town_.half(list + 2 * k);
            if (item == 0) break;
            if (item >= kItems || k > 200) unexpected("a shop");
            j_.item(item);
        }
        j_.end_array();
    }
    void shops() {
        j_.begin_array("shops");
        for (const auto &shop : kShops) {
            std::vector<std::uint32_t> lists;
            if (shop.stages) {
                for (std::uint32_t at = shop.stages;; at += 8) {
                    lists.push_back(town_.word(at + 4));
                    if (town_.word(at) == 0) break;
                    if (lists.size() > 16) unexpected("a shop");
                }
                std::reverse(lists.begin(), lists.end());
            } else {
                for (const auto list : shop.lists)
                    if (list) lists.push_back(list);
            }
            j_.begin_object().value("id", shop.id).begin_array("stock");
            for (const auto list : lists) stock(list);
            j_.end_array().end_object();
        }
        j_.end_array();
        count("shops", kShops.size());
    }

    // ---------------------------------------------------------------- quests

    static void write(Json &j, const std::vector<Drop> &list, bool quantity) {
        j.begin_array();
        for (const auto &d : list) {
            j.begin_array().item(d[0]).item(d[1]);
            if (quantity) j.item(d[2]);
            j.end_array();
        }
        j.end_array();
    }
    static void add(std::vector<Drop> &list, unsigned item, unsigned percent, unsigned quantity) {
        if (percent > 100 || item >= kItems || quantity > 99) unexpected("a list of rewards");
        if (percent && item) list.push_back({static_cast<std::uint16_t>(item), static_cast<std::uint16_t>(percent), static_cast<std::uint16_t>(quantity)});
    }

    struct Quest {
        std::uint32_t id = 0, file = 0, map = 0, column = 0;
        Bytes data, header;
    };
    // Where a quest is taken, by its number (the guild girl's module lists the quests in these groups).
    static const char *group(std::uint32_t id) {
        return id < 1000 ? "village_training" : id < 5000 ? "village" : id < 10000 ? "village_urgent" : id < 11000 ? "town_training"
             : id < 12000 ? "town_low" : id < 15000 ? "town_high" : id < 20000 ? "town_test" : id < 25000 ? "town_defense" : "town_tournament";
    }

    void quests() {
        const auto archive = in_.file(at_.quests);
        const auto files = le32(part(archive, 0, 8, "the quest archive"), 4);
        if (files == 0 || files % kVariants || files > 10000) unexpected("the quest archive");
        // Six files per quest: day then night, each in the warm season, the cold one and the breeding one. What the wiki
        // reads is the same in all six, but for what the areas give.
        std::vector<Quest> quests;
        std::set<std::uint32_t> known;
        std::map<std::uint32_t, std::set<std::uint16_t>> gathering; // by map
        for (std::uint32_t file = 0; file < files; file += kVariants) {
            Quest q;
            for (std::uint32_t v = 0; v < kVariants; ++v) {
                const auto data = archive_file(archive, file + v);
                const auto offsets = part(data, 0, 0x74, "a quest");
                const auto header = part(data, le32(offsets, 0), 0x44, "a quest");
                const std::uint32_t id = le16(header, 0x2A);
                if (v == 0) {
                    // One quest's files are laid out in another way, with a number already used: a test left there.
                    if (!known.insert(id).second) break;
                    q = {id, file, le32(header, 0x20), offsets[0x5C], data, header};
                    if (q.map >= kMaps || q.column >= kColumns.size()) unexpected("a quest");
                } else if (id != q.id) {
                    unexpected("a quest's six files");
                }
                // The night's files are on the map's night twin: the place keeps the day's number.
                if (q.column < 2 && id >= 1000) gather(data, gathering[q.map]);
            }
            if (!q.data.empty()) quests.push_back(q);
        }
        std::stable_sort(quests.begin(), quests.end(), [](const Quest &a, const Quest &b) { return a.id < b.id; });
        j_.begin_array("quests");
        for (const auto &q : quests) quest(q);
        j_.end_array().begin_array("questRewards");
        for (const auto &q : quests) quest_rewards(q);
        j_.end_array().begin_array("questMonsters");
        for (const auto &q : quests) quest_monsters(q);
        j_.end_array().begin_array("gathering");
        std::size_t places = 0;
        for (const auto &[map, items] : gathering) {
            if (items.empty()) continue;
            j_.begin_object().value("map", map);
            name("mapName", string(at_.map_names, map));
            // Low and high rank quests on a map hold the same lists: which ones a rank uses is not known.
            j_.value("rank", "all").begin_array("items");
            for (const auto item : items) j_.item(item);
            j_.end_array().end_object();
            ++places;
        }
        j_.end_array();
        count("quests", quests.size());
        count("gathering", places);
    }

    std::string quest_text(const Quest &q, std::size_t field) const {
        const auto fields = part(q.data, le32(q.header, 0x24), 32, "a quest's text");
        return to_utf8(string_at(q.data, le32(fields, 4 * field), "a quest's text"), in_.jis_table);
    }
    void quest(const Quest &q) {
        const auto &h = q.header;
        const auto one_line = [](std::string s) {
            std::replace(s.begin(), s.end(), '\n', ' ');
            return s;
        };
        j_.begin_object().value("id", q.id).value("file", q.file).value("group", group(q.id)).value("level", le16(h, 4));
        j_.value("fee", le32(h, 8)).value("reward", le32(h, 0xC)).value("minutes", le32(h, 0x1C) / 1800).value("map", q.map);
        name("mapName", string(at_.map_names, q.map));
        // What to do: bit 0 a monster, 2 alone items to bring. The two sub-quests' are the same, 8 bytes further each.
        const auto goal = le32(h, 0x2C);
        if (goal & 1 || goal == 2) {
            const auto id = le16(h, 0x30);
            if (id >= (goal & 1 ? kMonsters : kItems)) unexpected("a quest's goal");
            j_.begin_object("target").value("kind", goal & 1 ? "monster" : "item").value("id", id).value("count", le16(h, 0x32)).end_object();
        }
        j_.begin_object("text").begin_object(language_);
        j_.value("name", std::string_view(one_line(quest_text(q, 0)))).value("goal", std::string_view(one_line(quest_text(q, 1))));
        std::string sub;
        for (const std::size_t s : {0, 1})
            if (le32(h, 0x34 + 8 * s)) sub += (sub.empty() ? "" : "\n") + one_line(quest_text(q, 2 + s));
        if (!sub.empty()) j_.value("subGoal", std::string_view(sub));
        j_.value("failure", std::string_view(quest_text(q, 5))).value("client", std::string_view(one_line(quest_text(q, 6))));
        j_.value("description", std::string_view(quest_text(q, 7))).end_object().end_object().end_object();
    }
    // u8 kind, u8 0x80, u16, u32 list up to a 0xFFFF; a list is u16 percent, u16 item, u16 quantity. Kind 0 is always given,
    // 1 for the main goal, 2 and 3 for the sub-quests; without 0x80, conditions of its own that the wiki leaves out.
    void quest_rewards(const Quest &q) {
        j_.begin_object().value("id", q.id).value("column", q.column).begin_array("lists");
        for (std::size_t a = le32(q.data, 0xC), n = 0;; a += 8, ++n) {
            if (le16(part(q.data, a, 2, "a quest's rewards"), 0) == 0xFFFF) break;
            const auto r = part(q.data, a, 8, "a quest's rewards");
            if (n > 40) unexpected("a quest's rewards");
            if (r[1] != 0x80 || r[0] > 3) continue;
            std::vector<Drop> list;
            for (std::size_t p = le32(r, 4); le16(part(q.data, p, 2, "a quest's rewards"), 0) != 0xFFFF; p += 6) {
                const auto e = part(q.data, p, 6, "a quest's rewards");
                add(list, le16(e, 2), le16(e, 0), le16(e, 4));
            }
            if (list.empty()) continue;
            j_.begin_object().value("additional", false);
            if (r[0] > 1) j_.value("subquest", true);
            j_.begin_array("items");
            for (const auto &e : list) j_.begin_array().item(e[0]).item(e[1]).item(e[2]).end_array();
            j_.end_array().end_object();
        }
        j_.end_array().end_object();
    }
    // Waves of large monsters: 16 bytes, up to a u32 0; +8 four u32 monsters, 0 or 0xFFFFFFFF for none.
    void quest_monsters(const Quest &q) {
        std::vector<std::uint32_t> found;
        for (std::size_t w = le32(q.data, 0x18), n = 0; w; w += 16, ++n) {
            if (le32(part(q.data, w, 4, "a quest's monsters"), 0) == 0) break;
            if (n > 16) unexpected("a quest's monsters");
            const auto list = part(q.data, le32(part(q.data, w, 16, "a quest's monsters"), 8), 16, "a quest's monsters");
            for (std::size_t k = 0; k < 4; ++k) {
                const auto monster = le32(list, 4 * k);
                if (monster == 0xFFFFFFFF) break;
                if (monster >= kMonsters) unexpected("a quest's monsters");
                if (monster && std::find(found.begin(), found.end(), monster) == found.end()) found.push_back(monster);
            }
        }
        if (found.empty()) return;
        known_monsters_.insert(found.begin(), found.end());
        j_.begin_object().value("id", q.id).begin_array("monsters");
        for (const auto m : found) j_.item(m);
        j_.end_array().end_object();
    }
    // The gathering lists: u32 offsets, each to u16 percent and u16 item (0xFFFF for nothing) up to a 0xFFFF. The lists come
    // before their offsets, so what follows the last one (points, not offsets) ends them.
    static void gather(Bytes d, std::set<std::uint16_t> &items) {
        const std::size_t table = le32(d, 0x38);
        if (!table) return;
        std::size_t end = d.size();
        for (std::size_t k = 0; k < 17; ++k)
            if (const std::size_t v = le32(d, 4 * k); v > table) end = std::min(end, v);
        for (std::size_t a = table; a + 4 <= end; a += 4) {
            std::size_t p = le32(d, a);
            if (p < 0x74 || p >= table) break;
            for (;; p += 4) {
                const auto percent = le16(part(d, p, 2, "a gathering list"), 0);
                if (percent == 0xFFFF) break;
                const auto item = le16(part(d, p, 4, "a gathering list"), 2);
                if (percent > 100 || (item >= kItems && item != 0xFFFF)) unexpected("a gathering list");
                if (percent && item && item != 0xFFFF) items.insert(item);
            }
        }
    }

    // ---------------------------------------------------------------- monsters

    std::vector<Drop> list_at(std::uint32_t table, std::uint32_t index, bool quantity) const {
        std::vector<Drop> out;
        if (index == 0xFFFF) return out;
        if (index >= (at_.carves - at_.carve_lists) / 4) unexpected("a list of rewards");
        const std::uint32_t size = quantity ? 6 : 4;
        auto p = field_.word(table + 4 * index);
        for (std::uint32_t n = 0; field_.half(p) != 0xFFFF; p += size, ++n) {
            const auto r = field_.read(p, size);
            if (n > 40) unexpected("a list of rewards");
            add(out, le16(r, 2), le16(r, 0), quantity ? le16(r, 4) : 1u);
        }
        return out;
    }
    // Three lists' numbers, one per quest column.
    Lists lists_at(std::uint32_t table, Bytes numbers, bool quantity) const {
        Lists out;
        for (std::size_t c = 0; c < out.size(); ++c) {
            out[c] = list_at(table, le16(numbers, 2 * c), quantity);
            if (out[c].size() == 1 && out[c][0][0] == kStone && out[c][0][1] == 100) out[c].clear(); // nothing
        }
        return out;
    }
    bool write_lists(std::string_view key, const Lists &lists, bool quantity) {
        if (std::all_of(lists.begin(), lists.end(), [](const auto &l) { return l.empty(); })) return false;
        j_.begin_array(key);
        for (const auto &l : lists) {
            if (l.empty()) j_.null();
            else write(j_, l, quantity);
        }
        j_.end_array();
        return true;
    }
    void drops() {
        // u8 monster, u8 part (0x80 the capture, else a broken part), u16 lists[3].
        std::map<std::uint32_t, std::vector<std::pair<std::uint32_t, Lists>>> rewards;
        for (std::uint32_t k = 0;; ++k) {
            if (k > 1000) unexpected("the reward table");
            const auto r = field_.read(at_.rewards + 8 * k, 8);
            if (r[0] == 0xFF) break;
            if (r[0] >= kMonsters) unexpected("the reward table");
            rewards[r[0]].emplace_back(r[1], lists_at(at_.reward_lists, r.subspan(2), true));
        }
        std::array<std::uint32_t, kMonsters> carves{};
        std::set<std::uint32_t> starts{at_.carves}; // a monster's records end where another's start
        for (std::uint32_t m = 0; m < kMonsters; ++m)
            if ((carves[m] = field_.word(at_.carves + 4 * m)) != 0) starts.insert(carves[m]);
        j_.begin_array("dropColumns");
        for (const auto *column : kColumns) j_.item(column);
        j_.end_array().begin_array("monsterDrops");
        std::size_t n = 0;
        for (std::uint32_t m = 1; m < kMonsters; ++m) {
            const auto shiny = field_.word(at_.shiny_drops + 4 * m);
            const auto mine = rewards.find(m);
            if (!carves[m] && !shiny && mine == rewards.end()) continue;
            known_monsters_.insert(m);
            j_.begin_object().value("monster", m);
            if (carves[m]) {
                if (carves[m] >= at_.carves) unexpected("the carve table");
                // u16 lists[3], u16 times, float reach, four bytes not known. The body's first; a second one with a reach
                // of 200 is the cut tail's.
                write_lists("carve", lists_at(at_.carve_lists, field_.read(carves[m], 16), false), false);
                const auto tail = carves[m] + 16;
                constexpr std::uint32_t kTailReach = 0x43480000; // 200.0
                if (tail < *starts.upper_bound(carves[m]) && field_.word(tail + 8) == kTailReach)
                    write_lists("tail", lists_at(at_.carve_lists, field_.read(tail, 16), false), false);
            }
            if (shiny) write_lists("shiny", lists_at(at_.carve_lists, field_.read(shiny, 8), false), false);
            if (mine != rewards.end()) {
                j_.begin_array("rewards");
                for (const auto &[what, lists] : mine->second) {
                    j_.begin_object();
                    if (what == 0x80) j_.value("capture", true);
                    else j_.value("part", what);
                    if (!write_lists("lists", lists, true)) j_.begin_array("lists").end_array();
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
    // Writes the monster icons' sheet; false when there is none.
    bool monster_icons() {
        if (!in_.encode_png) return false;
        const auto image = decode_monster_icons(unpack(in_.file(at_.monster_icons)));
        constexpr std::uint32_t kSide = kMonsterIconColumns * kMonsterIconSize; // as many rows as columns
        static_assert(kMonsterIconCount == kMonsterIconColumns * kMonsterIconColumns);
        std::vector<std::uint32_t> rgba(std::size_t{kSide} * kSide);
        for (std::uint32_t y = 0; y < kSide; ++y)
            std::copy_n(image.pixels.begin() + std::size_t{y} * image.width, kSide, rgba.begin() + std::size_t{y} * kSide);
        const auto png = in_.encode_png(kSide, kSide, rgba);
        if (png.empty()) return false;
        j_.begin_object("monsterIcons").value("size", kMonsterIconSize).value("columns", kMonsterIconColumns);
        j_.value("count", kMonsterIconCount).value("unknown", kUnknownMonsterIcon);
        j_.value("sheet", "data:image/png;base64," + base64(png)).end_object();
        return true;
    }
    void monsters() {
        const bool icons = monster_icons();
        j_.begin_array("monsters");
        for (const auto m : known_monsters_) {
            j_.begin_object().value("id", m);
            name("name", string(at_.monster_names, m));
            for (const auto &[monster, cell] : kMonsterIcons)
                if (icons && monster == m) j_.value("icon", cell);
            // The parts in its usual state, the first: u8, then games/shared/monster_weakness.hpp's row.
            constexpr std::uint32_t kParts = 7, kPartSize = 10;
            if (const auto states = field_.word(at_.monster_parts + 4 * m))
                if (const auto parts = field_.word(states)) games::write_weakness(j_, field_.read(parts, kParts * kPartSize), {.size = kPartSize, .first = 1});
            j_.end_object();
        }
        j_.end_array();
        count("monsters", known_monsters_.size());
    }
};

// DATA.BIN's own archives, read from the image a file at a time.
class DiscArchive {
public:
    DiscArchive(psp::IsoImage &iso, const psp::IsoImage::Entry &entry, std::uint64_t at) : iso_(iso), entry_(entry), at_(at) {
        const auto head = iso.read_file(entry, at, 8);
        static constexpr std::string_view kMagic{"AFS\0", 4};
        const auto files = le32(head, 4);
        if (!std::equal(kMagic.begin(), kMagic.end(), head.begin()) || files > 100000) unexpected("DATA.BIN");
        const auto table = iso.read_file(entry, at + 8, files * std::size_t{8});
        for (std::uint32_t i = 0; i < files; ++i) files_.emplace_back(le32(table, 8 * i), le32(table, 8 * i + 4));
    }
    std::pair<std::uint32_t, std::uint32_t> where(std::uint32_t file) const { return files_.at(file); }
    Buffer read(std::uint32_t file) {
        if (file >= files_.size() || files_[file].second > 64u * 1024 * 1024) return {};
        return iso_.read_file(entry_, at_ + files_[file].first, files_[file].second);
    }

private:
    psp::IsoImage &iso_;
    psp::IsoImage::Entry entry_;
    std::uint64_t at_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> files_;
};

} // namespace

std::vector<std::uint8_t> unpack(Bytes b) {
    std::vector<std::uint8_t> out;
    std::size_t p = 0;
    const auto next = [&] {
        const auto v = le16(part(b, p, 2, "a compressed file"), 0);
        p += 2;
        return v;
    };
    for (;;) {
        const auto flags = next();
        for (int bit = 15; bit >= 0; --bit) {
            const auto v = next();
            if (!(flags >> bit & 1)) {
                out.push_back(static_cast<std::uint8_t>(v)), out.push_back(static_cast<std::uint8_t>(v >> 8));
                continue;
            }
            // In 16-bit units; a length that does not fit is in the next one, a distance of 0 is zeros.
            const std::size_t distance = 2u * (v & 0x7FF);
            std::size_t length = v >> 11;
            if (!length) length = next();
            if (!distance && !length) return out;
            if (distance > out.size() || out.size() > 32u * 1024 * 1024) unexpected("a compressed file");
            if (!distance) out.resize(out.size() + 2 * length);
            else
                for (std::size_t k = 0; k < 2 * length; ++k) out.push_back(out[out.size() - distance]);
        }
    }
}

std::string to_utf8(Bytes s, Bytes jis) {
    std::string out;
    const auto put = [&](std::uint32_t c) {
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) out += static_cast<char>(0xC0 | c >> 6), out += static_cast<char>(0x80 | (c & 63));
        else out += static_cast<char>(0xE0 | c >> 12), out += static_cast<char>(0x80 | (c >> 6 & 63)), out += static_cast<char>(0x80 | (c & 63));
    };
    const auto digit = [&](std::size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
    for (std::size_t i = 0; i < s.size(); ++i) {
        const std::uint32_t c = s[i];
        if (c == '~' && i + 1 < s.size() && (s[i + 1] == 'C' || s[i + 1] == 'B') && digit(i + 2) && digit(i + 3)) {
            i += 3;
        } else if (c == '\n' || (c >= 0x20 && c < 0x7F)) {
            out += static_cast<char>(c);
        } else if (c >= 0xA1 && c <= 0xDF) {
            put(0xFF61 + c - 0xA1); // half-width katakana
        } else if (c >= 0x81) {
            const std::uint32_t low = i + 1 < s.size() ? s[++i] : 0u;
            std::uint32_t code = 0;
            if (low >= 0x40 && low != 0x7F && low <= 0xFC && c <= 0xEF) {
                // Shift-JIS packs two rows of 94 characters under each first byte.
                const std::uint32_t column = low - 0x40 - (low > 0x7F), row = 2 * (c - (c < 0xA0 ? 0x81 : 0xC1)) + column / 94;
                const std::size_t at = 2 * std::size_t{(row + 0x21) << 8 | (column % 94 + 0x21)};
                if (at + 2 <= jis.size()) code = le16(jis, at);
            }
            put(code ? code : 0xFFFD);
        } // other control bytes are not text
    }
    return out;
}

Bytes archive_file(Bytes archive, std::uint32_t file) {
    const auto head = part(archive, 0, 8, "an archive");
    static constexpr std::string_view kMagic{"AFS\0", 4};
    if (!std::equal(kMagic.begin(), kMagic.end(), head.begin()) || file >= le32(head, 4)) unexpected("an archive");
    const auto entry = part(archive, 8 + std::size_t{8} * file, 8, "an archive");
    return part(archive, le32(entry, 0), le32(entry, 4), "an archive's file");
}

std::string base64(Bytes b) {
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((b.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < b.size(); i += 3) {
        const std::size_t n = std::min<std::size_t>(3, b.size() - i);
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k) v = v << 8 | (k < n ? b[i + k] : 0u);
        for (std::size_t k = 0; k < 4; ++k) out += k <= n ? kDigits[v >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}

Result extract(const Input &input, const Layout &layout) { return Extractor(input, layout).run(); }

int extract_file(const std::filesystem::path &iso_path, const std::filesystem::path &out, EncodePng encode_png) {
    try {
        psp::IsoImage iso(iso_path);
        const auto program = iso.find("/SLPM_662.80"), data = iso.find("/DATA.BIN"), characters = iso.find("/NTGUIDVD/BIN/JIS2UCS.BIN");
        constexpr std::uint32_t kProgramSize = 822368; // version 1.04
        if (!program || program->size != kProgramSize || !data || !characters) {
            std::fprintf(stderr, "[mhdos] --extract-wiki: the wiki is not mapped for this release\n");
            return 3;
        }
        const DiscArchive outer(iso, *data, 0);
        DiscArchive files(iso, *data, outer.where(0).first), modules(iso, *data, outer.where(1).first);
        Input input;
        input.file = [&](std::uint32_t id) { return files.read(id); };
        input.module = [&](std::uint32_t id) { return modules.read(id); };
        input.jis_table = iso.read_file(*characters, 0, characters->size);
        input.encode_png = std::move(encode_png);
        const auto result = extract(input);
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
        std::fprintf(stderr, "[mhdos] wiki: %s\n", result.summary.c_str());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[mhdos] --extract-wiki failed: %s\n", e.what());
        return 1;
    }
}

} // namespace mhf::mhdos::wiki
