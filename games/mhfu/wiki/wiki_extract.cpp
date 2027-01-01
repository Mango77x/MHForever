#include "wiki_extract.hpp"

#include "../../shared/monster_weakness.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string_view>

namespace mhf::mhfu::wiki {
namespace {

// What Freedom Unite and Freedom 2 lay out the same way; the rest is in Format (the addresses are the region map's).
constexpr std::uint32_t kItemSize = 24, kBladeSize = 24;
constexpr std::array<const char *, 5> kArmorSlots{"head", "chest", "arms", "waist", "legs"};
constexpr std::array<char, 5> kArmorPrefix{'h', 'c', 'r', 'w', 'l'};
constexpr std::uint32_t kDecorationSize = 16;
struct RecipeTable {
    std::uint8_t type;
    const char *kind;
};
// In the order of Layout::create_recipes. The type byte each record carries checks the layout.
constexpr std::array<RecipeTable, 7> kRecipeTables{
    {{1, "head"}, {2, "chest"}, {3, "arms"}, {4, "waist"}, {0, "legs"}, {5, "blade"}, {6, "gun"}}};

// The menu text's tables.
constexpr std::size_t kTextMisc = 0, kTextItems = 1, kTextItemDescriptions = 2, kTextBlades = 3,
                      kTextBladeDescriptions = 4, kTextGuns = 5, kTextGunDescriptions = 6;
constexpr std::array<std::size_t, 5> kTextArmor{7, 9, 11, 13, 15}, kTextArmorDescriptions{8, 10, 12, 14, 16};
// Ids that are not monsters: the Veggie Elder, the cat cart, a rock, an unnamed one and Treshi. The Western menu texts
// leave them unnamed (so they are dummies there); the Japanese one, and FUComplete's translation of it, names them.
constexpr std::array<std::size_t, 5> kNotMonsters{10, 18, 29, 32, 74};
// The monster icons: image 2 of the item icon file, 36-pixel cells, 7 a row (cell 36 is a question mark). The game's
// table from a monster to its cell was not found; this one was made by comparing each cell with the monster icons of a
// community wiki (MHFU: Monsters, Monster Hunter Wiki), each pair checked by eye. Cells 38 (a hunter) and 46 (probably
// Fatalis) had no match; the subspecies have no cell. Freedom 2 has the first seven rows, the same.
constexpr std::uint32_t kMonsterIconImage = 2, kMonsterIconSize = 36, kMonsterIconColumns = 7, kMonsterIconRows = 8;
constexpr std::uint32_t kUnknownMonsterIcon = 36;
constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 56> kMonsterIcons{{
    {1, 12},  {3, 6},   {4, 43},  {5, 23},  {6, 7},   {7, 21},  {9, 41},  {11, 11}, {12, 34}, {13, 1},  {14, 18},
    {15, 14}, {16, 0},  {17, 15}, {19, 13}, {20, 8},  {21, 10}, {22, 16}, {23, 42}, {24, 20}, {25, 27}, {26, 17},
    {27, 3},  {28, 4},  {30, 2},  {31, 5},  {33, 19}, {34, 9},  {35, 44}, {40, 22}, {48, 28}, {51, 24}, {52, 37},
    {53, 26}, {54, 30}, {55, 53}, {56, 25}, {58, 51}, {59, 31}, {60, 30}, {61, 39}, {62, 40}, {64, 32}, {65, 33},
    {67, 29}, {69, 47}, {70, 48}, {72, 51}, {75, 35}, {77, 45}, {78, 22}, {79, 52}, {81, 54}, {82, 50}, {83, 49},
    {89, 26}}};

constexpr std::array<const char *, 6> kElements{"", "fire", "water", "thunder", "dragon", "ice"};
constexpr std::array<const char *, 4> kStatus{"", "poison", "paralysis", "sleep"};
constexpr std::array<const char *, 5> kResistances{"fire", "water", "thunder", "dragon", "ice"};

std::uint16_t le16(std::span<const std::uint8_t> b, std::size_t o) {
    return static_cast<std::uint16_t>(b[o] | b[o + 1] << 8);
}
std::uint32_t le32(std::span<const std::uint8_t> b, std::size_t o) {
    return static_cast<std::uint32_t>(b[o] | b[o + 1] << 8 | b[o + 2] << 16) | static_cast<std::uint32_t>(b[o + 3]) << 24;
}
int signed8(std::uint8_t v) { return v > 127 ? v - 256 : v; }

// A small JSON writer: objects and arrays, commas handled.
class Json {
public:
    Json &begin_object(std::string_view key = {}) { return open(key, '{'); }
    Json &begin_array(std::string_view key = {}) { return open(key, '['); }
    Json &end_object() { return close('}'); }
    Json &end_array() { return close(']'); }
    Json &value(std::string_view key, std::string_view text) {
        prefix(key);
        quote(text);
        return *this;
    }
    Json &value(std::string_view key, const char *text) { return value(key, std::string_view(text)); }
    Json &value(std::string_view key, long long number) {
        prefix(key);
        out_ += std::to_string(number);
        return *this;
    }
    Json &value(std::string_view key, int number) { return value(key, static_cast<long long>(number)); }
    Json &value(std::string_view key, unsigned number) { return value(key, static_cast<long long>(number)); }
    Json &value(std::string_view key, double number) {
        prefix(key);
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.4g", number);
        out_ += buffer;
        return *this;
    }
    Json &value(std::string_view key, bool flag) {
        prefix(key);
        out_ += flag ? "true" : "false";
        return *this;
    }
    Json &null(std::string_view key) {
        prefix(key);
        out_ += "null";
        return *this;
    }
    [[nodiscard]] std::string take() { return std::move(out_); }

private:
    std::string out_;
    std::vector<bool> first_{true};
    Json &open(std::string_view key, char c) {
        prefix(key);
        out_ += c;
        first_.push_back(true);
        return *this;
    }
    Json &close(char c) {
        first_.pop_back();
        out_ += c;
        return *this;
    }
    void prefix(std::string_view key) {
        if (!first_.back()) out_ += ',';
        first_.back() = false;
        if (!key.empty()) {
            quote(key);
            out_ += ':';
        }
    }
    void quote(std::string_view s) {
        out_ += '"';
        for (const char ch : s) {
            const auto c = static_cast<unsigned char>(ch);
            if (c == '"' || c == '\\') {
                out_ += '\\';
                out_ += ch;
            } else if (c == '\n') {
                out_ += "\\n";
            } else if (c < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out_ += buffer;
            } else {
                out_ += ch;
            }
        }
        out_ += '"';
    }
};

class Extractor {
public:
    Extractor(const Input &input, const Layout &layout) : in_(input), layout_(layout), f_(layout.format) {
        if (layout.texts.empty()) throw std::runtime_error("no menu text is mapped for this release");
        for (const auto &t : layout.texts) {
            const auto file = in_.file(t.file);
            auto tables = parse_text(file);
            if (tables.size() <= kTextArmorDescriptions.back())
                throw std::runtime_error("menu text file " + std::to_string(t.file) + " is not the expected one");
            texts_.push_back({t.language, std::move(tables)});
        }
    }

    Result run() {
        Json j;
        j.begin_object();
        j.value("schema", f_.schema).value("game", f_.game).value("disc", in_.disc_id);
        j.begin_array("languages");
        for (const auto &t : texts_) j.value({}, t.language);
        j.end_array();
        std::string summary;
        const auto count = [&](const char *what, std::size_t n) {
            if (!summary.empty()) summary += ", ";
            summary += what;
            summary += ' ';
            summary += std::to_string(n);
        };
        if (layout_.items) {
            count("items", items(j));
            count("item icons", icons_);
        }
        if (layout_.weapon_upgrades && std::all_of(layout_.create_recipes.begin(), layout_.create_recipes.end(),
                                                   [](const auto &a) { return a.has_value(); }))
            load_recipes();
        if (layout_.blade_weapons && layout_.gun_weapons && layout_.weapon_model_classes && layout_.attack_multipliers &&
            layout_.sharpness_bars) {
            count("weapons", weapons(j));
            count("weapon icons", weapon_icons_);
        }
        if (layout_.armor) count("armor", armor(j));
        count("skill trees", skills(j));
        if (layout_.decorations && layout_.items) count("decorations", decorations(j));
        if (layout_.combo_list && layout_.combo_index && layout_.combo_records && layout_.combo_rates)
            count("combinations", combos(j));
        if (layout_.lobby_overlay && !layout_.shops.empty()) count("shops", shops(j));
        if (layout_.farm_overlay && (!layout_.farm_mining.empty() || !layout_.farm_mining_spots.empty() || !layout_.farm_bugs.empty() || layout_.farm_fishing ||
                                     layout_.farm_field || layout_.farm_trenya))
            count("farm tables", farm(j));
        count("monsters", monsters(j));
        if (layout_.quest_files_first && layout_.quest_files_last) count("quests", quests(j));
        if (layout_.quest_data_first && layout_.quest_data_last && (layout_.quest_key || !f_.quest_magic.empty())) {
            count("gathering", gathering(j));
            count("quest rewards", quest_rewards(j));
            count("quest monsters", quest_monsters(j));
        }
        if (layout_.farm_overlay && layout_.drop_rows && layout_.carve_lists) count("monster drops", drops(j));
        j.end_object();
        return {j.take(), summary};
    }

private:
    struct Text {
        std::string language;
        std::vector<std::vector<std::string>> tables;
    };
    const Input &in_;
    const Layout &layout_;
    const Format &f_;
    std::vector<Text> texts_;
    struct Material {
        std::uint16_t item, quantity;
    };
    struct Upgrade {
        std::vector<Material> materials;
        std::vector<std::uint16_t> next;
    };
    std::vector<Upgrade> upgrades_;
    std::map<std::pair<std::string, std::uint16_t>, std::vector<std::vector<Material>>> create_; // (kind, id)
    std::vector<std::uint16_t> deco_items_; // decoration index -> item id

