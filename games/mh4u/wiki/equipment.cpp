#include "equipment.hpp"

#include "texture.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace mhf::mh4u::wiki {
namespace {

constexpr const char *kArchive = "core_common", *kMenu = "msg\\common\\Menu", *kCommon = "msg\\common\\Common";
constexpr const char *kArchiveFile = "/eng/data/core_common.arc",
                     *kIconTexture = "eng\\lyt\\common\\texture\\cmn_icon_GSM_NOMIP";
constexpr std::size_t kClassNames = 43; // msg\common\Common: the weapon classes' names, in the game's order

// The game numbers a piece of equipment by its type: 1 to 5 the armor, 6 a talisman, then the weapon classes.
constexpr std::uint8_t kFirstArmor = 1, kFirstWeapon = 7;

// The weapon classes in the game's order: the text tables' name ("LswordName", "LswordExp") and the class in the file.
struct WeaponClass {
    const char *text;
    int number;
    bool gun; // a 40-byte record, no sharpness
};
constexpr std::array<WeaponClass, kWeaponClasses> kClasses{{{"Lsword", 0, false},
                                                            {"Sword", 2, false},
                                                            {"Hammer", 4, false},
                                                            {"Lance", 6, false},
                                                            {"Light", 11, true},
                                                            {"Heavy", 12, true},
                                                            {"Lsword2", 1, false},
                                                            {"Axe", 8, false},
                                                            {"Lance2", 7, false},
                                                            {"Bow", 13, true},
                                                            {"Wsword", 3, false},
                                                            {"Hammer2", 5, false},
                                                            {"Rod", 10, false},
                                                            {"Gaxe", 9, false}}};
constexpr std::size_t kSwitchAxe = 7, kGunlance = 8, kBow = 9, kGlaive = 12, kChargeBlade = 13;

struct ArmorSlot {
    const char *text, *slot;
};
constexpr std::array<ArmorSlot, 5> kSlots{
    {{"Body", "chest"}, {"Arm", "arms"}, {"Waist", "waist"}, {"Leg", "legs"}, {"Head", "head"}}};
constexpr std::size_t kWeaponDescriptions = 6; // after the armor slots' and the talismans'

constexpr std::size_t kBladeSize = 24, kGunSize = 40, kArmorSize = 40, kRecipeSize = 24, kUpgradeSize = 24,
                      kGlaiveUpgradeSize = 12, kBarSize = 14, kSharpnessLevels = 6;
constexpr std::uint8_t kRelicWeapon = 0x80, kRelicArmor = 0xC0;
constexpr std::uint32_t kRarities = 10;
constexpr std::uint32_t kIconSize = 24, kIconsPerRow = 10, kIconsTop = 208; // the large icons of the texture

struct Kind {
    const char *type;
    std::size_t name; // msg\common\Menu
};
constexpr std::array<Kind, 5> kElements{
    {{"fire", 557}, {"water", 555}, {"thunder", 558}, {"dragon", 559}, {"ice", 556}}};
constexpr std::array<Kind, 4> kStatus{{{"poison", 544}, {"paralysis", 545}, {"sleep", 546}, {"blast", 550}}};

int signed8(std::uint8_t v) { return static_cast<std::int8_t>(v); }

using Materials = std::vector<std::pair<std::uint16_t, std::uint16_t>>; // item, quantity
using Recipes = std::map<std::pair<std::uint8_t, std::uint16_t>, std::vector<Materials>>; // by type and index

Materials read_materials(std::span<const std::uint8_t> record, std::size_t count) {
    Materials out;
    for (std::size_t i = 0; i < count; ++i) {
        const auto item = le16(record, 4 * i), quantity = le16(record, 4 * i + 2);
        if (item != 0 && quantity != 0) out.emplace_back(item, quantity);
    }
    return out;
}

void write_materials(Json &json, std::string_view key, const Materials &materials) {
    json.begin_array(key);
    for (const auto &[item, quantity] : materials)
        json.begin_object().value("item", int{item}).value("quantity", int{quantity}).end_object();
    json.end_array();
}

// The weapon's row in the upgrade tree.
struct Upgrade {
    Materials materials; // to make it from the weapon before
    std::vector<std::uint16_t> from, into;
};

class Equipment {
public:
    Equipment(Json &json, Source &source, const EquipmentTables &tables)
        : json_(json), source_(source), tables_(tables) {}

