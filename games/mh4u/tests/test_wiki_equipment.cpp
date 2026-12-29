// Tests the 4 Ultimate wiki's equipment with synthetic tables laid out as the game's (no game data).

#include "equipment.hpp"

#include "check.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace mhf::mh4u::wiki;

namespace {

void put16(Bytes &v, std::size_t o, std::uint32_t x) {
    v.at(o) = static_cast<std::uint8_t>(x);
    v.at(o + 1) = static_cast<std::uint8_t>(x >> 8);
}
void put32(Bytes &v, std::size_t o, std::uint32_t x) {
    put16(v, o, x & 0xFFFF);
    put16(v, o + 2, x >> 16);
}
void put(Bytes &v, std::size_t o, std::initializer_list<int> bytes) {
    for (const int b : bytes) v.at(o++) = static_cast<std::uint8_t>(b);
}

// A text resource with one message per text (ASCII).
Bytes make_text(const std::vector<std::string> &texts) {
    const std::size_t n = texts.size(), messages = 36, commands = messages + n * 8, table = commands + n * 32;
    std::size_t at = table + n * 12;
    Bytes out(at);
    put(out, 0, {'l', 'm', 'd', 0, 1});
    put32(out, 8, static_cast<std::uint32_t>(n));
    put32(out, 12, static_cast<std::uint32_t>(2 * n));
    put32(out, 16, static_cast<std::uint32_t>(n));
    put32(out, 20, static_cast<std::uint32_t>(messages));
    put32(out, 24, static_cast<std::uint32_t>(commands));
    put32(out, 28, static_cast<std::uint32_t>(table));
    for (std::size_t i = 0; i < n; ++i) {
        put32(out, messages + 8 * i + 4, static_cast<std::uint32_t>(2 * i));
        put32(out, commands + 32 * i, 1); // append text i, then the end
        put32(out, commands + 32 * i + 4, static_cast<std::uint32_t>(i));
        put32(out, commands + 32 * i + 16, 22);
        put32(out, table + 12 * i, static_cast<std::uint32_t>(at));
        put32(out, table + 12 * i + 4, static_cast<std::uint32_t>(texts[i].size()));
        for (const char c : texts[i]) {
            out.push_back(static_cast<std::uint8_t>(c));
            out.push_back(0);
        }
        at += 2 * texts[i].size();
    }
    return out;
}

struct Resource {
    std::string name;
    std::uint32_t type;
    Bytes bytes;
};

Bytes make_archive(const std::vector<Resource> &resources) {
    Bytes out(12 + resources.size() * 80);
    put(out, 0, {'A', 'R', 'C', 0, 0x13, 0});
    put16(out, 6, static_cast<std::uint32_t>(resources.size()));
    for (std::size_t i = 0; i < resources.size(); ++i) {
        const auto &r = resources[i];
        const std::size_t entry = 12 + 80 * i;
        for (std::size_t c = 0; c < r.name.size(); ++c) out[entry + c] = static_cast<std::uint8_t>(r.name[c]);
        put32(out, entry + 64, r.type);
        put32(out, entry + 68, static_cast<std::uint32_t>(r.bytes.size()));
        put32(out, entry + 72, static_cast<std::uint32_t>(r.bytes.size()));
        put32(out, entry + 76, static_cast<std::uint32_t>(out.size()));
        out.insert(out.end(), r.bytes.begin(), r.bytes.end());
    }
    return out;
}

std::vector<std::string> numbered(const std::string &prefix, std::size_t count) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < count; ++i) out.push_back(prefix + std::to_string(i));
    return out;
}

// A white texture, of 240 by 240 RGBA8 pixels: the icons 0 to 9 are inside it, the others are not.
Bytes make_texture() {
    Bytes out(20 + 240 * 240 * 4, 0xFF);
    put32(out, 0, 0x00584554); // "TEX\0"
    put32(out, 4, 0);
    put32(out, 8, 1u | 240u << 6 | 240u << 19);
    put32(out, 12, 1u | 3u << 8);
    put32(out, 16, 0);
    return out;
}