    std::vector<std::uint8_t> bytes(std::uint32_t address, std::uint32_t size) const {
        std::vector<std::uint8_t> out(size);
        if (!in_.read(address, out)) throw std::runtime_error("a table is outside the executable");
        return out;
    }
    const std::string &text(std::size_t language, std::size_t table, std::size_t index) const {
        static const std::string none;
        const auto &t = texts_[language].tables[table];
        return index < t.size() ? t[index] : none;
    }
    bool dummy(std::size_t table, std::size_t index) const {
        const auto &name = text(0, table, index);
        // The Japanese text's "NO DATA" is in full-width letters (UTF-8).
        constexpr std::string_view kNoDataJa = "\xEF\xBC\xAE\xEF\xBC\xAF\xE3\x80\x80\xEF\xBC\xA4\xEF\xBC\xA1\xEF\xBC\xB4\xEF\xBC\xA1";
        return name.empty() || name == "dummy" || name == "NO DATA" || name == kNoDataJa;
    }
    // {"en": ..., "fr": ...} for one string of the menu text.
    void names(Json &j, std::string_view key, std::size_t table, std::size_t index) const {
        j.begin_object(key);
        for (std::size_t l = 0; l < texts_.size(); ++l) j.value(texts_[l].language, clean_text(text(l, table, index)));
        j.end_object();
    }
    static void materials(Json &j, std::string_view key, const std::vector<Material> &list) {
        j.begin_array(key);
        for (const auto &m : list) j.begin_object().value("item", m.item).value("quantity", m.quantity).end_object();
        j.end_array();
    }
    static std::vector<Material> read_materials(std::span<const std::uint8_t> r, std::size_t offset, std::size_t count = 4) {
        std::vector<Material> out;
        for (std::size_t k = 0; k < count; ++k) {
            const auto item = le16(r, offset + 4 * k);
            if (item) out.push_back({item, le16(r, offset + 4 * k + 2)});
        }
        return out;
    }

    std::size_t icons_ = 0; // item icons in the sheet

    // The weapon icons: each class's icon in each rarity's colour, as the game draws them in the smithy and the box,
    // in one PNG sheet: a row per class, a column per rarity byte. Fills rarity_colours_ (when the tables are mapped)
    // and returns the sheet as a data URL, empty when the icons cannot be read (the wiki goes on without them).
    static constexpr std::uint32_t kRarities = 10, kWeaponClasses = 11, kSpriteSize = 12;
    std::vector<std::array<std::uint8_t, 3>> rarity_colours_; // per rarity byte
    std::size_t weapon_icons_ = 0;
    std::string weapon_icons() {
        rarity_colours_.clear();
        if (!layout_.rarity_colors || !layout_.rarity_palette) return {};
        const auto indices = bytes(*layout_.rarity_colors, kRarities);
        const auto palette = bytes(*layout_.rarity_palette, (*std::max_element(indices.begin(), indices.end()) + 1u) * 4u);
        for (std::uint8_t r = 0; r < kRarities; ++r) rarity_colours_.push_back(*rarity_colour(indices, palette, r));
        if (!layout_.sprites || !layout_.weapon_class_sprites || !layout_.item_icon_file || !in_.encode_png) return {};
        const auto file = in_.file(*layout_.item_icon_file);
        const auto classes = bytes(*layout_.weapon_class_sprites, kWeaponClasses * 2);
        std::map<std::uint32_t, std::optional<IconAtlas>> atlases; // by image
        const std::uint32_t width = kRarities * kIconSize, height = kWeaponClasses * kIconSize;
        std::vector<std::uint32_t> rgba(std::size_t{width} * height, 0u);
        for (std::uint32_t cls = 0; cls < kWeaponClasses; ++cls) {
            const auto sprite = bytes(*layout_.sprites + le16(classes, 2 * cls) * kSpriteSize, kSpriteSize);
            const auto u = le16(sprite, 0), v = le16(sprite, 2), texture = le16(sprite, 8);
            if (le16(sprite, 4) != kIconSize || le16(sprite, 6) != kIconSize || texture < 0x8000) return {};
            auto [at, added] = atlases.try_emplace(texture - 0x8000u);
            if (added) at->second = decode_icon_atlas(file, texture - 0x8000u);
            if (!at->second) return {};
            for (std::uint32_t r = 0; r < kRarities; ++r) {
                const auto square = tinted_square(*at->second, u, v, rarity_colours_[r]);
                if (square.empty()) return {};
                for (std::uint32_t y = 0; y < kIconSize; ++y)
                    std::copy_n(square.begin() + y * kIconSize, kIconSize,
                                rgba.begin() + (cls * kIconSize + y) * width + r * kIconSize);
            }
        }
        const auto png = in_.encode_png(width, height, rgba);
        if (png.empty()) return {};
        weapon_icons_ = kWeaponClasses * kRarities;
        return "data:image/png;base64," + base64(png);
    }

    // The item icons: each (icon, colour) the items use, tinted as the game draws it, in one PNG sheet of kIconSize
    // squares, kSheetColumns a row. Returns each item's square (none when the icons cannot be read: the wiki goes on
    // without them).
    static constexpr std::uint32_t kSheetColumns = 16, kIconSprites = 56;
    std::vector<std::optional<std::uint32_t>> item_icons(std::span<const std::uint8_t> table, std::string &sheet) {
        std::vector<std::optional<std::uint32_t>> out(f_.items);
        if (!layout_.item_icon_file || !layout_.item_icon_colors || !in_.encode_png) return out;
        const auto file = in_.file(*layout_.item_icon_file);
        const auto atlas = decode_icon_atlas(file);
        if (!atlas) return out;
        constexpr std::uint32_t kColours = 11;
        // The game draws icon n with sprite item_icon_sprites[n]: icons 0-38 are squares 1-39 of the first image, the
        // others (decorations, empty bottle, shells, armor spheres...) squares of the second. Without the table, every
        // icon is a square of the first image.
        std::map<std::uint32_t, std::optional<IconAtlas>> images; // by image
        const auto sprite_table = layout_.sprites && layout_.item_icon_sprites ? bytes(*layout_.item_icon_sprites, kIconSprites * 2) : std::vector<std::uint8_t>{};
        const auto draw = [&](std::uint8_t icon, std::array<std::uint8_t, 3> colour) -> std::vector<std::uint32_t> {
            if (icon >= sprite_table.size() / 2) return tinted_icon(*atlas, icon, colour);
            const auto sprite = bytes(*layout_.sprites + le16(sprite_table, 2u * icon) * kSpriteSize, kSpriteSize);
            const auto u = le16(sprite, 0), v = le16(sprite, 2), texture = le16(sprite, 8);
            if (le16(sprite, 4) != kIconSize || le16(sprite, 6) != kIconSize || texture < 0x8000) return {};
            auto [at, added] = images.try_emplace(texture - 0x8000u);
            if (added) at->second = texture == 0x8000 ? atlas : decode_icon_atlas(file, texture - 0x8000u);
            return at->second ? tinted_square(*at->second, u, v, colour) : std::vector<std::uint32_t>{};
        };
        const auto colours = bytes(*layout_.item_icon_colors, kColours * 4);
        std::map<std::pair<std::uint8_t, std::uint8_t>, std::uint32_t> squares; // (icon, colour) -> square
        std::vector<std::vector<std::uint32_t>> pixels;
        for (std::uint32_t i = 1; i < f_.items; ++i) {
            const std::uint8_t icon = table[i * kItemSize + 5], colour = table[i * kItemSize + 6];
            if (colour >= kColours) continue;
            const auto [at, added] = squares.try_emplace({icon, colour}, static_cast<std::uint32_t>(pixels.size()));
            if (added) {
                auto tinted = draw(icon, {colours[colour * 4u], colours[colour * 4u + 1], colours[colour * 4u + 2]});
                if (tinted.empty()) {
                    squares.erase(at);
                    continue;
                }
                pixels.push_back(std::move(tinted));
            }
            out[i] = at->second;
        }
        if (pixels.empty()) return std::vector<std::optional<std::uint32_t>>(f_.items);
        const auto count = static_cast<std::uint32_t>(pixels.size());
        const std::uint32_t width = kSheetColumns * kIconSize, height = (count + kSheetColumns - 1) / kSheetColumns * kIconSize;
        std::vector<std::uint32_t> rgba(std::size_t{width} * height, 0u);
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t x0 = k % kSheetColumns * kIconSize, y0 = k / kSheetColumns * kIconSize;
            for (std::uint32_t y = 0; y < kIconSize; ++y)
                std::copy_n(pixels[k].begin() + y * kIconSize, kIconSize, rgba.begin() + (y0 + y) * width + x0);
        }
        const auto png = in_.encode_png(width, height, rgba);
        if (png.empty()) return std::vector<std::optional<std::uint32_t>>(f_.items);
        sheet = "data:image/png;base64," + base64(png);
        icons_ = count;
        return out;
    }

    // An overlay's image, read once.
    std::map<std::uint32_t, std::vector<std::uint8_t>> overlays_;
    const std::vector<std::uint8_t> &overlay_image(const Layout::Overlay &o) {
        auto [at, added] = overlays_.try_emplace(o.file);
        if (added) at->second = in_.file(o.file);
        return at->second;
    }
    std::size_t overlay_size(const Layout::Overlay &o) { return overlay_image(o).size(); }
    std::span<const std::uint8_t> overlay_bytes(const Layout::Overlay &o, std::uint32_t address, std::uint32_t size) {
        const auto &image = overlay_image(o);
        if (address < o.address || address - o.address > image.size() || image.size() - (address - o.address) < size)
            throw std::runtime_error("a table is outside overlay file " + std::to_string(o.file));
        return std::span(image).subspan(address - o.address, size);
    }