    void write() {
        read_recipes(tables_.armor_recipes);
        read_recipes(tables_.weapon_recipes);
        const auto sheet = weapon_icons();
        json_.begin_array("weapons");
        for (std::size_t c = 0; c < kClasses.size(); ++c) weapons(c, !sheet.empty());
        json_.end_array();
        json_.begin_array("rarityColors"); // by rarity - 1
        for (std::uint32_t r = 0; r < kRarities; ++r) {
            const auto colour = rarity_colour(r);
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%02x%02x%02x", unsigned{colour[0]}, unsigned{colour[1]},
                          unsigned{colour[2]});
            json_.item(std::string_view(hex));
        }
        json_.end_array();
        if (!sheet.empty()) {
            json_.begin_object("weaponIcons").value("size", kIconSize).value("columns", kRarities);
            json_.value("count", static_cast<unsigned>(kWeaponClasses * kRarities))
                .value("sheet", std::string_view(sheet));
            json_.end_object();
        }
        json_.begin_array("armor");
        for (std::size_t s = 0; s < kSlots.size(); ++s) armor(s);
        json_.end_array();
    }

private:
    [[nodiscard]] std::uint32_t pointer(std::uint32_t table, std::size_t index) const {
        return le32(source_.code(table + 4 * static_cast<std::uint32_t>(index), 4), 0);
    }
    [[nodiscard]] std::span<const std::uint8_t> record(std::uint32_t table, std::size_t index, std::size_t size) const {
        return source_.code(table + static_cast<std::uint32_t>(index * size), size);
    }
    [[nodiscard]] std::array<std::uint8_t, 3> rarity_colour(std::uint32_t rarity) const {
        const auto c = record(tables_.rarity_colours, rarity, 3);
        return {c[0], c[1], c[2]};
    }
    void text(std::string_view key, const std::string &table, std::size_t index) {
        json_.text(key, source_.string(kArchive, table, index));
    }

    // The names of a table, in the reference language.
    const std::vector<std::string> &names(const std::string &table) {
        static const std::vector<std::string> none;
        const auto &all = source_.text(kArchive, "msg\\" + table + "Name");
        const auto it = all.find(source_.languages().front().code);
        return it == all.end() ? none : it->second;
    }
    // The records nobody can have: the first of a table ("None"), and those whose name is "dummy", with a number or
    // not.
    static bool dummy(const std::vector<std::string> &names, std::size_t index) {
        constexpr std::string_view kDummy = "dummy";
        if (index == 0 || index >= names.size() || names[index].empty()) return true;
        const auto &name = names[index];
        return name.size() >= kDummy.size() &&
               std::equal(kDummy.begin(), kDummy.end(), name.begin(), [](char a, char b) {
                   return a == (b >= 'A' && b <= 'Z' ? static_cast<char>(b - 'A' + 'a') : b);
               });
    }
    void name_and_description(const std::string &table, std::size_t description_table, std::size_t index) {
        text("name", "msg\\" + table + "Name", index);
        const auto descriptions = pointer(tables_.descriptions, description_table);
        text("description", "msg\\" + table + "Exp", le16(record(descriptions, index, 2), 0));
    }

    void read_recipes(std::uint32_t table) {
        for (std::size_t i = 0;; ++i) { // Source::code throws at the end of the executable
            const auto r = record(table, i, kRecipeSize);
            if (r[0] == 0xFF) return;
            recipes_[{r[0], le16(r, 2)}].push_back(read_materials(r.subspan(4), 4));
        }
    }
    void write_recipes(std::size_t type, std::size_t index) {
        const auto it = recipes_.find({static_cast<std::uint8_t>(type), static_cast<std::uint16_t>(index)});
        if (it == recipes_.end()) return;
        json_.begin_array("create");
        for (const auto &materials : it->second) write_materials(json_, {}, materials);
        json_.end_array();
    }

    // A class's upgrade tree, between the weapons in `kept`.
    std::map<std::uint16_t, Upgrade> upgrades(std::size_t c, const std::set<std::uint16_t> &kept) const {
        const bool glaive = c == kGlaive;
        const auto table = glaive ? tables_.glaive_upgrades : pointer(tables_.upgrades, c);
        const std::size_t count = glaive ? tables_.glaive_upgrade_count : tables_.upgrade_counts[c];
        const std::size_t size = glaive ? kGlaiveUpgradeSize : kUpgradeSize, materials = glaive ? 2 : 4,
                          next = glaive ? 1 : 4;
        std::map<std::uint16_t, Upgrade> out;
        for (std::size_t i = 0; i < count; ++i) {
            const auto index = static_cast<std::uint16_t>(i);
            if (!kept.contains(index)) continue;
            const auto r = record(table, i, size);
            out[index].materials = read_materials(r, materials);
            for (std::size_t n = 0; n < next; ++n) {
                const auto to = le16(r, 4 * materials + 2 * n);
                if (!kept.contains(to)) continue;
                out[index].into.push_back(to);
                out[to].from.push_back(index);
            }
        }
        return out;
    }

