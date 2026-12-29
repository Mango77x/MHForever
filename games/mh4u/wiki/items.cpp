#include "items.hpp"

#include "texture.hpp"
#include "wiki.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::mh4u::wiki {
namespace {

constexpr std::uint32_t kItemSize = 20, kDecorationSize = 8, kRecipeSize = 24, kActivationSize = 30, kGroupSize = 4,
                        kComboSize = 8, kStockSize = 6;
constexpr std::uint8_t kTypeAmmo = 1, kTypeDecoration = 3, kTypeCoating = 4;
constexpr std::uint8_t kFlagField = 8, kFlagUnlimited = 0x40;
constexpr std::uint32_t kMaxList = 1000; // a list without its end is not one

// The item icons are 24-pixel squares of one sheet, 10 a row from row 208.
constexpr std::uint32_t kIconSize = 24, kIconsPerRow = 10, kIconsTop = 208, kSheetColumns = 16;
constexpr const char *kIconSheet = "lyt\\common\\texture\\cmn_icon_GSM_NOMIP";
constexpr const char *kTexts = "core_common";

[[noreturn]] void unexpected(const char *what) {
    throw std::runtime_error(std::string("the ") + what + " do not look as expected");
}

int signed8(std::uint8_t v) { return static_cast<std::int8_t>(v); }

// Runs the static initialiser that builds the icon colours: straight-line ARM code of moves, logic and stores, with
// one load of its literal pool. Anything else throws. Gives the words it stores, by address.
std::map<std::uint32_t, std::uint32_t> run_initialiser(const Source &source, std::uint32_t begin, std::uint32_t end) {
    std::array<std::uint32_t, 16> r{};
    std::map<std::uint32_t, std::uint32_t> stored;
    for (std::uint32_t pc = begin; pc < end; pc += 4) {
        const std::uint32_t w = le32(source.code(pc, 4), 0), n = w >> 16 & 15, d = w >> 12 & 15;
        if (w >> 28 != 14 || d == 15) unexpected("icon colours");
        if ((w & 0x0F700000) == 0x05100000) { // ldr rd, [pc, #offset]  (or -offset)
            if (n != 15) unexpected("icon colours");
            const std::uint32_t offset = w & 0xFFF;
            r[d] = le32(source.code(w & 0x00800000 ? pc + 8 + offset : pc + 8 - offset, 4), 0);
        } else if ((w & 0x0FF00000) == 0x05800000) { // str rd, [rn, #offset]
            stored[r[n] + (w & 0xFFF)] = r[d];
        } else if ((w & 0x0C100000) == 0) { // data processing without flags
            std::uint32_t operand = 0;
            if (w & 0x02000000) {
                const std::uint32_t rotate = w >> 7 & 30, value = w & 0xFF;
                operand = rotate ? value >> rotate | value << (32 - rotate) : value;
            } else {
                const std::uint32_t shift = w >> 7 & 31, kind = w >> 5 & 3, value = r[w & 15];
                if ((w & 0x10) || kind > 1 || (kind == 1 && shift == 0)) unexpected("icon colours");
                operand = kind == 0 ? value << shift : value >> shift;
            }
            switch (w >> 21 & 15) {
            case 0: r[d] = r[n] & operand; break;
            case 12: r[d] = r[n] | operand; break;
            case 13: r[d] = operand; break;
            case 14: r[d] = r[n] & ~operand; break;
            default: unexpected("icon colours");
            }
        } else {
            unexpected("icon colours");
        }
    }
    return stored;
}

class Writer {
public:
    Writer(Json &json, Source &source, const ItemTables &tables)
        : j_(json), source_(source), t_(tables), records_(source.code(tables.items, std::size_t{tables.item_count} * kItemSize)),
          used_(tables.item_count) {
        // The game's unused items: described as a dummy, or without a text (the game's "Invalid Message"); and the last
        // one, which its code treats as no item.
        for (std::uint32_t i = 1; i + 1 < t_.item_count; ++i) {
            const std::string name = reference("msg\\itemName", i), description = reference("msg\\itemExp", i);
            // The Japanese text of the one item the others describe as "Dummy data for the software".
            constexpr std::string_view kDummyJa = "\xE3\x82\xBD\xE3\x83\x95\xE3\x83\x88\xE4\xBB\xAE\xE3\x83\x87\xE3\x83\xBC\xE3\x82\xBF";
            used_[i] = !name.empty() && !description.empty() && description != "Invalid Message" && !description.starts_with("dummy") &&
                       !description.starts_with("Dummy") && description != kDummyJa;
        }
    }