    // The shops: per shop, each stage's stock (item ids, in the game's order).
    std::size_t shops(Json &j) {
        const auto &o = *layout_.lobby_overlay;
        j.begin_array("shops");
        for (const auto &shop : layout_.shops) {
            const auto pointers = overlay_bytes(o, shop.lists, shop.count * 4);
            j.begin_object().value("id", shop.id).begin_array("stock");
            for (std::uint32_t s = 0; s < shop.count; ++s) {
                j.begin_array();
                for (std::uint32_t a = le32(pointers, 4 * s);; a += 2) {
                    const auto item = le16(overlay_bytes(o, a, 2), 0);
                    if (item == 0xFFFF) break;
                    if (item == 0 || item >= f_.items) throw std::runtime_error("a shop list does not look as expected");
                    j.value({}, item);
                }
                j.end_array();
            }
            j.end_array().end_object();
        }
        j.end_array();
        return layout_.shops.size();
    }

    // The Pokke Farm: per spot, each stage's items (those with a chance in any column of the farm's levels).
    std::size_t farm(Json &j) {
        const auto &o = *layout_.farm_overlay;
        const auto spot = [&](const char *key, const std::vector<std::uint32_t> &tables, std::uint32_t size, std::uint32_t weight,
                              std::uint32_t weights) {
            j.begin_array(key);
            for (const auto table : tables) {
                std::vector<std::uint16_t> found;
                for (std::uint32_t a = table;; a += size) {
                    const auto r = overlay_bytes(o, a, size);
                    const auto item = le16(r, 0);
                    if (item == 0) break;
                    if (item >= f_.items || found.size() > 200) throw std::runtime_error("a farm table does not look as expected");
                    const auto chances = r.subspan(weight, weights);
                    if (std::any_of(chances.begin(), chances.end(), [](std::uint8_t w) { return w != 0; }) &&
                        std::find(found.begin(), found.end(), item) == found.end())
                        found.push_back(item);
                }
                j.begin_array();
                for (const auto item : found) j.value({}, item);
                j.end_array();
            }
            j.end_array();
        };
        // Records of u16 item, then `weights` bytes at `weight` (any of them nonzero: the item can be found).
        const auto list = [&](std::uint32_t table, std::uint32_t weight) {
            std::vector<std::uint16_t> found;
            for (std::uint32_t a = table;; a += 4) {
                const auto r = overlay_bytes(o, a, 4);
                const auto item = le16(r, 0);
                if (item == 0) break;
                if (item >= f_.items || a - table > 4 * 200) throw std::runtime_error("a farm table does not look as expected");
                if (r[weight] != 0 && std::find(found.begin(), found.end(), item) == found.end()) found.push_back(item);
            }
            return found;
        };
        const auto write = [&](std::string_view key, const std::vector<std::uint16_t> &items) {
            j.begin_array(key);
            for (const auto item : items) j.value({}, item);
            j.end_array();
        };
        std::size_t n = layout_.farm_mining.size() + layout_.farm_bugs.size();
        j.begin_object("farm");
        if (!layout_.farm_mining_spots.empty()) {
            j.begin_array("mining");
            for (const auto &stage : layout_.farm_mining_spots) {
                std::vector<std::uint16_t> found;
                for (const auto table : stage)
                    for (const auto item : list(table, 2))
                        if (std::find(found.begin(), found.end(), item) == found.end()) found.push_back(item);
                write({}, found);
                n += stage.size();
            }
            j.end_array();
        }
        if (!layout_.farm_mining.empty()) spot("mining", layout_.farm_mining, 6, 3, 3);
        if (!layout_.farm_bugs.empty()) spot("bugs", layout_.farm_bugs, f_.bug_record_size, f_.bug_weight, f_.bug_weights);
        if (layout_.farm_fishing) write("fishing", list(*layout_.farm_fishing, 2)), ++n;
        if (layout_.farm_field || !layout_.farm_seeds.empty()) {
            j.begin_object("fields");
            if (layout_.farm_field) write("any", list(*layout_.farm_field, 2)), ++n;
            j.begin_array("seeds");
            for (const auto &seed : layout_.farm_seeds) {
                if (seed.item == 0 || seed.item >= f_.items) throw std::runtime_error("a farm seed does not look as expected");
                j.begin_object().value("seed", seed.item);
                write("items", list(seed.table, 2));
                j.end_object();
                ++n;
            }
            j.end_array().end_object();
        }
        if (layout_.farm_trenya) {
            // Per destination, per kind of trip: the items of its four tiers.
            const auto pointers = overlay_bytes(o, *layout_.farm_trenya, f_.trenya_destinations * f_.trenya_tiers * 4);
            j.begin_array("trenya");
            for (std::uint32_t d = 0; d < f_.trenya_destinations; ++d) {
                j.begin_array();
                for (const auto first : f_.trenya_trips) {
                    std::vector<std::uint16_t> found;
                    for (std::uint32_t tier = first; tier < first + 4 && tier < f_.trenya_tiers; ++tier)
                        for (const auto item : list(le32(pointers, 4 * (d * f_.trenya_tiers + tier)), 3))
                            if (std::find(found.begin(), found.end(), item) == found.end()) found.push_back(item);
                    write({}, found);
                }
                j.end_array();
            }
            j.end_array();
            n += f_.trenya_destinations * f_.trenya_tiers;
        }
        j.end_object();
        return n;
    }

    // Gathering in quests: per map and rank, the items its gathering points can give (every quest of that map and rank
    // has the same tables but for a few special quests, which add theirs). Each quest's file holds, at its offset
    // 0x24, a table of offsets to lists of u16 weight, u16 item up to a weight 0xFFFF.
    std::size_t gathering(Json &j) {
        std::array<std::uint8_t, kQuestKeySize> key{};
        const bool encrypted = layout_.quest_key.has_value();
        if (encrypted && !in_.read(*layout_.quest_key, key)) throw std::runtime_error("the quest key is outside the executable");
        std::map<std::pair<std::uint8_t, int>, std::vector<std::uint16_t>> found;
        for (auto file = *layout_.quest_data_first; file <= *layout_.quest_data_last; ++file) {
            auto q = in_.file(file);
            if (encrypted) {
                auto plain = decrypt_quest(q, key);
                if (!plain) throw std::runtime_error("quest data file " + std::to_string(file) + " does not decrypt");
                q = std::move(*plain);
            } else if (q.size() < f_.quest_magic.size() || !std::equal(f_.quest_magic.begin(), f_.quest_magic.end(), q.begin())) {
                throw std::runtime_error("quest data file " + std::to_string(file) + " is not the expected one");
            }
            const std::span<const std::uint8_t> d(q);
            if (d.size() < 0x28) throw std::runtime_error("quest data file " + std::to_string(file) + " is too short");
            const auto h = le32(d, f_.quest_header);
            if (h > d.size() || d.size() - h < 0x30) throw std::runtime_error("a quest header is outside its file");
            const auto id = le16(d, h + 0x18);
            read_rewards(d, id);
            read_monsters(d, id);
            const auto rank = quest_rank(id);
            if (!rank) continue;
            auto &items = found[{d[h + 0x1C], *rank}];
            const auto table = le32(d, 0x24);
            for (std::uint32_t k = 0; k < 256 && table <= d.size() && d.size() - table >= 4 * k + 4; ++k) {
                const auto list = le32(d, table + 4 * k);
                if (list < 0x20 || list >= table) break;
                for (std::uint32_t a = list;; a += 4) {
                    if (a + 4 > d.size() || a - list > 4 * 64) throw std::runtime_error("a gathering list does not look as expected");
                    const auto weight = le16(d, a), item = le16(d, a + 2);
                    if (weight == 0xFFFF) break;
                    if (item >= f_.items) throw std::runtime_error("a gathering list does not look as expected");
                    if (weight != 0 && item != 0 && std::find(items.begin(), items.end(), item) == items.end())
                        items.push_back(item);
                }
            }
        }
        static constexpr std::array<const char *, 3> kRanks{"low", "high", "g"};
        std::size_t n = 0;
        j.begin_array("gathering");
        for (auto &[at, items] : found) {
            if (items.empty()) continue;
            std::sort(items.begin(), items.end());
            j.begin_object().value("map", at.first);
            if (const auto t = map_text(at.first)) names(j, "mapName", kTextMisc, *t);
            j.value("rank", kRanks[static_cast<std::size_t>(at.second)]);
            j.begin_array("items");
            for (const auto item : items) j.value({}, item);
            j.end_array().end_object();
            ++n;
        }
        j.end_array();
        return n;
    }