    void weapons(std::size_t c, bool icons) {
        const auto &cls = kClasses[c];
        const auto &all = names(cls.text);
        const auto table = pointer(cls.gun ? tables_.guns : tables_.blades, c);
        const std::size_t size = cls.gun ? kGunSize : kBladeSize;
        std::set<std::uint16_t> kept;
        for (std::size_t i = 1; i < all.size(); ++i) {
            // A relic's record only stands for it: its values are drawn for each one that is found.
            const bool relic = (record(table, i, size)[cls.gun ? 0x1C : 0x16] & kRelicWeapon) != 0;
            if (!relic && !dummy(all, i)) kept.insert(static_cast<std::uint16_t>(i));
        }
        const auto tree = upgrades(c, kept);
        const auto class_name = source_.string(kArchive, kCommon, kClassNames + c);
        const auto multiplier = le32(record(tables_.attack_multipliers, record(tables_.attack_classes, c, 1)[0], 4), 0);
        // An id is an index in the class's own tables: the file's is unique among all classes.
        const auto id = [&](std::uint16_t index) { return cls.number * 1000 + index; };
        for (const auto i : kept) {
            const auto r = record(table, i, size);
            const unsigned rarity = r[cls.gun ? 0x04 : 0x13]; // from 0
            const int raw = static_cast<std::int16_t>(le16(r, cls.gun ? 0x0C : 0x08));
            json_.begin_object().value("uid", "w" + std::to_string(cls.number) + "-" + std::to_string(i));
            json_.value("id", id(i)).value("kind", cls.gun ? "gun" : "blade").value("class", cls.number);
            json_.text("className", class_name);
            name_and_description(cls.text, kWeaponDescriptions + c, i);
            json_.value("rarity", rarity + 1).value("price", le32(r, cls.gun ? 0x08 : 0x04));
            if (icons && rarity < kRarities)
                json_.value("iconSprite", static_cast<unsigned>(cls.number) * kRarities + rarity);
            json_.value("rawAttack", raw).value("attack", static_cast<long long>(raw) * multiplier / 100);
            json_.value("defense", int{r[cls.gun ? 0x0E : 0x0A]});
            json_.value("affinity", signed8(r[cls.gun ? 0x11 : 0x0B])).value("slots", int{r[0x10]});
            if (cls.gun && c != kBow) { // a bowgun's element is its ammunition's
                json_.null("element").null("status");
            } else {
                element("element", r.subspan(cls.gun ? 0x12 : 0x0C, 2), kElements);
                element("status", r.subspan(cls.gun ? 0x14 : 0x0E, 2), kStatus);
            }
            if (!cls.gun) {
                sharpness(r[2], r[3]);
                extra(c, r[0x11]);
            }
            if (const auto it = tree.find(i); it != tree.end()) {
                const auto &u = it->second;
                json_.begin_array("upgradeFrom");
                for (const auto from : u.from) json_.item(id(from));
                json_.end_array().begin_array("upgradeInto");
                for (const auto into : u.into) json_.item(id(into));
                json_.end_array();
                if (!u.from.empty()) write_materials(json_, "upgradeMaterials", u.materials);
            }
            write_recipes(kFirstWeapon + c, i);
            json_.end_object();
        }
    }

    // A type (from 1) and a value in tens, negative when the weapon needs the Awaken skill for it.
    template <std::size_t N>
    void element(std::string_view key, std::span<const std::uint8_t> r, const std::array<Kind, N> &kinds) {
        const int value = signed8(r[1]);
        if (r[0] == 0 || r[0] > N || value == 0) {
            json_.null(key);
            return;
        }
        const auto &kind = kinds[r[0] - 1u];
        json_.begin_object(key).value("type", kind.type).value("value", 10 * (value < 0 ? -value : value));
        if (value < 0) json_.value("awaken", true);
        text("name", kMenu, kind.name);
        json_.end_object();
    }

    // The bar's colours, each colour's length in hits, cut at the weapon's maximum (150 + 50 per level) and with
    // Sharpness +1 (one level more, up to the last).
    void sharpness(std::uint8_t bar, std::uint8_t level) {
        const auto r = record(tables_.sharpness_bars, bar, kBarSize);
        const auto most = [](std::size_t l) { return 150 + 50 * static_cast<int>(l); };
        const auto cut = [&](std::string_view key, int limit) {
            json_.begin_array(key);
            int start = 0;
            for (std::size_t k = 0; k < kBarSize / 2; ++k) {
                const int end = std::min<int>(static_cast<std::int16_t>(le16(r, 2 * k)), limit);
                json_.item(std::max(0, end - start));
                start = std::max(start, end);
            }
            json_.end_array();
        };
        json_.begin_object("sharpness").value("max", most(level));
        cut("bar", most(level));
        cut("barPlus1", most(level < kSharpnessLevels ? level + std::size_t{1} : level));
        json_.end_object();
    }