Bytes make_common(bool icons) {
    const auto text = [](const std::string &table, const std::vector<std::string> &texts) {
        return Resource{"eng\\msg\\" + table + "_eng", kTypeText, make_text(texts)};
    };
    std::vector<Resource> all = {
        text("LswordName", {"None", "Edge", "Edge+", "dummy3", "Relic", "DUMMY", "Lone"}),
        text("LswordExp", {"No text", "About Edge+", "About Edge"}),
        text("RodName", {"None", "Staff", "Staff+"}),
        text("RodExp", {"r0", "r1", "r2"}),
        text("Lance2Name", {"None", "Boom"}),
        text("Lance2Exp", {"g0", "g1"}),
        text("LightName", {"None", "Pop"}),
        text("LightExp", {"l0", "l1"}),
        text("BowName", {"None", "String"}),
        text("BowExp", {"b0", "b1"}),
        text("HeadName", {"None", "Hat", "Relic Hat", "Old Relic Hat", "Dummy"}),
        text("HeadExp", {"h0", "h1"}),
        text("common\\Menu", numbered("menu", 600)),
        text("common\\Common", numbered("common", 60)),
    };
    if (icons) all.push_back({"eng\\lyt\\common\\texture\\cmn_icon_GSM_NOMIP", kTypeTexture, make_texture()});
    return make_archive(all);
}

// Offsets in the executable; an address is kCodeBase more.
constexpr std::uint32_t kDescriptions = 0x100, kBlades = 0x180, kGuns = 0x1C0, kArmor = 0x200, kClassesAt = 0x220,
                        kMultipliers = 0x240, kBars = 0x280, kArmorRecipes = 0x300, kWeaponRecipes = 0x380,
                        kUpgrades = 0x400, kGlaives = 0x440, kShelling = 0x480, kAxePhials = 0x490,
                        kBladePhials = 0x4A0, kColours = 0x4B0, kIcons = 0x4E0, kGreatSwords = 0x500, kRods = 0x600,
                        kGunlances = 0x680, kLights = 0x700, kBows = 0x780, kHeads = 0x800, kTree = 0x900,
                        kIndices = 0xA00, kCodeSize = 0xB00;