    // A quest's rewards: at the block's offset 0xC, 8-byte records (u8 kind, u8 flags, 2 bytes, u32 offset) up to a
    // u16 0xFFFF, each to a list of u16 percent, u16 item, u16 quantity up to a percent 0xFFFF. Kind 0 with flag 0x80 is
    // the main list, kind 1 with flag 0x80 an additional one; the others (treasure and training quests) are left out.
    struct QuestRewards {
        std::uint16_t id;
        std::uint8_t column;
        std::vector<std::pair<bool, std::vector<std::array<std::uint16_t, 3>>>> lists; // (additional, records)
    };
    std::vector<QuestRewards> quest_rewards_;
    void read_rewards(std::span<const std::uint8_t> d, std::uint16_t id) {
        if (d.size() <= f_.quest_column) throw std::runtime_error("a quest block is too short");
        QuestRewards q{id, d[f_.quest_column], {}};
        const auto table = le32(d, 0xC);
        for (std::uint32_t a = table;; a += 8) {
            if (a > d.size() || d.size() - a < 8 || a - table > 8 * 32) throw std::runtime_error("a quest's rewards do not look as expected");
            if (le16(d, a) == 0xFFFF) break;
            const auto kind = d[a], flags = d[a + 1];
            if (kind > 1 || !(flags & 0x80)) continue;
            const auto list = le32(d, a + 4);
            std::vector<std::array<std::uint16_t, 3>> records;
            for (std::uint32_t r = list;; r += 6) {
                if (r > d.size() || d.size() - r < 2 || r - list > 6 * 64) throw std::runtime_error("a quest's rewards do not look as expected");
                if (le16(d, r) == 0xFFFF) break;
                if (d.size() - r < 6) throw std::runtime_error("a quest's rewards do not look as expected");
                const auto percent = le16(d, r), item = le16(d, r + 2), quantity = le16(d, r + 4);
                if (percent > 100 || item >= f_.items) throw std::runtime_error("a quest's rewards do not look as expected");
                if (percent != 0 && item != 0) records.push_back({item, percent, quantity});
            }
            if (!records.empty()) q.lists.emplace_back(kind == 1, std::move(records));
        }
        if (!q.lists.empty()) quest_rewards_.push_back(std::move(q));
    }
    // A quest's large monsters: at the block's offset Format::quest_monsters, 16-byte waves (u32 flag, 0 when the list ends, u32, u32,
    // u32 offset) each to 0x3C-byte records up to a u16 0xFFFF, a monster id in the low half of the first u32.
    std::vector<std::pair<std::uint16_t, std::vector<std::uint16_t>>> quest_monsters_;
    void read_monsters(std::span<const std::uint8_t> d, std::uint16_t id) {
        std::vector<std::uint16_t> found;
        const auto waves = le32(d, f_.quest_monsters);
        for (std::uint32_t w = waves;; w += 16) {
            if (w > d.size() || d.size() - w < 16 || w - waves > 16 * 16) throw std::runtime_error("a quest's monsters do not look as expected");
            if (le32(d, w) == 0) break;
            const auto list = le32(d, w + 12);
            for (std::uint32_t r = list;; r += 0x3C) {
                if (r > d.size() || d.size() - r < 2 || r - list > 0x3C * 32) throw std::runtime_error("a quest's monsters do not look as expected");
                const auto monster = le16(d, r);
                if (monster == 0xFFFF) break;
                if (monster >= f_.monsters) throw std::runtime_error("a quest's monsters do not look as expected");
                if (std::find(found.begin(), found.end(), monster) == found.end()) found.push_back(monster);
            }
        }
        if (!found.empty()) quest_monsters_.emplace_back(id, std::move(found));
    }
    std::size_t quest_monsters(Json &j) {
        j.begin_array("questMonsters");
        for (const auto &[id, monsters] : quest_monsters_) {
            j.begin_object().value("id", id).begin_array("monsters");
            for (const auto m : monsters) j.value({}, m);
            j.end_array().end_object();
        }
        j.end_array();
        return quest_monsters_.size();
    }
    std::size_t quest_rewards(Json &j) {
        j.begin_array("questRewards");
        for (const auto &q : quest_rewards_) {
            j.begin_object().value("id", q.id).value("column", q.column).begin_array("lists");
            for (const auto &[additional, records] : q.lists) {
                j.begin_object().value("additional", additional).begin_array("items");
                for (const auto &r : records) j.begin_array().value({}, r[0]).value({}, r[1]).value({}, r[2]).end_array();
                j.end_array().end_object();
            }
            j.end_array().end_object();
        }
        j.end_array();
        return quest_rewards_.size();
    }

    // Monster drops: per monster, its carves (body, tail, shiny drop) per carve column and its capture and part break
    // rewards per reward column. A list is [[item, percent(, quantity)], ...], or null when the column has none.
    std::size_t drops(Json &j) {
        const auto &o = *layout_.farm_overlay;
        const auto list = [&](std::uint32_t pointers, std::uint32_t count, std::uint16_t index, std::uint32_t size) {
            std::vector<std::array<std::uint16_t, 3>> out;
            if (index == 0xFFFF) return out;
            index &= 0x7FFF;
            if (index >= count) throw std::runtime_error("a drop list index is out of range");
            const auto start = le32(overlay_bytes(o, pointers + 4u * index, 4), 0);
            for (std::uint32_t a = start;; a += size) {
                if (a - start > size * 64) throw std::runtime_error("a drop list does not look as expected");
                if (le16(overlay_bytes(o, a, 2), 0) == 0xFFFF) break;
                const auto r = overlay_bytes(o, a, size);
                const auto percent = le16(r, 0), item = le16(r, 2);
                if (percent > 100 || item >= f_.items) throw std::runtime_error("a drop list does not look as expected");
                if (percent != 0 && item != 0)
                    out.push_back({item, percent, static_cast<std::uint16_t>(size == 6 ? le16(r, 4) : 0)});
            }
            return out;
        };
        const auto write = [&](const std::vector<std::array<std::uint16_t, 3>> &records, bool quantity) {
            if (records.empty()) {
                j.null({});
                return;
            }
            j.begin_array();
            for (const auto &r : records) {
                j.begin_array().value({}, r[0]).value({}, r[1]);
                if (quantity) j.value({}, r[2]);
                j.end_array();
            }
            j.end_array();
        };
        // The capture and break rewards, by monster.
        std::map<std::uint32_t, std::vector<std::pair<std::uint8_t, std::vector<std::uint16_t>>>> rewards;
        if (layout_.reward_descriptors && layout_.reward_lists) {
            const std::uint32_t descriptor_size = 2 + 2 * f_.reward_columns;
            for (std::uint32_t a = *layout_.reward_descriptors;; a += descriptor_size) {
                if (a - *layout_.reward_descriptors > descriptor_size * 1024) throw std::runtime_error("the drop rewards do not end");
                if (overlay_bytes(o, a, 1)[0] == 0xFF) break;
                const auto r = overlay_bytes(o, a, descriptor_size);
                std::vector<std::uint16_t> lists(f_.reward_columns);
                for (std::uint32_t c = 0; c < f_.reward_columns; ++c) lists[c] = le16(r, 2 + 2 * c);
                rewards[r[0]].emplace_back(r[1], lists);
            }
        }
        if (layout_.capture_draws && layout_.break_draws) {
            std::array<std::uint8_t, 4> capture{}, broken{};
            if (!in_.read(*layout_.capture_draws, capture) || !in_.read(*layout_.break_draws, broken))
                throw std::runtime_error("the reward draws are outside the executable");
            j.begin_array("captureDraws");
            for (const auto v : capture) j.value({}, v);
            j.end_array().begin_array("breakDraws");
            for (const auto v : broken) j.value({}, v);
            j.end_array();
        }
        std::size_t n = 0;
        j.begin_array("monsterDrops");
        for (std::uint32_t m = 1; m <= f_.drop_monsters; ++m) {
            const auto row = overlay_bytes(o, *layout_.drop_rows + (m - 1) * f_.drop_row_size, f_.drop_row_size);
            std::array<std::vector<std::vector<std::array<std::uint16_t, 3>>>, 3> carves;
            bool any = false;
            for (std::uint32_t g = 0; g < 3; ++g)
                for (std::uint32_t c = 0; c < f_.carve_columns; ++c) {
                    carves[g].push_back(list(*layout_.carve_lists, layout_.carve_list_count, le16(row, 2 * (g * f_.carve_columns + c)), 4));
                    any = any || !carves[g].back().empty();
                }
            const auto found = rewards.find(m);
            if (!any && found == rewards.end()) continue;
            j.begin_object().value("monster", m);
            static constexpr std::array<const char *, 3> kGroups{"carve", "tail", "shiny"};
            for (std::uint32_t g = 0; g < 3; ++g) {
                if (std::all_of(carves[g].begin(), carves[g].end(), [](const auto &l) { return l.empty(); })) continue;
                j.begin_array(kGroups[g]);
                for (const auto &l : carves[g]) write(l, false);
                j.end_array();
            }
            if (found != rewards.end()) {
                j.begin_array("rewards");
                for (const auto &[kind, lists] : found->second) {
                    j.begin_object();
                    if (kind == 0x80) j.value("capture", true);
                    else j.value("part", kind);
                    j.begin_array("lists");
                    for (const auto index : lists) write(list(*layout_.reward_lists, layout_.reward_list_count, index, 6), true);
                    j.end_array().end_object();
                }
                j.end_array();
            }
            j.end_object();
            ++n;
        }
        j.end_array();
        return n;
    }

    std::size_t items(Json &j) {
        std::size_t n = 0;
        const auto table = bytes(*layout_.items, f_.items * kItemSize);
        std::string sheet;
        const auto icons = item_icons(table, sheet);
        j.begin_array("items");
        for (std::uint32_t i = 1; i < f_.items; ++i) {
            const std::span r(table.data() + i * kItemSize, kItemSize);
            if (r[5] == 0x2B) { // a decoration: its index in the decoration table
                const auto deco = le16(r, 0x16);
                if (deco >= deco_items_.size()) deco_items_.resize(deco + 1u);
                deco_items_[deco] = static_cast<std::uint16_t>(i);
            }
            j.begin_object().value("id", i);
            names(j, "name", kTextItems, i);
            names(j, "description", kTextItemDescriptions, i);
            // Byte 1: 1 an item used in the field, 2 ammunition, 4 a coating; 0 the others.
            j.value("rarity", r[2] + 1).value("maxCarry", r[3]).value("type", r[1]).value("icon", r[5]).value("iconColor", r[6]);
            j.value("buy", le32(r, 0x0C)).value("sell", le32(r, 0x10));
            if (icons[i]) j.value("iconSprite", *icons[i]);
            j.end_object();
            ++n;
        }
        j.end_array();
        if (!sheet.empty()) {
            j.begin_object("itemIcons").value("size", kIconSize).value("columns", kSheetColumns);
            j.value("count", static_cast<unsigned>(icons_)).value("sheet", sheet).end_object();
        }
        return n;
    }