    // What only some classes have: a gunlance's shelling, a switch axe's or a charge blade's phial.
    void extra(std::size_t c, std::uint8_t v) {
        if (c == kGunlance && v < 15) {
            json_.begin_object("shelling");
            text("type", kMenu, pointer(tables_.shelling_types, v % 3u));
            json_.value("level", v / 3 + 1).end_object();
        } else if (c == kSwitchAxe && v < 6) {
            text("phial", kMenu, le16(record(tables_.switch_axe_phials, v, 2), 0));
        } else if (c == kChargeBlade && v < 2) {
            text("phial", kMenu, le16(record(tables_.charge_blade_phials, v, 2), 0));
        }
    }

    // Each class's icon in each rarity's colour, as the game draws them: a row per class (as the file numbers them), a
    // column per rarity. A data: URL, empty when the icons cannot be read (the wiki goes on without them).
    std::string weapon_icons() {
        if (!source_.input().encode_png) return {};
        const auto texture = decode_texture(source_.resource(kArchiveFile, kIconTexture, kTypeTexture));
        if (!texture) return {};
        constexpr std::uint32_t kWidth = kRarities * kIconSize;
        std::vector<std::uint32_t> rgba(std::size_t{kWidth} * kWeaponClasses * kIconSize);
        for (std::size_t c = 0; c < kClasses.size(); ++c) {
            const std::uint32_t icon = record(tables_.icons, c, 1)[0];
            const auto x = icon % kIconsPerRow * kIconSize, y = kIconsTop + icon / kIconsPerRow * kIconSize;
            if (y + kIconSize > texture->height || x + kIconSize > texture->width) return {};
            const auto square = crop(*texture, x, y, kIconSize, kIconSize);
            const auto top = static_cast<std::size_t>(kClasses[c].number) * kIconSize;
            for (std::uint32_t r = 0; r < kRarities; ++r) {
                const auto colour = rarity_colour(r);
                for (std::size_t p = 0; p < square.rgba.size(); ++p)
                    rgba[(top + p / kIconSize) * kWidth + r * kIconSize + p % kIconSize] = tint(square.rgba[p], colour);
            }
        }
        const auto png =
            source_.input().encode_png(kWidth, static_cast<std::uint32_t>(kWeaponClasses) * kIconSize, rgba);
        return png.empty() ? std::string{} : "data:image/png;base64," + base64(png);
    }

    void armor(std::size_t s) {
        const auto &slot = kSlots[s];
        const auto &all = names(slot.text);
        const auto table = pointer(tables_.armor, s);
        for (std::size_t i = 1; i < all.size(); ++i) {
            const auto r = record(table, i, kArmorSize);
            if ((r[6] & kRelicArmor) != 0 || dummy(all, i)) continue;
            json_.begin_object().value("uid", std::string(slot.slot) + "-" + std::to_string(i));
            json_.value("id", static_cast<unsigned>(i)).value("slot", slot.slot);
            name_and_description(slot.text, s, i);
            json_.value("male", (r[4] & 1) != 0).value("female", (r[4] & 2) != 0);
            json_.value("blademaster", (r[4] & 4) != 0).value("gunner", (r[4] & 8) != 0);
            json_.value("rarity", r[5] + 1)
                .value("defense", int{r[7]})
                .value("price", le32(r, 8))
                .value("slots", int{r[0x11]});
            json_.begin_object("resistances");
            for (std::size_t e = 0; e < kElements.size(); ++e) json_.value(kElements[e].type, signed8(r[0x0C + e]));
            json_.end_object().begin_array("skills");
            for (std::size_t k = 0; k < 5; ++k) {
                const auto tree = r[0x1E + 2 * k];
                if (tree == 0) continue;
                json_.begin_object().value("tree", int{tree}).value("points", signed8(r[0x1F + 2 * k])).end_object();
            }
            json_.end_array();
            write_recipes(kFirstArmor + s, i);
            json_.end_object();
        }
    }

    Json &json_;
    Source &source_;
    const EquipmentTables &tables_;
    Recipes recipes_;
};

} // namespace

void write_equipment(Json &json, Source &source, const EquipmentTables &tables) {
    Equipment(json, source, tables).write();
}

} // namespace mhf::mh4u::wiki