    void write() {
        items();
        skills();
        decorations();
        combinations();
        shops();
    }

private:
    std::string reference(const char *table, std::uint32_t index) {
        const auto text = source_.string(kTexts, table, index);
        const auto at = text.find(source_.languages().front().code);
        return at == text.end() ? std::string{} : at->second;
    }
    void text(std::string_view key, const char *table, std::uint32_t index) { j_.text(key, source_.string(kTexts, table, index)); }
    [[nodiscard]] std::span<const std::uint8_t> record(std::uint32_t item) const {
        return records_.subspan(std::size_t{item} * kItemSize, kItemSize);
    }
    std::uint32_t check_item(std::uint32_t item, const char *what) const {
        if (item == 0 || item >= t_.item_count) unexpected(what);
        return item;
    }

    // Each item's square in the sheet, and the sheet as a data: URL (empty when the icons cannot be read or encoded).
    std::vector<std::optional<std::uint32_t>> icons(std::string &sheet, std::uint32_t &count) {
        std::vector<std::optional<std::uint32_t>> out(t_.item_count);
        if (!source_.input().encode_png) return out;
        const auto image = decode_texture(source_.texture(kTexts, kIconSheet));
        if (!image) return out;
        const auto colours = run_initialiser(source_, t_.colour_code, t_.colour_code_end);
        std::map<std::pair<std::uint8_t, std::uint8_t>, std::uint32_t> squares; // (icon, colour) -> square
        std::vector<Image> pixels;
        for (std::uint32_t i = 0; i < t_.item_count; ++i) {
            if (!used_[i]) continue;
            const std::uint8_t icon = record(i)[4], colour = record(i)[5];
            const std::uint32_t x = icon % kIconsPerRow * kIconSize, y = kIconsTop + icon / kIconsPerRow * kIconSize;
            const auto at = colours.find(t_.colours + 4u * colour);
            if (colour >= t_.colour_count || at == colours.end() || x + kIconSize > image->width || y + kIconSize > image->height) continue;
            const auto [square, added] = squares.try_emplace({icon, colour}, static_cast<std::uint32_t>(pixels.size()));
            if (added) {
                const std::uint32_t c = at->second;
                Image cut = crop(*image, x, y, kIconSize, kIconSize);
                for (auto &p : cut.rgba)
                    p = tint(p, {static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c >> 16)});
                pixels.push_back(std::move(cut));
            }
            out[i] = square->second;
        }
        if (pixels.empty()) return out;
        count = static_cast<std::uint32_t>(pixels.size());
        const std::uint32_t width = kSheetColumns * kIconSize, height = (count + kSheetColumns - 1) / kSheetColumns * kIconSize;
        std::vector<std::uint32_t> rgba(std::size_t{width} * height);
        for (std::uint32_t k = 0; k < count; ++k)
            for (std::uint32_t y = 0; y < kIconSize; ++y)
                std::copy_n(pixels[k].rgba.begin() + y * kIconSize, kIconSize,
                            rgba.begin() + (k / kSheetColumns * kIconSize + y) * width + k % kSheetColumns * kIconSize);
        const Bytes png = source_.input().encode_png(width, height, rgba);
        if (png.empty()) return std::vector<std::optional<std::uint32_t>>(t_.item_count);
        sheet = "data:image/png;base64," + base64(png);
        return out;
    }

    void items() {
        std::string sheet;
        std::uint32_t count = 0;
        const auto sprites = icons(sheet, count);
        j_.begin_array("items");
        for (std::uint32_t i = 0; i < t_.item_count; ++i) {
            if (!used_[i]) continue;
            const auto r = record(i);
            // 1 an item used in the field, 2 ammunition, 4 a coating, 0 the others.
            const int type = r[0] == kTypeAmmo ? 2 : r[0] == kTypeCoating ? 4 : r[2] & kFlagField ? 1 : 0;
            j_.begin_object().value("id", i);
            text("name", "msg\\itemName", i);
            text("description", "msg\\itemExp", i);
            j_.value("rarity", r[1] + 1);
            if (!(r[2] & kFlagUnlimited)) j_.value("maxCarry", r[3]); // else there is no limit
            j_.value("type", type).value("icon", r[4]).value("iconColor", r[5]).value("buy", le32(r, 16)).value("sell", le32(r, 12));
            if (sprites[i]) j_.value("iconSprite", *sprites[i]);
            j_.end_object();
        }
        j_.end_array();
        if (!sheet.empty())
            j_.begin_object("itemIcons").value("size", kIconSize).value("columns", kSheetColumns).value("count", count)
                .value("sheet", std::string_view(sheet)).end_object();
    }