    void load_recipes() {
        const auto up = bytes(*layout_.weapon_upgrades, (f_.blades + f_.guns) * f_.upgrade_size);
        for (std::uint32_t i = 0; i < f_.blades + f_.guns; ++i) {
            const std::span r(up.data() + i * f_.upgrade_size, f_.upgrade_size);
            Upgrade u{read_materials(r, 0, f_.upgrade_materials), {}};
            for (std::size_t k = 0; k < 6; ++k)
                if (const auto next = le16(r, 4 * f_.upgrade_materials + 2 * k)) u.next.push_back(next);
            upgrades_.push_back(std::move(u));
        }
        for (std::size_t n = 0; n < kRecipeTables.size(); ++n) {
            const auto &t = kRecipeTables[n];
            const auto table = bytes(*layout_.create_recipes[n], f_.recipes[n] * f_.recipe_size);
            for (std::uint32_t k = 0; k < f_.recipes[n]; ++k) {
                const std::span r(table.data() + k * f_.recipe_size, f_.recipe_size);
                if (r[2] != t.type) throw std::runtime_error("the smithy recipes are not laid out as expected");
                create_[{t.kind, le16(r, 4)}].push_back(read_materials(r, 6));
            }
        }
    }
    void recipes(Json &j, const char *kind, std::uint16_t id) const {
        j.begin_array("create");
        if (const auto it = create_.find({kind, id}); it != create_.end())
            for (const auto &list : it->second) materials(j, {}, list);
        j.end_array();
    }

    // The index of the description of each piece of a table of `count`: its own without an index table.
    std::vector<std::uint16_t> description_ids(std::optional<std::uint32_t> table, std::uint32_t count) const {
        std::vector<std::uint16_t> out(count);
        const auto ids = table ? bytes(*table, count * 2) : std::vector<std::uint8_t>{};
        for (std::uint32_t i = 0; i < count; ++i) out[i] = table ? le16(ids, 2 * i) : static_cast<std::uint16_t>(i);
        return out;
    }

    std::size_t weapons(Json &j) {
        std::size_t n = 0;
        const auto mult = bytes(*layout_.attack_multipliers, 44);
        const auto blade = bytes(*layout_.blade_weapons, f_.blades * kBladeSize);
        const auto gun = bytes(*layout_.gun_weapons, f_.guns * f_.gun_size);
        const auto blade_desc = description_ids(layout_.blade_descriptions, f_.blades);
        const auto gun_desc = description_ids(layout_.gun_descriptions, f_.guns);
        // Upgrade parents: the weapons whose list of next weapons holds this one.
        std::vector<std::vector<std::uint16_t>> parents(f_.blades + f_.guns);
        for (std::uint32_t i = 0; i < upgrades_.size(); ++i) {
            const std::uint32_t base = i < f_.blades ? 0 : f_.blades;
            for (const auto next : upgrades_[i].next)
                if (base + next < parents.size()) parents[base + next].push_back(static_cast<std::uint16_t>(i - base));
        }
        const auto sheet = weapon_icons();
        j.begin_array("weapons");
        for (int kind = 0; kind < 2; ++kind) {
            const bool is_blade = kind == 0;
            const auto count = is_blade ? f_.blades : f_.guns;
            const auto size = is_blade ? kBladeSize : f_.gun_size;
            for (std::uint32_t i = 1; i < count; ++i) {
                const std::span r((is_blade ? blade : gun).data() + i * size, size);
                const auto raw = le16(r, is_blade ? 0x0A : 0x08);
                if (raw == 0 || dummy(is_blade ? kTextBlades : kTextGuns, i)) continue;
                const auto model = le16(r, 0);
                const auto cls = bytes(*layout_.weapon_model_classes + model, 1)[0];
                if (cls >= 11) throw std::runtime_error("a weapon class is out of range");
                j.begin_object().value("uid", std::string(1, is_blade ? 'b' : 'g') + std::to_string(i)).value("id", i);
                j.value("kind", is_blade ? "blade" : "gun").value("class", cls);
                names(j, "className", kTextMisc, f_.text_weapon_classes + cls);
                names(j, "name", is_blade ? kTextBlades : kTextGuns, i);
                names(j, "description", is_blade ? kTextBladeDescriptions : kTextGunDescriptions,
                      (is_blade ? blade_desc : gun_desc)[i]);
                j.value("rarity", r[2] + 1).value("price", le32(r, 4)).value("rawAttack", raw);
                if (!sheet.empty() && r[2] < kRarities) j.value("iconSprite", cls * kRarities + r[2]);
                j.value("attack", static_cast<long long>(raw) * le32(mult, 4 * cls) / 100);
                if (is_blade) {
                    j.value("defense", r[0x0C]).value("affinity", signed8(r[0x0D])).value("slots", r[0x12]);
                    element(j, "element", r[0x0E], r[0x0F], kElements.size(), f_.text_elements);
                    element(j, "status", r[0x10], r[0x11], kStatus.size(), f_.text_status);
                    if (cls == 8) j.value("hornNotes", r[0x13]);
                    sharpness(j, cls, r[8], r[9]);
                } else {
                    j.value("defense", r[0x0A]).value("affinity", signed8(r[0x0D])).value("slots", r[0x0C]);
                    if (cls == 10) element(j, "element", r[f_.gun_element], r[f_.gun_element + 1], kElements.size(), f_.text_elements);
                    else j.null("element");
                    j.null("status");
                }
                const auto u = (is_blade ? 0 : f_.blades) + i;
                if (u < upgrades_.size()) {
                    j.begin_array("upgradeFrom");
                    for (const auto p : parents[u]) j.value({}, p);
                    j.end_array().begin_array("upgradeInto");
                    for (const auto c : upgrades_[u].next) j.value({}, c);
                    j.end_array();
                    materials(j, "upgradeMaterials", upgrades_[u].materials);
                }
                recipes(j, is_blade ? "blade" : "gun", static_cast<std::uint16_t>(i));
                j.end_object();
                ++n;
            }
        }
        j.end_array();
        if (!rarity_colours_.empty()) {
            j.begin_array("rarityColors"); // by rarity - 1
            for (const auto &c : rarity_colours_) {
                char hex[8];
                std::snprintf(hex, sizeof hex, "#%02x%02x%02x", c[0], c[1], c[2]);
                j.value({}, std::string(hex));
            }
            j.end_array();
        }
        if (!sheet.empty()) {
            j.begin_object("weaponIcons").value("size", kIconSize).value("columns", kRarities);
            j.value("count", static_cast<unsigned>(weapon_icons_)).value("sheet", sheet).end_object();
        }
        return n;
    }
    void element(Json &j, std::string_view key, std::uint8_t type, std::uint8_t value, std::size_t types,
                 std::size_t text_first) const {
        if (type == 0 || type >= types) {
            j.null(key);
            return;
        }
        j.begin_object(key).value("type", types == kElements.size() ? kElements[type] : kStatus[type]);
        j.value("value", value * 10);
        names(j, "name", kTextMisc, text_first + type - 1);
        j.end_object();
    }
    // The bar's colours, each colour's length in hits, cut at the weapon's maximum (150 + 50 per level) and with
    // Sharpness +1 (50 more, at most 450).
    void sharpness(Json &j, std::uint8_t cls, std::uint8_t bar, std::uint8_t level) const {
        const auto pointer = le32(bytes(*layout_.sharpness_bars + 4u * cls, 4), 0);
        const auto raw = bytes(pointer + 2u * f_.sharpness_colours * bar, 2 * f_.sharpness_colours);
        std::vector<int> ends(f_.sharpness_colours);
        for (std::size_t k = 0; k < ends.size(); ++k) ends[k] = static_cast<std::int16_t>(le16(raw, 2 * k));
        const int most = 150 + 50 * level;
        const auto cut = [&](std::string_view key, int limit) {
            j.begin_array(key);
            int start = 0;
            for (const int e : ends) {
                const int end = std::min(e, limit);
                j.value({}, std::max(0, end - start));
                start = std::max(start, end);
            }
            j.end_array();
        };
        j.begin_object("sharpness").value("max", most);
        cut("bar", most);
        cut("barPlus1", std::min(450, most + 50));
        j.end_object();
    }

