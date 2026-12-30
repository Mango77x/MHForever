#include "icons.hpp"
#include "wiki.hpp"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <stdexcept>

namespace mhf::mh3u::wiki {
namespace {

// European cartridge. Each directory is indexed in the game's order (including the unused bowgun class).
constexpr std::uint32_t kWeapons = 0xBA353C, kMultipliers = 0xBA2BF8, kUpgrades = 0xC06BB4,
                        kForgeWeapons = 0xC06B64, kArmor = 0xBC0038, kForgeArmor = 0xC06B4C;
constexpr auto kCommon = "/arc/ID/ID_com";
constexpr auto kMenu = "GUI\\font\\Menu";

// Counts include index zero. The message files can have extra strings past the last equipment record.
struct Weapon {
    unsigned index, number, count;
    const char *table;
    bool ranged;
};
constexpr Weapon kClasses[] = {
    {0, 0, 136, "Lsword", false},  {1, 2, 141, "Sword", false}, {2, 4, 135, "Hammer", false},
    {3, 6, 146, "Lance", false},   {4, 12, 92, "Hbg", true},    {6, 11, 97, "Lbg", true},
    {7, 1, 115, "Lsword2", false}, {8, 8, 114, "Axe", false},   {9, 7, 115, "Gunlance", false},
    {10, 13, 116, "Bow", true},    {11, 3, 126, "WSword", false}, {12, 5, 102, "Pipe", false}};
struct Armor {
    const char *table, *slot;
    unsigned count;
};
constexpr Armor kSlots[] = {{"Body", "chest", 382}, {"Arm", "arms", 363}, {"Waist", "waist", 371},
                            {"Leg", "legs", 377}, {"Helm", "head", 380}};

using Row = std::span<const std::uint8_t>;
int signed8(std::uint8_t v) { return static_cast<std::int8_t>(v); }

std::uint32_t entry(Source &source, std::uint32_t directory, unsigned index) {
    return le32(source.code(directory + 4 * index, 4), 0);
}

// The European message lookup (0x133A9C) redirects selected weapon names and descriptions.
// This does not renumber the smithy's records or their links.
unsigned message_index(unsigned file, unsigned i) {
    struct Redirect {
        unsigned file, first, last, target;
    };
    constexpr Redirect redirects[] = {{8, 133, 135, 136}, {9, 140, 140, 141}, {10, 134, 134, 135},
                                      {11, 144, 145, 146}, {15, 110, 112, 115}, {16, 112, 113, 114},
                                      {17, 109, 109, 115}, {17, 111, 111, 116}, {17, 113, 114, 117},
                                      {19, 125, 125, 126}, {20, 100, 101, 102}};
    for (const auto &r : redirects)
        if (file == r.file && i >= r.first && i <= r.last) return r.target + i - r.first;
    return i;
}

struct Labels {
    Source &source;
    std::string archive, name;
    unsigned weapon_file;
    std::vector<unsigned> indices;

    Labels(Source &s, unsigned file, const char *table, unsigned count, bool armor = false)
        : source(s), archive(std::string("/arc/ID/msg/ID_equipmsg_") + (file < 10 ? "0" : "") + std::to_string(file)),
          name(std::string("GUI\\font\\") + table), weapon_file(armor ? 0 : file) {
        const auto &text = s.text(archive, name);
        const auto it = text.find(s.languages().front().code);
        if (it == text.end()) return;
        for (unsigned i = 1; i < count; ++i) {
            const auto index = message_index(weapon_file, i);
            if (index >= it->second.size()) continue;
            const auto &label = it->second[index];
            if (!label.empty() && label != "DUMMY") indices.push_back(i);
        }
    }

    void write(Json &json, unsigned i) const {
        i = message_index(weapon_file, i);
        json.text("name", source.string(archive, name, i));
        json.text("description", source.string(archive, name + "_Exp", i));
    }
};

void materials(Json &json, std::string_view key, Row row) {
    json.begin_array(key);
    for (unsigned n = 0; n < 16; n += 4) {
        const auto item = le16(row, n), quantity = le16(row, n + 2);
        if (item && quantity) json.begin_object().value("item", item).value("quantity", quantity).end_object();
    }
    json.end_array();
}

struct Recipes {
    std::map<unsigned, std::vector<Row>> by_id;

    Recipes(Source &source, std::uint32_t address, unsigned count) {
        // A sparse list, not in equipment order. Zero unlock keys also occur on dummy one-ore recipes.
        for (unsigned i = 0; i <= count; ++i) {
            const auto row = source.code(address, 24);
            const auto id = le16(row, 2);
            if (id == 0xFFFF) return;
            if (id && id < count && le16(row, 20) && le16(row, 4)) by_id[id].push_back(row.subspan(4));
            address += 24;
        }
        throw std::runtime_error("unterminated 3 Ultimate equipment recipe list");
    }