    void skills() {
        std::map<std::uint32_t, std::vector<std::pair<int, std::uint32_t>>> given; // tree -> (points, skill), most points first
        std::set<std::uint32_t> used;
        for (std::uint32_t k = 0;; ++k) {
            const std::uint32_t at = t_.activation + k * kActivationSize;
            const std::uint32_t tree = le16(source_.code(at, 2), 0);
            if (tree == 0xFFFF) break;
            if (tree == 0 || tree >= t_.tree_count || k >= t_.tree_count) unexpected("skill activations");
            const auto r = source_.code(at, kActivationSize);
            auto &list = given[tree];
            for (std::size_t s = 0; s < 7; ++s) {
                const int points = signed8(r[2 + 4 * s]);
                const std::uint32_t skill = le16(r, 4 + 4 * s);
                if (skill >= t_.skill_count) unexpected("skill activations");
                if (skill == 0) continue;
                list.emplace_back(points, skill);
                used.insert(skill);
            }
            std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
            // A skill that several totals give starts at the one nearest zero.
            for (std::size_t s = 0; s + 1 < list.size();) {
                const auto &a = list[s], &b = list[s + 1];
                if (a.second != b.second || (a.first > 0) != (b.first > 0)) ++s;
                else list.erase(list.begin() + static_cast<std::ptrdiff_t>(a.first > 0 ? s : s + 1));
            }
        }
        j_.begin_array("skillTrees");
        for (std::uint32_t tree = 1; tree < t_.tree_count; ++tree) {
            j_.begin_object().value("id", tree);
            text("name", "msg\\skillType", tree);
            text("description", "msg\\skillTypeExp", tree);
            j_.begin_array("skills");
            for (const auto &[points, skill] : given[tree]) j_.begin_object().value("points", points).value("skill", skill).end_object();
            j_.end_array().end_object();
        }
        j_.end_array().begin_array("skills");
        for (const std::uint32_t skill : used) {
            j_.begin_object().value("id", skill);
            text("name", "msg\\skillName", skill);
            text("description", "msg\\skillExp", skill);
            j_.end_object();
        }
        j_.end_array();
    }

    using Materials = std::vector<std::pair<std::uint32_t, std::uint32_t>>; // item, quantity
    void materials(std::string_view key, const Materials &list) {
        j_.begin_array(key);
        for (const auto &[item, quantity] : list) j_.begin_object().value("item", item).value("quantity", quantity).end_object();
        j_.end_array();
    }

    void decorations() {
        std::map<std::uint32_t, std::vector<Materials>> made; // item -> its recipes
        const auto recipes = source_.code(t_.recipes, std::size_t{t_.recipe_count} * kRecipeSize);
        for (std::uint32_t k = 0; k < t_.recipe_count; ++k) {
            const auto r = recipes.subspan(std::size_t{k} * kRecipeSize, kRecipeSize);
            Materials list;
            for (std::size_t m = 0; m < 4; ++m)
                if (const std::uint32_t item = le16(r, 4 + 4 * m)) list.emplace_back(check_item(item, "decoration recipes"), le16(r, 6 + 4 * m));
            made[check_item(le16(r, 2), "decoration recipes")].push_back(std::move(list));
        }
        const auto table = source_.code(t_.decorations, std::size_t{t_.decoration_count} * kDecorationSize);
        j_.begin_array("decorations");
        for (std::uint32_t i = 0; i < t_.item_count; ++i) {
            if (!used_[i] || record(i)[0] != kTypeDecoration) continue;
            const std::uint32_t index = le16(record(i), 10);
            if (index == 0 || index >= t_.decoration_count) unexpected("decorations");
            const auto r = table.subspan(std::size_t{index} * kDecorationSize, kDecorationSize);
            if (le16(r, 0) != i) unexpected("decorations");
            j_.begin_object().value("item", i).value("slots", r[2]).begin_array("skills");
            for (std::size_t s = 3; s < 7; s += 2)
                if (r[s]) j_.begin_object().value("tree", r[s]).value("points", signed8(r[s + 1])).end_object();
            j_.end_array();
            if (const auto at = made.find(i); at != made.end()) {
                materials("materials", at->second.front());
                if (at->second.size() > 1) {
                    j_.begin_array("create");
                    for (const auto &list : at->second) materials({}, list);
                    j_.end_array();
                }
            }
            j_.end_object();
        }
        j_.end_array();
    }