    std::size_t armor(Json &j) {
        std::size_t n = 0;
        std::uint32_t address = *layout_.armor;
        auto descriptions = layout_.armor_descriptions;
        j.begin_array("armor");
        for (std::size_t s = 0; s < f_.armor.size(); ++s) {
            const auto count = f_.armor[s];
            const auto table = bytes(address, count * f_.armor_size);
            const auto desc = description_ids(descriptions, count);
            address += count * f_.armor_size;
            if (descriptions) *descriptions += (count * 2 + 3) & ~3u;
            for (std::uint32_t i = 1; i < count; ++i) {
                if (dummy(kTextArmor[s], i)) continue;
                const std::span r(table.data() + i * f_.armor_size, f_.armor_size);
                const auto f = r[f_.armor_flags];
                const auto stats = r.subspan(f_.armor_price); // price, defense, resistances, slots
                j.begin_object().value("uid", std::string(1, kArmorPrefix[s]) + std::to_string(i)).value("id", i);
                j.value("slot", kArmorSlots[s]);
                names(j, "name", kTextArmor[s], i);
                names(j, "description", kTextArmorDescriptions[s], desc[i]);
                j.value("male", (f & 1) != 0).value("female", (f & 2) != 0);
                j.value("blademaster", (f & 4) != 0).value("gunner", (f & 8) != 0);
                j.value("rarity", r[f_.armor_flags + 1] + 1).value("price", le32(stats, 0)).value("defense", stats[4]).value("slots", stats[10]);
                j.begin_object("resistances");
                for (std::size_t k = 0; k < kResistances.size(); ++k) j.value(kResistances[k], signed8(stats[5 + k]));
                j.end_object().begin_array("skills");
                for (std::size_t k = 0; k < 5; ++k)
                    if (const auto at = f_.armor_skills + 2 * k; r[at])
                        j.begin_object().value("tree", r[at]).value("points", signed8(r[at + 1])).end_object();
                j.end_array();
                recipes(j, kArmorSlots[s], static_cast<std::uint16_t>(i));
                j.end_object();
                ++n;
            }
        }
        j.end_array();
        return n;
    }

    // The skills a tree's total activates: a 7-byte record per tree (the tree, then the skill at -20, -15, -10, +10,
    // +15 and +20 points or more; 0 none), up to a tree 0xFF (read by 0x088D8984 when the equipment changes). Freedom 2's
    // 16-byte records have their own points, which are not the same for every tree.
    struct Activation {
        int points = 0;
        std::uint8_t skill = 0;
    };
    std::map<std::uint8_t, std::array<Activation, 6>> activations() const {
        static constexpr std::array<int, 6> kPoints{-20, -15, -10, 10, 15, 20};
        std::map<std::uint8_t, std::array<Activation, 6>> out;
        if (!layout_.skill_activations) return out;
        constexpr std::uint32_t kMax = 128;
        for (std::uint32_t k = 0; k < kMax; ++k) {
            const auto at = *layout_.skill_activations + k * f_.activation_size;
            const auto tree = bytes(at, 1)[0];
            if (tree == 0xFF) break;
            const auto r = bytes(at, f_.activation_size);
            auto &skills = out[tree];
            for (std::size_t s = 0; s < skills.size(); ++s)
                skills[s] = f_.activation_size == 7 ? Activation{kPoints[s], r[1 + s]} : Activation{signed8(r[2 + 2 * s]), r[3 + 2 * s]};
        }
        return out;
    }

    std::size_t skills(Json &j) const {
        const auto active = activations();
        j.begin_array("skillTrees");
        for (std::size_t i = 0; i < f_.skill_trees; ++i) {
            j.begin_object().value("id", static_cast<unsigned>(i));
            names(j, "name", kTextMisc, f_.text_skill_trees + i);
            // From the most points to the fewest, each skill once, at the threshold it starts at.
            if (const auto it = active.find(static_cast<std::uint8_t>(i)); it != active.end()) {
                const auto &s = it->second;
                j.begin_array("skills");
                for (std::size_t k = 5; k >= 3; --k) // +20, +15, +10
                    if (s[k].skill && (k == 3 || s[k].skill != s[k - 1].skill))
                        j.begin_object().value("points", s[k].points).value("skill", s[k].skill).end_object();
                for (std::size_t k = 2; k <= 2; --k) // -10, -15, -20 (k wraps around after 0)
                    if (s[k].skill && (k == 2 || s[k].skill != s[k + 1].skill))
                        j.begin_object().value("points", s[k].points).value("skill", s[k].skill).end_object();
                j.end_array();
            }
            j.end_object();
        }
        j.end_array().begin_array("skills");
        for (std::size_t i = 0; i < f_.skills; ++i) {
            j.begin_object().value("id", static_cast<unsigned>(i));
            names(j, "name", kTextMisc, f_.text_skills + i);
            j.end_object();
        }
        j.end_array();
        return f_.skill_trees;
    }

    std::size_t decorations(Json &j) const {
        std::size_t n = 0;
        const auto table = bytes(*layout_.decorations, f_.decorations * kDecorationSize);
        std::map<std::uint16_t, std::vector<Material>> made; // item -> materials
        if (layout_.decoration_recipes) {
            const auto recipes = bytes(*layout_.decoration_recipes, f_.decoration_recipes * f_.recipe_size);
            for (std::uint32_t k = 0; k < f_.decoration_recipes; ++k) {
                const std::span r(recipes.data() + k * f_.recipe_size, f_.recipe_size);
                const auto item = le16(r, 6);
                if (item && item < f_.items) made[item] = read_materials(r, 8);
            }
        }
        j.begin_array("decorations");
        for (std::uint32_t k = 1; k < f_.decorations && k < deco_items_.size(); ++k) {
            if (!deco_items_[k]) continue;
            const std::span r(table.data() + k * kDecorationSize, kDecorationSize);
            j.begin_object().value("item", deco_items_[k]).value("slots", r[0]).begin_array("skills");
            for (std::size_t s = 0; s < 2; ++s)
                if (r[8 + 2 * s])
                    j.begin_object().value("tree", r[8 + 2 * s]).value("points", signed8(r[9 + 2 * s])).end_object();
            j.end_array();
            if (const auto it = made.find(deco_items_[k]); it != made.end()) materials(j, "materials", it->second);
            j.end_object();
            ++n;
        }
        j.end_array();
        return n;
    }

    std::size_t combos(Json &j) const {
        const auto list = bytes(*layout_.combo_list, f_.combos * 4);
        const auto index = bytes(*layout_.combo_index, f_.items * 2);
        const auto rates = bytes(*layout_.combo_rates, 7);
        j.begin_array("combinations");
        for (std::uint32_t k = 0; k < f_.combos; ++k) {
            const auto a = le16(list, 4 * k), b = le16(list, 4 * k + 2);
            const auto low = std::min(a, b), high = std::max(a, b);
            j.begin_object().value("number", k + 1).value("a", a).value("b", b);
            if (low < f_.items) {
                const std::uint32_t found = index[2u * low], first = index[2u * low + 1];
                const auto records = bytes(*layout_.combo_records + first * f_.combo_record_size, found * f_.combo_record_size);
                for (std::uint32_t r = 0; r < found; ++r) {
                    const std::span rec(records.data() + r * f_.combo_record_size, f_.combo_record_size);
                    if (le16(rec, 0) != high) continue;
                    j.value("result", le16(rec, 2));
                    if (rec[4] < rates.size()) j.value("rate", rates[rec[4]]);
                    j.value("alchemy", (rec[7] & 1) != 0);
                    break;
                }
            }
            j.end_object();
        }
        j.end_array();
        return f_.combos;
    }

    // The menu text lists the monsters twice. The first list (by id) gives a subspecies its species' name; the second
    // names it ("Pink Rathian") but leaves out the dummies and one duplicate, so it is aligned with the first on the
    // reference language: in order, by the names' last word or, in the Japanese text (no spaces; a subspecies is its
    // species' name followed by "subspecies"), by a full name that starts with the first list's name. When the
    // alignment does not use the whole second list, the names stay as they are.
    std::vector<std::optional<std::size_t>> monster_full_names() const {
        const auto last_word = [](std::string_view name) {
            const auto at = name.find_last_of(" .");
            return at == std::string_view::npos ? name : name.substr(at + 1);
        };
        std::vector<std::optional<std::size_t>> out(f_.monsters);
        std::size_t k = 1;
        for (std::size_t i = 1; i < f_.monsters; ++i) {
            if (dummy(kTextMisc, f_.text_monsters + i)) continue;
            while (k < f_.monsters_full && dummy(kTextMisc, f_.text_monsters_full + k)) ++k;
            if (k == f_.monsters_full) break;
            const std::string_view full = text(0, kTextMisc, f_.text_monsters_full + k);
            const std::string_view base = text(0, kTextMisc, f_.text_monsters + i);
            if (last_word(full) == last_word(base) || full.starts_with(base)) out[i] = k++;
        }
        if (k != f_.monsters_full) return std::vector<std::optional<std::size_t>>(f_.monsters);
        return out;
    }

    // A gallery note's header "[Name: Class]" (or the same in full-width brackets and colon) and its text, the lines
    // joined; std::nullopt when it has no header.
    struct Note {
        std::string name, kind, text;
    };
    static std::optional<Note> gallery_note(std::string_view s) {
        // The Japanese text's full-width brackets and colon, in UTF-8.
        constexpr std::string_view kOpenJa = "\xE3\x80\x90", kCloseJa = "\xE3\x80\x91", kColonJa = "\xEF\xBC\x9A";
        const bool ja = s.find(kOpenJa) != std::string_view::npos;
        const auto open = ja ? s.find(kOpenJa) : s.find('['), close = ja ? s.find(kCloseJa) : s.find(']');
        const std::size_t open_size = ja ? kOpenJa.size() : 1, close_size = ja ? kCloseJa.size() : 1;
        if (open == std::string_view::npos || close == std::string_view::npos || close < open) return std::nullopt;
        const auto trim = [](std::string_view v) {
            while (!v.empty() && (v.front() == ' ' || v.front() == '\n')) v.remove_prefix(1);
            while (!v.empty() && (v.back() == ' ' || v.back() == '\n')) v.remove_suffix(1);
            return std::string(v);
        };
        const auto header = s.substr(open + open_size, close - open - open_size);
        const auto colon = ja ? header.find(kColonJa) : header.find(':');
        const std::size_t colon_size = ja ? kColonJa.size() : 1;
        Note note{trim(header.substr(0, colon)), colon == std::string_view::npos ? "" : trim(header.substr(colon + colon_size)), {}};
        for (const char c : trim(s.substr(close + close_size))) {
            if (c == '\n') {
                // Japanese has no spaces between words: its lines are joined as they are.
                if (!ja && !note.text.empty() && note.text.back() != ' ') note.text += ' ';
            } else if (c != ' ' || (!note.text.empty() && note.text.back() != ' ')) {
                note.text += c;
            }
        }
        return note;
    }