EquipmentTables make_tables() {
    const auto at = [](std::uint32_t offset) { return kCodeBase + offset; };
    return {.descriptions = at(kDescriptions),
            .blades = at(kBlades),
            .guns = at(kGuns),
            .armor = at(kArmor),
            .attack_classes = at(kClassesAt),
            .attack_multipliers = at(kMultipliers),
            .sharpness_bars = at(kBars),
            .armor_recipes = at(kArmorRecipes),
            .weapon_recipes = at(kWeaponRecipes),
            .upgrades = at(kUpgrades),
            .upgrade_counts = {4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
            .glaive_upgrades = at(kGlaives),
            .glaive_upgrade_count = 2,
            .shelling_types = at(kShelling),
            .switch_axe_phials = at(kAxePhials),
            .charge_blade_phials = at(kBladePhials),
            .rarity_colours = at(kColours),
            .icons = at(kIcons)};
}

// The classes used, by their place in the game's order.
constexpr std::uint32_t kGreatSword = 0, kLight = 4, kGunlance = 8, kBow = 9, kRod = 12, kHead = 4;

void put_recipe(Bytes &code, std::size_t o, int type, int index, std::initializer_list<std::pair<int, int>> materials) {
    put(code, o, {type, 0});
    put16(code, o + 2, static_cast<std::uint32_t>(index));
    std::size_t at = o + 4;
    for (const auto &[item, quantity] : materials) {
        put16(code, at, static_cast<std::uint32_t>(item));
        put16(code, at + 2, static_cast<std::uint32_t>(quantity));
        at += 4;
    }
}

Bytes make_code() {
    Bytes code(kCodeSize);
    const auto point = [&](std::uint32_t table, std::uint32_t index, std::uint32_t to) {
        put32(code, table + 4 * index, kCodeBase + to);
    };
    for (std::uint32_t i = 0; i < 20; ++i) point(kDescriptions, i, kIndices); // index n has text n
    point(kDescriptions, 6 + kGreatSword, kIndices + 0x40);
    for (std::uint32_t i = 0; i < 8; ++i) put16(code, kIndices + 2 * i, i < 2 ? i : 0);
    put16(code, kIndices + 0x42, 2); // the first sword's text is the last one
    put16(code, kIndices + 0x44, 1);
    point(kBlades, kGreatSword, kGreatSwords);
    point(kBlades, kGunlance, kGunlances);
    point(kBlades, kRod, kRods);
    point(kGuns, kLight, kLights);
    point(kGuns, kBow, kBows);
    point(kArmor, kHead, kHeads);
    put(code, kClassesAt + kGreatSword, {1});
    put32(code, kMultipliers, 100);
    put32(code, kMultipliers + 4, 250);
    for (std::uint32_t k = 0; k < 7; ++k)
        put16(code, kBars + 14 + 2 * k, std::array{40u, 90u, 150u, 230u, 300u, 400u, 450u}[k]);
    put(code, kColours, {0xFF, 0x80, 0x00, 0x01, 0x02, 0x03});

    // Great swords: price, raw attack, defense, affinity, element (type, value), status, slots, extra, rarity - 1,
    // flags.
    const auto blade = [&](std::uint32_t table, std::uint32_t index, std::uint32_t price, std::uint32_t attack,
                           std::initializer_list<int> rest, int rarity, int flags) {
        const std::size_t o = table + 24 * index;
        put(code, o, {0, 0, 1, 1}); // bar 1, level 1
        put32(code, o + 4, price);
        put16(code, o + 8, attack);
        put(code, o + 0x0A, rest);
        put(code, o + 0x13, {rarity});
        put(code, o + 0x16, {flags});
    };
    blade(kGreatSwords, 1, 500, 61, {3, -10, 1, 25, 2, -12, 2}, 0, 0x01);
    blade(kGreatSwords, 2, 70000, 100, {}, 1, 0x21);
    blade(kGreatSwords, 3, 1, 1, {}, 0, 0x01);
    blade(kGreatSwords, 4, 1, 200, {}, 9, 0x81);
    blade(kGreatSwords, 5, 1, 1, {}, 0, 0x01);
    blade(kGreatSwords, 6, 9, 90, {}, 0, 0x01);
    put(code, kGreatSwords + 24 * 6 + 3, {6}); // the last sharpness level
    blade(kGunlances, 1, 1, 10, {0, 0, 0, 0, 0, 0, 0, 7}, 0, 0x01);
    blade(kRods, 1, 1, 10, {}, 0, 0x01);
    blade(kRods, 2, 1, 10, {}, 0, 0x01);

    // A light bowgun and a bow: rarity - 1, price, raw attack, defense, slots, affinity, element, status.
    for (const std::uint32_t o : {kLights + 40, kBows + 40}) {
        put(code, o + 4, {2});
        put32(code, o + 8, 1234);
        put16(code, o + 0x0C, 80);
        put(code, o + 0x0E, {5, 0, 3, 15, 5, -20, 4, 30});
    }

    // The upgrade tree: sword 1 becomes 2, the dummy 3 and the relic 4; the glaive 1 becomes 2.
    point(kUpgrades, kGreatSword, kTree);
    for (std::uint32_t k = 0; k < 3; ++k) put16(code, kTree + 24 + 16 + 2 * k, 2 + k);
    put16(code, kTree + 48, 11);
    put16(code, kTree + 50, 3);
    put16(code, kTree + 54, 9); // a quantity without an item
    put16(code, kTree + 56, 12);
    put16(code, kTree + 58, 1);
    put16(code, kGlaives + 12 + 8, 2);

    put_recipe(code, kWeaponRecipes, 7, 1, {{20, 3}, {21, 4}});
    put_recipe(code, kWeaponRecipes + 24, 7, 1, {{22, 5}});
    put(code, kWeaponRecipes + 48, {0xFF});
    put_recipe(code, kArmorRecipes, 5, 1, {{30, 1}});
    put(code, kArmorRecipes + 24, {0xFF});

    // Heads: a female gunner's, then the two kinds of relics, then a dummy.
    put(code, kHeads + 40 + 4, {0x0A, 4, 0, 33});
    put32(code, kHeads + 40 + 8, 4321);
    put(code, kHeads + 40 + 0x0C, {1, -2, 3, -4, 5, 2});
    put(code, kHeads + 40 + 0x1E, {7, 10, 0, 0, 8, -3});
    put(code, kHeads + 80 + 6, {0x80});
    put(code, kHeads + 120 + 6, {0x40});
    return code;
}

struct Extracted {
    std::string json;
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> pixels;
};

Extracted extract_equipment(const Bytes &code, const Bytes &common, bool png = true) {
    Extracted out;
    Input input;
    input.code = code;
    input.file = [&](const std::string &path) { return path == "/eng/data/core_common.arc" ? common : Bytes{}; };
    if (png)
        input.encode_png = [&](std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
            out.width = width;
            out.height = height;
            out.pixels.assign(rgba.begin(), rgba.end());
            return Bytes{'p', 'n', 'g'};
        };
    Source source(input, {{"en", "eng"}, {"fr", "fre"}});
    Json json;
    json.begin_object();
    write_equipment(json, source, make_tables());
    json.end_object();
    out.json = json.str();
    return out;
}

bool has(const std::string &json, std::string_view part) { return json.find(part) != std::string::npos; }

std::size_t count(const std::string &json, std::string_view part) {
    std::size_t n = 0;
    for (auto at = json.find(part); at != std::string::npos; at = json.find(part, at + 1)) ++n;
    return n;
}

void test_weapons() {
    const auto out = extract_equipment(make_code(), make_common(true)).json;
    // The first record, the dummies and the relics are left out.
    MHF_CHECK(count(out, "\"uid\":\"w") == 8 && !has(out, "ummy") && !has(out, "DUMMY") && !has(out, "Relic"));
    MHF_CHECK(has(out, "{\"uid\":\"w0-1\",\"id\":1,\"kind\":\"blade\",\"class\":0,\"className\":{\"en\":\"common43\"},"
                       "\"name\":{\"en\":\"Edge\"},\"description\":{\"en\":\"About "
                       "Edge\"},\"rarity\":1,\"price\":500,\"iconSprite\":0,\"rawAttack\":61,\"attack\":152,"
                       "\"defense\":3,\"affinity\":-10,\"slots\":2,\"element\":{\"type\":\"fire\",\"value\":250,"
                       "\"name\":{\"en\":\"menu557\"}},\"status\":{\"type\":\"paralysis\",\"value\":120,\"awaken\":"
                       "true,\"name\":{\"en\":\"menu545\"}},\"sharpness\":{\"max\":200,\"bar\":[40,50,60,50,0,0,0],"
                       "\"barPlus1\":[40,50,60,80,20,0,0]},\"upgradeFrom\":[],\"upgradeInto\":[2],\"create\":[[{"
                       "\"item\":20,\"quantity\":3},{\"item\":21,\"quantity\":4}],[{\"item\":22,\"quantity\":5}]]}"));
    MHF_CHECK(has(out, "\"upgradeFrom\":[1],\"upgradeInto\":[],\"upgradeMaterials\":[{\"item\":11,\"quantity\":3},{"
                       "\"item\":12,\"quantity\":1}]}"));
    // The last sharpness level has none above it.
    MHF_CHECK(has(out, "{\"max\":450,\"bar\":[40,50,60,80,70,100,50],\"barPlus1\":[40,50,60,80,70,100,50]}"));
    // The other classes: their ids are apart, a glaive has a tree of its own, a gunlance its shelling.
    MHF_CHECK(has(out, "\"uid\":\"w10-1\",\"id\":10001") && has(out, "\"upgradeInto\":[10002]") &&
              has(out, "\"upgradeFrom\":[10001]"));
    MHF_CHECK(has(out, "\"shelling\":{\"type\":{\"en\":\"menu0\"},\"level\":3}") && count(out, "shelling") == 1);
    const std::string gun = "\"rarity\":3,\"price\":1234,\"iconSprite\":",
                      stats = ",\"rawAttack\":80,\"attack\":80,\"defense\":5,\"affinity\":15,\"slots\":3,";
    MHF_CHECK(has(out, "\"uid\":\"w11-1\",\"id\":11001,\"kind\":\"gun\"") &&
              has(out, gun + "112" + stats + "\"element\":null,\"status\":null}"));
    MHF_CHECK(has(out, gun + "132" + stats + "\"element\":{\"type\":\"ice\",\"value\":200,\"awaken\":true,") &&
              has(out, "\"status\":{\"type\":\"blast\",\"value\":300,"));
}

void test_armor() {
    const auto out = extract_equipment(make_code(), make_common(true)).json;
    MHF_CHECK(has(out, "\"armor\":[{\"uid\":\"head-1\",\"id\":1,\"slot\":\"head\",\"name\":{\"en\":\"Hat\"},"
                       "\"description\":{\"en\":\"h1\"},\"male\":false,\"female\":true,\"blademaster\":false,"
                       "\"gunner\":true,\"rarity\":5,\"defense\":33,\"price\":4321,\"slots\":2,\"resistances\":{"
                       "\"fire\":1,\"water\":-2,\"thunder\":3,\"dragon\":-4,\"ice\":5},\"skills\":[{\"tree\":7,"
                       "\"points\":10},{\"tree\":8,\"points\":-3}],\"create\":[[{\"item\":30,\"quantity\":1}]]}]"));
}

void test_icons() {
    const auto out = extract_equipment(make_code(), make_common(true));
    MHF_CHECK(has(out.json, "\"rarityColors\":[\"#ff8000\",\"#010203\",\"#000000\""));
    MHF_CHECK(
        has(out.json,
            "\"weaponIcons\":{\"size\":24,\"columns\":10,\"count\":140,\"sheet\":\"data:image/png;base64,cG5n\"}"));
    MHF_CHECK(out.width == 240 && out.height == 14 * 24 && out.pixels.size() == std::size_t{240} * 14 * 24);
    MHF_CHECK(out.pixels.size() > 24 && out.pixels[0] == 0xFF0080FF && out.pixels[24] == 0xFF030201);
    // Without the texture, a PNG encoder, or an icon in the texture: no icon, and the rest.
    Bytes outside = make_code();
    put(outside, kIcons, {99});
    for (const auto &json : {extract_equipment(make_code(), make_common(false)).json,
                             extract_equipment(make_code(), make_common(true), false).json,
                             extract_equipment(outside, make_common(true)).json})
        MHF_CHECK(!has(json, "weaponIcons") && !has(json, "iconSprite") && has(json, "#ff8000") &&
                  count(json, "\"uid\"") == 9);
}

void test_damaged() {
    const auto throws = [](const Bytes &code) {
        try {
            (void)extract_equipment(code, make_common(false));
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    };
    Bytes code = make_code();
    code.resize(kHeads); // a table past the end of the executable
    MHF_CHECK(throws(code));
    code = make_code();
    put32(code, kBlades, 0); // no table for a class that has names
    MHF_CHECK(throws(code));
    code = make_code();
    for (std::size_t o = kWeaponRecipes; o < code.size(); o += 24) code[o] = 1; // recipes without an end
    MHF_CHECK(throws(code));
    // No texts at all: nothing to list.
    const auto empty = extract_equipment(make_code(), {});
    MHF_CHECK(has(empty.json, "\"weapons\":[]") && has(empty.json, "\"armor\":[]"));
}

} // namespace

int main() {
    test_weapons();
    test_armor();
    test_icons();
    test_damaged();
    return mhf::test::finish("mh4u wiki equipment");
}