    void combinations() {
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> numbers; // pair -> place in the game's list
        for (std::uint32_t k = 0;; ++k) {
            const std::uint32_t a = le16(source_.code(t_.combo_list + 4 * k, 2), 0);
            if (a == 0xFFFF) break;
            if (k >= t_.combo_count) unexpected("combinations");
            const std::uint32_t b = le16(source_.code(t_.combo_list + 4 * k + 2, 2), 0);
            numbers.emplace(std::minmax(a, b), k + 1);
        }
        struct Combo {
            std::uint32_t a, b, result;
            int rate;
            std::uint32_t minimum, maximum;
        };
        std::map<std::uint32_t, Combo> combos; // by number
        for (std::uint32_t g = 0; g < t_.combo_group_count; ++g) {
            const auto group = source_.code(t_.combo_groups + g * kGroupSize, kGroupSize);
            const std::uint32_t a = check_item(le16(group, 0), "combinations"), first = group[3];
            if (first + group[2] > t_.combo_count) unexpected("combinations");
            for (std::uint32_t k = first; k < first + group[2]; ++k) {
                const auto r = source_.code(t_.combos + k * kComboSize, kComboSize);
                const std::uint32_t b = check_item(le16(r, 0), "combinations"), result = check_item(le16(r, 2), "combinations");
                const auto number = numbers.find(std::minmax(a, b));
                if (number == numbers.end() || r[4] >= t_.combo_rate_count || r[5] >= t_.combo_quantity_count) unexpected("combinations");
                const std::uint32_t chances = le32(source_.code(t_.combo_quantities + 4u * r[5], 4), 0);
                combos[number->second] = {a, b, result, signed8(source_.code(t_.combo_rates + r[4], 1)[0]), source_.code(chances, 1)[0],
                                          source_.code(t_.combo_maximum + r[5], 1)[0]};
            }
        }
        j_.begin_array("combinations");
        for (const auto &[number, c] : combos) {
            j_.begin_object().value("number", number).value("a", c.a).value("b", c.b).value("result", c.result).value("rate", c.rate);
            if (c.maximum > 1) j_.value("min", c.minimum).value("max", c.maximum);
            j_.end_object();
        }
        j_.end_array();
    }

    struct Stock {
        std::uint32_t item, condition;
        bool flag; // the condition is a flag of its own rather than a step of the story
    };
    std::vector<Stock> stock(std::uint32_t address) const {
        std::vector<Stock> out;
        for (std::uint32_t at = address;; at += kStockSize) {
            if (le16(source_.code(at, 2), 0) == 0) return out;
            const auto r = source_.code(at, kStockSize);
            if (out.size() >= kMaxList) unexpected("shops");
            out.push_back({check_item(le16(r, 0), "shops"), le16(r, 2), r[4] != 0});
        }
    }

    // A shop whose stock grows: a stage per step of the story that its list names.
    void growing_shop(const char *id, std::uint32_t address) {
        const auto list = stock(address);
        std::set<std::uint32_t> steps;
        for (const auto &s : list)
            if (!s.flag) steps.insert(s.condition);
        j_.begin_object().value("id", id).begin_array("stock");
        for (const std::uint32_t step : steps) {
            j_.begin_array();
            for (const auto &s : list)
                if (!s.flag && s.condition <= step) j_.item(s.item);
            j_.end_array();
        }
        j_.end_array();
        if (std::any_of(list.begin(), list.end(), [](const Stock &s) { return s.flag; })) {
            j_.begin_array("special");
            for (const auto &s : list)
                if (s.flag) j_.item(s.item);
            j_.end_array();
        }
        j_.end_object();
    }

    void shops() {
        j_.begin_array("shops");
        growing_shop("village", t_.village_shop);
        growing_shop("guild", t_.guild_shop);
        growing_shop("elder_hall", t_.elder_shop);
        j_.begin_object().value("id", "merchant").begin_array("stock");
        for (const std::uint32_t address : t_.merchant) {
            j_.begin_array();
            for (const auto &s : stock(address)) j_.item(s.item);
            j_.end_array();
        }
        j_.end_array().end_object().end_array();
    }

    Json &j_;
    Source &source_;
    const ItemTables &t_;
    std::span<const std::uint8_t> records_;
    std::vector<bool> used_;
};

} // namespace

void write_items(Json &json, Source &source, const ItemTables &tables) { Writer(json, source, tables).write(); }

} // namespace mhf::mh4u::wiki