    // A monster without parts of its own has no pointer, or one outside the overlay.
    void weakness(Json &j, std::uint32_t monster) {
        if (!layout_.game_overlay || !layout_.monster_parts) return;
        const auto &o = *layout_.game_overlay;
        const auto inside = [&](std::uint32_t a) { return a >= o.address && a - o.address < overlay_size(o); };
        const auto states = le32(overlay_bytes(o, *layout_.monster_parts + monster * f_.monster_size, 4), 0);
        if (!inside(states)) return;
        const auto parts = le32(overlay_bytes(o, states, 4), 0);
        constexpr std::uint32_t kParts = 7, kPartSize = 10;
        if (inside(parts)) games::write_weakness(j, overlay_bytes(o, parts, kParts * kPartSize), {.size = kPartSize, .first = 1});
    }

    std::size_t monsters(Json &j) {
        std::size_t n = 0;
        const auto full = monster_full_names();
        const auto name_index = [&](std::size_t i) { return full[i] ? f_.text_monsters_full + *full[i] : f_.text_monsters + i; };
        // The icon atlas as a PNG (the wiki goes on without it when it cannot be read).
        std::uint32_t icons = 0; // cells
        if (layout_.item_icon_file && in_.encode_png) {
            const auto atlas = decode_icon_atlas(in_.file(*layout_.item_icon_file), kMonsterIconImage);
            constexpr std::uint32_t width = kMonsterIconColumns * kMonsterIconSize;
            const std::uint32_t rows = atlas ? std::min(kMonsterIconRows, atlas->height / kMonsterIconSize) : 0, height = rows * kMonsterIconSize;
            if (atlas && atlas->width >= width && rows > kUnknownMonsterIcon / kMonsterIconColumns) {
                std::vector<std::uint32_t> rgba(std::size_t{width} * height);
                for (std::uint32_t y = 0; y < height; ++y)
                    std::copy_n(atlas->rgba.begin() + std::size_t{y} * atlas->width, width, rgba.begin() + std::size_t{y} * width);
                const auto png = in_.encode_png(width, height, rgba);
                if (!png.empty()) {
                    j.begin_object("monsterIcons").value("size", kMonsterIconSize).value("columns", kMonsterIconColumns);
                    if (rows != kMonsterIconRows) j.value("count", rows * kMonsterIconColumns); // the page takes 8 rows without it
                    j.value("unknown", kUnknownMonsterIcon).value("sheet", "data:image/png;base64," + base64(png)).end_object();
                    icons = rows * kMonsterIconColumns;
                }
            }
        }
        j.begin_array("monsters");
        for (std::size_t i = 0; i < f_.monsters; ++i) {
            if (dummy(kTextMisc, f_.text_monsters + i)) continue;
            if (std::find(kNotMonsters.begin(), kNotMonsters.end(), i) != kNotMonsters.end()) continue;
            j.begin_object().value("id", static_cast<unsigned>(i));
            names(j, "name", kTextMisc, name_index(i));
            for (const auto &[monster, cell] : kMonsterIcons)
                if (cell < icons && monster == i) j.value("icon", cell);
            weakness(j, static_cast<std::uint32_t>(i));
            // The notes whose header names this monster (with a class: the others are movies and maps), on the
            // reference language; each language's note at the same place.
            const auto name = clean_text(text(0, kTextMisc, name_index(i)));
            std::vector<std::size_t> notes;
            for (std::size_t k = 0; k < f_.notes; ++k) {
                const auto note = gallery_note(clean_text(text(0, kTextMisc, f_.text_notes + k)));
                if (note && !note->kind.empty() && note->name == name) notes.push_back(f_.text_notes + k);
            }
            if (!notes.empty()) {
                j.begin_object("kind");
                for (std::size_t l = 0; l < texts_.size(); ++l)
                    if (const auto note = gallery_note(clean_text(text(l, kTextMisc, notes.front()))))
                        j.value(texts_[l].language, note->kind);
                j.end_object().begin_array("notes");
                for (const auto at : notes) {
                    j.begin_object();
                    for (std::size_t l = 0; l < texts_.size(); ++l)
                        if (const auto note = gallery_note(clean_text(text(l, kTextMisc, at))))
                            j.value(texts_[l].language, note->text);
                    j.end_object();
                }
                j.end_array();
            }
            j.end_object();
            ++n;
        }
        j.end_array();
        return n;
    }

    // A map's name in the menu text.
    std::optional<std::size_t> map_text(std::uint8_t map) const {
        for (const auto &m : f_.maps)
            if (map >= m.first && map <= m.last) return m.text + (map - m.first);
        return std::nullopt;
    }
    static std::string c_string(std::span<const std::uint8_t> d, std::uint32_t o) {
        std::string s;
        while (o < d.size() && d[o]) s += static_cast<char>(d[o++]);
        return clean_text(s);
    }
    std::size_t quests(Json &j) const {
        static constexpr std::array<const char *, 6> kFields{"name", "goal", "failure", "description", "monsters", "client"};
        std::size_t n = 0;
        j.begin_array("quests");
        for (auto file = *layout_.quest_files_first; file <= *layout_.quest_files_last; ++file) {
            const auto d = in_.file(file);
            if (d.size() < 4) throw std::runtime_error("quest file " + std::to_string(file) + " cannot be read");
            const std::span<const std::uint8_t> data(d);
            const auto first = le32(data, 0);
            for (std::uint32_t at = 0; at < first && at + 4 <= data.size(); at += 4) {
                const auto o = le32(data, at);
                if (!o) continue;
                if (o + 0x30 > data.size()) throw std::runtime_error("a quest is outside its file");
                const auto h = data.subspan(o, 0x30);
                const auto id = le16(h, 0x18);
                j.begin_object().value("id", id).value("file", file).value("level", h[0x1A]);
                // Match the runtime label's bit and id guard; no flag meaning is established for shared-reader titles.
                if (std::string_view(f_.game) == "mhfu")
                    j.value("keyQuest", (le32(h, 0) & (1u << 26)) != 0 &&
                        ((id >= 1000 && id < 4000) || (id >= 10000 && id < 12000)));
                j.value("objective", h[0]).value("fee", le32(h, 4)).value("reward", le32(h, 8));
                j.value("minutes", le32(h, 0x10) / 1800).value("map", h[0x1C]);
                if (const auto t = map_text(h[0x1C])) names(j, "mapName", kTextMisc, *t);
                if (h[0x20] == 1 || h[0x20] == 2)
                    j.begin_object("target").value("kind", h[0x20] == 1 ? "monster" : "item").value("id", le16(h, 0x24))
                        .value("count", le16(h, 0x26)).end_object();
                const auto languages = le32(h, 0x14);
                j.begin_object("text");
                for (std::size_t slot = 0; slot < layout_.quest_languages.size(); ++slot) {
                    const auto &lang = layout_.quest_languages[slot];
                    if (lang.empty() || languages + 4 * slot + 4 > data.size()) continue;
                    const auto block = le32(data, languages + 4 * slot);
                    if (block + 24 > data.size()) continue;
                    j.begin_object(lang);
                    for (std::size_t f = 0; f < kFields.size(); ++f)
                        j.value(kFields[f], c_string(data, le32(data, block + 4 * f)));
                    j.end_object();
                }
                j.end_object().end_object();
                ++n;
            }
        }
        j.end_array();
        return n;
    }
};

} // namespace

std::vector<std::vector<std::string>> parse_text(std::span<const std::uint8_t> d) {
    std::vector<std::vector<std::string>> out;
    if (d.size() < 8) return out;
    const auto n = le32(d, 0);
    if (n > 256 || 8 + 4 * static_cast<std::size_t>(n) > d.size()) return out;
    for (std::uint32_t t = 0; t < n; ++t) {
        const auto base = le32(d, 8 + 4 * t);
        std::vector<std::string> strings;
        for (std::size_t i = 0; base + 4 * i + 4 <= d.size(); ++i) {
            const auto o = le32(d, base + 4 * i);
            if (o == 0xFFFFFFFFu) break;
            std::string s;
            for (std::size_t p = static_cast<std::size_t>(base) + o; p < d.size() && d[p]; ++p) s += static_cast<char>(d[p]);
            strings.push_back(std::move(s));
        }
        out.push_back(std::move(strings));
    }
    return out;
}

std::string clean_text(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '~' && i + 3 < s.size() && (s[i + 1] == 'C' || s[i + 1] == 'B') &&
            std::isdigit(static_cast<unsigned char>(s[i + 2])) && std::isdigit(static_cast<unsigned char>(s[i + 3]))) {
            i += 3;
            continue;
        }
        out += s[i];
    }
    return out;
}

Result extract(const Input &input, const Layout &layout) {
    return Extractor(input, layout).run();
}