    void write(Json &json, unsigned i) const {
        const auto it = by_id.find(i);
        if (it == by_id.end()) return;
        json.begin_array("create");
        for (const auto row : it->second) materials(json, {}, row);
        json.end_array();
    }
};

struct Effect {
    const char *type;
    unsigned label;
};
constexpr Effect kElements[] = {{"fire", 401}, {"water", 402}, {"thunder", 403}, {"dragon", 405}, {"ice", 404}};
constexpr Effect kStatus[] = {{"poison", 515}, {"paralysis", 516}, {"sleep", 517}, {"blast", 519}};

void effect(Json &json, Source &source, const char *key, Row pair, std::span<const Effect> kinds) {
    const auto type = pair[0];
    const int value = signed8(pair[1]);
    if (!type || type > kinds.size() || !value) return;
    const auto &kind = kinds[type - 1];
    json.begin_object(key).value("type", kind.type).value("value", 10 * std::abs(value));
    if (value < 0) json.value("awaken", true);
    json.text("name", source.string(kCommon, kMenu, kind.label)).end_object();
}

// Seven cumulative colour boundaries, capped at the blade's level or one level above it.
void sharpness(Json &json, Source &source, unsigned pattern, unsigned level) {
    if (pattern > 90 || level > 6) throw std::runtime_error("invalid 3 Ultimate sharpness");
    const auto row = source.code(0xBA3C50 + pattern * 28, 28);
    const auto bar = [&](const char *key, unsigned limit) {
        json.begin_array(key);
        unsigned start = 0;
        for (unsigned i = 0; i < 7; ++i) {
            const auto end = std::clamp<unsigned>(le32(row, 4 * i), start, limit);
            json.item(end - start);
            start = end;
        }
        json.end_array();
    };
    const unsigned maximum = 150 + 50 * level;
    json.begin_object("sharpness").value("max", maximum);
    bar("bar", maximum);
    bar("barPlus1", std::min(maximum + 50, 450u));
    json.end_object();
}

// Each class's icon in each rarity's colour: a row per class number, a column per rarity.
constexpr unsigned kRarities = 10, kClassNumbers = 14, kClassIcons = 0xB91555; // u8 per class index: its icon

bool weapon_icons(Json &json, Source &source) {
    const auto texture = icon_texture(source, "/arc/ID/ID_lb_eng.arc", "GUI\\Texture\\common\\td_icon_ID");
    if (!texture) return false;
    const auto colours = rarity_colours(source);
    Sheet sheet{kIconSize, kRarities, std::vector<Image>(kClassNumbers * kRarities, Image{kIconSize, kIconSize, std::vector<std::uint32_t>(kIconSize * kIconSize)})};
    for (const auto &c : kClasses)
        for (unsigned r = 0; r < kRarities; ++r) {
            auto image = icon(*texture, source.code(kClassIcons + c.index, 1)[0], colours[r]);
            if (!image) return false;
            sheet.squares[c.number * kRarities + r] = std::move(*image);
        }
    const auto url = sheet.url(source);
    if (url.empty()) return false;
    json.begin_array("rarityColors");
    for (const auto &c : colours) {
        static constexpr char kHex[] = "0123456789abcdef";
        std::string text = "#";
        for (const auto v : c) text += kHex[v >> 4], text += kHex[v & 15];
        json.item(std::string_view(text));
    }
    json.end_array().begin_object("weaponIcons").value("size", sheet.size).value("columns", sheet.columns);
    json.value("count", kClassNumbers * kRarities).value("sheet", std::string_view(url)).end_object();
    return true;
}

void weapons(Json &json, Source &source, const Weapon &c, bool icons) {
    const Labels labels(source, 8 + c.index, c.table, c.count);
    if (labels.indices.empty()) return;
    const Recipes recipes(source, entry(source, kForgeWeapons, c.index), c.count);
    const auto size = c.ranged ? 100u : 28u;
    const auto stats = source.code(entry(source, kWeapons, c.index), size * c.count);
    const auto tree = source.code(entry(source, kUpgrades, c.index), 28 * c.count);
    const auto multiplier = entry(source, kMultipliers, c.index);
    const auto class_name = source.string(kCommon, kMenu, 236 + c.index);
    const auto id = [&](unsigned i) { return c.number * 1000 + i; };
    struct Links {
        std::vector<unsigned> from, into;
    };
    std::vector<Links> links(c.count);
    for (const auto i : labels.indices) {
        // Materials belong to the destination. A bowgun can have five successors.
        for (unsigned j = 16; j < 26; j += 2) {
            const auto to = le16(tree, 28 * i + j);
            if (!std::binary_search(labels.indices.begin(), labels.indices.end(), to)) continue;
            links[i].into.push_back(id(to));
            links[to].from.push_back(id(i));
        }
    }
    for (const auto i : labels.indices) {
        const auto r = stats.subspan(size * i, size);
        json.begin_object().value("uid", "w" + std::to_string(c.number) + "-" + std::to_string(i));
        json.value("id", id(i)).value("kind", c.ranged ? "gun" : "blade").value("class", c.number);
        json.text("className", class_name);
        labels.write(json, i);
        const auto raw = le16(r, c.ranged ? 4 : 10);
        json.value("rarity", r[2] + 1).value("price", le32(r, c.ranged ? 12 : 4));
        json.value("rawAttack", raw).value("attack", static_cast<long long>(raw) * multiplier / 100);
        json.value("defense", r[c.ranged ? 6 : 12]).value("affinity", signed8(r[c.ranged ? 18 : 13]));
        json.value("slots", r[c.ranged ? 17 : 20]);
        if (icons && r[2] < kRarities) json.value("iconSprite", c.number * kRarities + r[2]);
        if (!c.ranged) {
            sharpness(json, source, r[8], r[9]);
            effect(json, source, "element", r.subspan(14), kElements);
            effect(json, source, "status", r.subspan(18), kStatus);
            if (c.index == 9) {
                json.begin_object("shelling").text("type", source.string(kCommon, kMenu, 446 + r[3] % 3));
                json.value("level", 1 + r[3] / 3).end_object();
            }
            if (c.index == 8) {
                constexpr unsigned phials[] = {503, 229, 516, 405, 509, 515};
                if (r[3] < std::size(phials)) json.text("phial", source.string(kCommon, kMenu, phials[r[3]]));
            }
        } else if (c.index == 10) {
            // Bows share one pair for element and slime; bit 13 singles out the slime bows.
            if (r[49] & 0x20) effect(json, source, "status", r.subspan(20), kStatus);
            else effect(json, source, "element", r.subspan(20), kElements);
        }
        json.begin_array("upgradeFrom");
        for (auto from : links[i].from) json.item(from);
        json.end_array().begin_array("upgradeInto");
        for (auto into : links[i].into) json.item(into);
        json.end_array();
        if (!links[i].from.empty()) materials(json, "upgradeMaterials", tree.subspan(28 * i));
        recipes.write(json, i);
        json.end_object();
    }
}

void armor(Json &json, Source &source, unsigned s) {
    const auto &slot = kSlots[s];
    const Labels labels(source, 8, slot.table, slot.count, true);
    if (labels.indices.empty()) return;
    const Recipes recipes(source, entry(source, kForgeArmor, s), slot.count);
    const auto stats = source.code(entry(source, kArmor, s), 24 * slot.count);
    for (const auto i : labels.indices) {
        const auto r = stats.subspan(24 * i, 24);
        json.begin_object().value("uid", std::string(slot.slot) + "-" + std::to_string(i));
        json.value("id", i).value("slot", slot.slot);
        labels.write(json, i);
        json.value("male", (r[6] & 1) != 0).value("female", (r[6] & 2) != 0);
        json.value("blademaster", (r[6] & 4) != 0).value("gunner", (r[6] & 8) != 0);
        json.value("rarity", r[7] + 1).value("defense", r[0]).value("slots", r[13]);
        json.begin_object("resistances");
        constexpr const char *resists[] = {"fire", "water", "thunder", "ice", "dragon"};
        for (unsigned e = 0; e < std::size(resists); ++e) json.value(resists[e], signed8(r[8 + e]));
        json.end_object().begin_array("skills");
        for (unsigned n = 14; n < 24; n += 2) {
            if (r[n]) json.begin_object().value("tree", r[n]).value("points", signed8(r[n + 1])).end_object();
        }
        json.end_array();
        recipes.write(json, i);
        json.end_object();
    }
}

} // namespace

void write_equipment(Json &json, Source &source) {
    const bool icons = weapon_icons(json, source);
    json.begin_array("weapons");
    for (const auto &c : kClasses) weapons(json, source, c, icons);
    json.end_array().begin_array("armor");
    for (unsigned i = 0; i < std::size(kSlots); ++i) armor(json, source, i);
    json.end_array();
}

} // namespace mhf::mh3u::wiki