std::optional<IconAtlas> decode_icon_atlas(std::span<const std::uint8_t> b, std::uint32_t index) {
    // ".TMH0.14", the image count, then each image: its size (header included), 32 bytes of header with the format at
    // +24 (5: 8-bit indexed, 4: 4-bit) and the size at +28 (width | height << 16), the pixels (swizzled), then the palette: 16
    // bytes of header (its size, ?, its format 3: RGBA8888, its count) and the colours.
    static constexpr std::string_view kMagic = ".TMH0.14";
    if (b.size() < 48 || !std::equal(kMagic.begin(), kMagic.end(), b.begin()) || le32(b, 8) <= index) return std::nullopt;
    std::size_t image = 16;
    for (std::uint32_t k = 0; k < index; ++k) { // the images before it
        const std::uint32_t size = le32(b, image);
        if (size < 48 || size > b.size() - image - 48) return std::nullopt;
        image += size;
    }
    const std::uint32_t size = le32(b, image), dimensions = le32(b, image + 28);
    const std::uint32_t width = dimensions & 0xFFFF, height = dimensions >> 16;
    const std::uint32_t format = le32(b, image + 24), per_byte = format == 4 ? 2 : 1, colours = format == 4 ? 16 : 256;
    if ((format != 4 && format != 5) || width == 0 || height == 0 || width % (16 * per_byte) != 0 || height % 8 != 0 ||
        width > 1024 || height > 1024)
        return std::nullopt;
    const std::size_t pixels = image + 32, palette = pixels + std::size_t{width} * height / per_byte;
    if (size > b.size() - image || palette + 16 + 4 * colours > image + size) return std::nullopt;
    if (le32(b, palette + 8) != 3 || le32(b, palette + 12) != colours) return std::nullopt;
    IconAtlas atlas{width, height, std::vector<std::uint32_t>(std::size_t{width} * height)};
    for (std::uint32_t v = 0; v < height; ++v) {
        for (std::uint32_t u = 0; u < width; ++u) {
            // Swizzled: blocks of 16 bytes by 8 rows, row by row; two 4-bit pixels a byte, the low one first.
            const std::uint32_t x = u / per_byte;
            const std::size_t s = std::size_t{v / 8} * (width / per_byte) * 8 + (x / 16) * 128 + (v % 8) * 16 + x % 16;
            const std::uint32_t byte = b[pixels + s];
            const std::uint32_t index = per_byte == 1 ? byte : u % 2 ? byte >> 4 : byte & 15;
            atlas.rgba[std::size_t{v} * width + u] = le32(b, palette + 16 + 4u * index);
        }
    }
    return atlas;
}

std::vector<std::uint32_t> tinted_icon(const IconAtlas &atlas, std::uint32_t icon, std::array<std::uint8_t, 3> colour) {
    const std::uint32_t cell = icon_cell(icon);
    return tinted_square(atlas, cell % kIconColumns * kIconSize, cell / kIconColumns * kIconSize, colour);
}

std::optional<std::array<std::uint8_t, 3>> rarity_colour(std::span<const std::uint8_t> indices,
                                                         std::span<const std::uint8_t> palette, std::uint8_t rarity) {
    if (rarity >= indices.size() || indices[rarity] * 4u + 3u > palette.size()) return std::nullopt;
    const auto *c = palette.data() + indices[rarity] * 4u;
    return std::array<std::uint8_t, 3>{c[0], c[1], c[2]};
}

std::vector<std::uint32_t> tinted_square(const IconAtlas &atlas, std::uint32_t x0, std::uint32_t y0,
                                         std::array<std::uint8_t, 3> colour) {
    if (x0 + kIconSize > atlas.width || y0 + kIconSize > atlas.height) return {};
    std::vector<std::uint32_t> out(kIconSize * kIconSize);
    for (std::uint32_t y = 0; y < kIconSize; ++y) {
        for (std::uint32_t x = 0; x < kIconSize; ++x) {
            const std::uint32_t p = atlas.rgba[std::size_t{y0 + y} * atlas.width + x0 + x];
            std::uint32_t q = p & 0xFF000000u;
            for (unsigned c = 0; c < 3; ++c)
                q |= ((((p >> (8 * c)) & 0xFFu) * colour[c] + 127) / 255) << (8 * c);
            out[y * kIconSize + x] = q;
        }
    }
    return out;
}

std::string base64(std::span<const std::uint8_t> bytes) {
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::uint32_t n = std::uint32_t{bytes[i]} << 16 | (i + 1 < bytes.size() ? std::uint32_t{bytes[i + 1]} << 8 : 0u) |
                                (i + 2 < bytes.size() ? bytes[i + 2] : 0u);
        out += kDigits[n >> 18];
        out += kDigits[(n >> 12) & 63];
        out += i + 1 < bytes.size() ? kDigits[(n >> 6) & 63] : '=';
        out += i + 2 < bytes.size() ? kDigits[n & 63] : '=';
    }
    return out;
}

ElfImage::ElfImage(std::vector<std::uint8_t> file) : file_(std::move(file)) {
    const std::span<const std::uint8_t> f(file_);
    if (f.size() < 0x34 || f[0] != 0x7F || f[1] != 'E' || f[2] != 'L' || f[3] != 'F' || f[4] != 1)
        throw std::runtime_error("the executable is not a 32-bit ELF file");
    const auto ph = le32(f, 0x1C);
    const auto count = le16(f, 0x2C);
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::size_t p = ph + 32u * k;
        if (p + 32 > f.size()) break;
        if (le32(f, p) != 1) continue; // PT_LOAD
        const Segment s{le32(f, p + 8), le32(f, p + 4), le32(f, p + 16)};
        if (static_cast<std::size_t>(s.offset) + s.size <= f.size()) segments_.push_back(s);
    }
}

bool ElfImage::read(std::uint32_t address, std::span<std::uint8_t> out) const {
    for (const auto &s : segments_) {
        if (address < s.address || address - s.address > s.size || out.size() > s.size - (address - s.address)) continue;
        std::copy_n(file_.begin() + s.offset + (address - s.address), out.size(), out.begin());
        return true;
    }
    return false;
}

std::array<std::uint8_t, 20> sha1(std::span<const std::uint8_t> bytes) {
    std::array<std::uint32_t, 5> h{0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::vector<std::uint8_t> m(bytes.begin(), bytes.end());
    const std::uint64_t bits = static_cast<std::uint64_t>(bytes.size()) * 8;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; --i) m.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
    const auto rotl = [](std::uint32_t x, int c) { return (x << c) | (x >> (32 - c)); };
    for (std::size_t block = 0; block < m.size(); block += 64) {
        std::array<std::uint32_t, 80> w{};
        for (std::size_t t = 0; t < 16; ++t)
            w[t] = static_cast<std::uint32_t>(m[block + 4 * t]) << 24 | static_cast<std::uint32_t>(m[block + 4 * t + 1]) << 16 |
                   static_cast<std::uint32_t>(m[block + 4 * t + 2]) << 8 | m[block + 4 * t + 3];
        for (std::size_t t = 16; t < 80; ++t) w[t] = rotl(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
        auto [a, b, c, d, e] = h;
        for (std::size_t t = 0; t < 80; ++t) {
            std::uint32_t f, k;
            if (t < 20) f = (b & c) | (~b & d), k = 0x5A827999u;
            else if (t < 40) f = b ^ c ^ d, k = 0x6ED9EBA1u;
            else if (t < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDCu;
            else f = b ^ c ^ d, k = 0xCA62C1D6u;
            const auto x = rotl(a, 5) + f + e + k + w[t];
            e = d, d = c, c = rotl(b, 30), b = a, a = x;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    std::array<std::uint8_t, 20> out{};
    for (std::size_t i = 0; i < 20; ++i) out[i] = static_cast<std::uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
    return out;
}

void quest_cipher(std::span<std::uint8_t> data, std::span<const std::uint8_t> key) {
    if (data.size() < 8 || key.size() < kQuestKeySize) return;
    std::array<std::uint32_t, 4> mul{}, mod{};
    std::array<std::uint16_t, 4> seed{};
    for (std::size_t k = 0; k < 4; ++k) {
        mul[k] = le32(key, 4 * k), mod[k] = le32(key, 16 + 4 * k);
        seed[k] = le16(data, 2 * k);
        if (seed[k] == 0) seed[k] = static_cast<std::uint16_t>(mul[k]);
        if (mod[k] == 0) return;
    }
    // Each 16-bit word is XORed with the next value of one of four generators, chosen by the word's position.
    for (std::size_t at = 8; at + 2 <= data.size(); at += 2) {
        const auto k = (at >> 1) & 3;
        seed[k] = static_cast<std::uint16_t>(static_cast<std::uint32_t>(seed[k]) * mul[k] % mod[k]);
        data[at] ^= static_cast<std::uint8_t>(seed[k]);
        data[at + 1] ^= static_cast<std::uint8_t>(seed[k] >> 8);
    }
}

std::optional<std::vector<std::uint8_t>> decrypt_quest(std::span<const std::uint8_t> file, std::span<const std::uint8_t> key) {
    // 8 bytes of seeds, a 24-byte header (u32 size, the SHA-1 of the block and the salt), then the block.
    if (file.size() < 0x20 || key.size() < kQuestKeySize) return std::nullopt;
    std::vector<std::uint8_t> plain(file.begin(), file.end());
    quest_cipher(plain, key);
    const std::span<const std::uint8_t> p(plain);
    const auto size = le32(p, 8);
    if (size > plain.size() - 0x20) return std::nullopt;
    std::vector<std::uint8_t> block(plain.begin() + 0x20, plain.begin() + 0x20 + size);
    std::vector<std::uint8_t> salted(block);
    salted.insert(salted.end(), key.begin() + 32, key.begin() + 48);
    const auto digest = sha1(salted);
    if (!std::equal(digest.begin(), digest.end(), plain.begin() + 12)) return std::nullopt;
    return block;
}

std::optional<int> quest_rank(std::uint32_t id) {
    if (id < 2000 || (id >= 10000 && id < 11000)) return 0; // the Guild's low rank, the Village Elder's quests
    if (id < 3000 || (id >= 11000 && id < 12000)) return 1; // the Guild's high rank, Nekoht's quests
    if (id < 4000) return 2;
    return std::nullopt;
}

} // namespace mhf::mhfu::wiki
