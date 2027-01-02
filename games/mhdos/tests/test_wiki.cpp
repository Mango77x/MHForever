// Tests Dos's wiki reader with synthetic modules and files laid out as the game's (no game data).

#include "wiki.hpp"

#include "check.hpp"

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mhf::mhdos::wiki;

namespace {

using Data = std::vector<std::uint8_t>;

void put16(Data &d, std::size_t o, std::uint32_t v) {
    if (d.size() < o + 2) d.resize(o + 2);
    d[o] = static_cast<std::uint8_t>(v), d[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
void put32(Data &d, std::size_t o, std::uint32_t v) { put16(d, o, v & 0xFFFF), put16(d, o + 2, v >> 16); }
void put(Data &d, std::size_t o, std::initializer_list<int> values) {
    if (d.size() < o + values.size()) d.resize(o + values.size());
    for (const int v : values) d[o++] = static_cast<std::uint8_t>(v);
}
void put_all(Data &d, const Data &more) { d.insert(d.end(), more.begin(), more.end()); }

// The game's compression with literals only.
Data pack(const Data &plain) {
    Data out;
    std::size_t at = 0;
    for (bool ended = false; !ended;) {
        const auto flags = out.size();
        put16(out, flags, 0);
        std::uint32_t bits = 0;
        for (int bit = 15; bit >= 0 && !ended; --bit) {
            if (at < plain.size()) {
                put16(out, out.size(), plain[at] | (at + 1 < plain.size() ? plain[at + 1] : 0) << 8), at += 2;
            } else {
                bits |= 1u << bit; // a copy of no length, then its length: 0 ends the file
                put16(out, out.size(), 0), put16(out, out.size(), 0);
                ended = true;
            }
        }
        put16(out, flags, bits);
    }
    return out;
}

Data archive(const std::vector<Data> &files) {
    Data out{'A', 'F', 'S', 0};
    put32(out, 4, static_cast<std::uint32_t>(files.size()));
    out.resize(8 + 8 * files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        put32(out, 8 + 8 * i, static_cast<std::uint32_t>(out.size())), put32(out, 12 + 8 * i, static_cast<std::uint32_t>(files[i].size()));
        put_all(out, files[i]);
    }
    return out;
}

struct Code {
    std::uint32_t address, text;
    Data data;
    Code(const ModuleAt &at, std::uint32_t end) : address(at.address), text(end), data(end - at.address) {
        put32(data, 0, 0x336F574D), put32(data, 8, at.address);
    }
    std::size_t at(std::uint32_t a) const { return a - address; }
    void half(std::uint32_t a, std::uint32_t v) { put16(data, at(a), v); }
    void word(std::uint32_t a, std::uint32_t v) { put32(data, at(a), v); }
    void bytes(std::uint32_t a, std::initializer_list<int> v) { put(data, at(a), v); }
    // Adds bytes after the tables; returns their address.
    std::uint32_t add(const Data &more) {
        while (data.size() % 4) data.push_back(0);
        const auto a = address + static_cast<std::uint32_t>(data.size());
        put_all(data, more);
        return a;
    }
    std::uint32_t add(const std::string &s) {
        Data d(s.begin(), s.end());
        d.push_back(0);
        return add(d);
    }
    void halves(std::uint32_t a, std::initializer_list<int> v) {
        for (const int x : v) half(a, static_cast<std::uint32_t>(x)), a += 2;
    }
};

Data halves(std::initializer_list<int> v) {
    Data d;
    for (const int x : v) put16(d, d.size(), static_cast<std::uint32_t>(x));
    return d;
}

// One quest: what it asks, gives and holds. `item`: what its areas give.
Data quest_file(int item, std::uint32_t map) {
    Data d(0x74);
    const auto here = [&] { while (d.size() % 4) d.push_back(0); return static_cast<std::uint32_t>(d.size()); };
    const auto text = [&](const char *s) { const auto at = here(); for (; *s; ++s) d.push_back(static_cast<std::uint8_t>(*s)); d.push_back(0); return at; };
    const auto header = here();
    d.resize(header + 0x48);
    put32(d, 0, header), d[0x5C] = 1;
    put16(d, header + 4, 6), put32(d, header + 8, 100), put32(d, header + 0xC, 900), put32(d, header + 0x1C, 90000), put32(d, header + 0x20, map);
    put16(d, header + 0x2A, 12001);
    put32(d, header + 0x2C, 1), put16(d, header + 0x30, 1), put16(d, header + 0x32, 2); // two of monster 1
    put32(d, header + 0x34, 2);                                                         // a sub-quest
    std::vector<std::uint32_t> fields;
    for (const char *s : {"The\r\nHunt", "Hunt 2", "Bring 3", "None", "Do it", "Time", "Me", "~C05Go~C00!"}) fields.push_back(text(s));
    const auto table = here();
    for (const auto f : fields) put32(d, d.size(), f);
    put32(d, header + 0x24, table);
    const auto list = here();
    put_all(d, halves({100, 2, 3, 0xFFFF}));
    const auto rewards = here();
    put_all(d, halves({0x8001, 0, static_cast<int>(list), 0, 0x8002, 0, static_cast<int>(list), 0, 41, 0, 0, 0, 0xFFFF}));
    put32(d, 0xC, rewards);
    const auto monsters = here();
    put_all(d, halves({1, 0, 3, 0, 1, 0, -1, -1}));
    const auto waves = here();
    put_all(d, halves({1, 0, 0, 0, static_cast<int>(monsters), 0, 0, 0, 0, 0}));
    put32(d, 0x18, waves);
    const auto gather = here();
    put_all(d, halves({50, item, 50, 0xFFFF, 0, 1, 0xFFFF}));
    const auto lists = here();
    put32(d, lists, gather);
    put32(d, 0x38, lists);
    put32(d, 0x3C, here()), put32(d, here(), 0x7FFFFFFF); // what follows the lists
    return d;
}

struct Game {
    Layout at;
    Code menu{at.menu, 0x470000}, town{at.town, 0x80D000}, field{at.field, 0x932000};
    std::map<std::uint32_t, Data> files;
    std::vector<Data> quest_files;
    Data jis = Data(0x20000);

    Game() {
        const auto names = [&](std::uint32_t table, std::uint32_t count, std::initializer_list<const char *> first) {
            const auto dummy = menu.add("Dummy");
            for (std::uint32_t i = 0; i < count; ++i) menu.word(table + 4 * i, dummy);
            for (const char *s : first) menu.word(table, menu.add(std::string(s))), table += 4;
        };
        names(at.item_names, 921, {"None", "Dust", "Potion", "Ore", "Jewel"});
        names(at.item_descriptions, 5, {"", "", "Heals~C01 you.\r\nWell", "", ""});
        names(at.class_names, 11, {"Great Sword"});
        names(at.element_names, 8, {"Fire", "Water", "Thunder", "Dragon", "Ice", "Poison"});
        names(at.monster_names, 4, {"", "Rathian", "Fatalis", "Kelbi"});
        // Monster 1's parts, weak to ice; the others have none.
        field.word(at.monster_parts + 4, 0x8FB000), field.word(0x8FB000, 0x8FB010);
        field.bytes(0x8FB010, {100, 90, 80, 70, 0, 15, 40, 20, 35, 100});
        names(at.map_names, 13, {});
        menu.word(at.map_names + 4 * 6, menu.add("Jungle"));
        names(at.blade_names, 486, {"", "Blade", "Blade+"});
        names(at.gun_names, 128, {"", "Bow"});
        for (const auto table : at.armor_names) names(table, 236, {"", "Cap"});
        names(at.tree_names, 82, {"", "Passive", "Attack"});
        names(at.skill_names, 202, {"", "Strong", "Weak"});

        const auto item = [&](std::uint32_t id, std::initializer_list<int> head, std::uint32_t buy, std::uint32_t sell, std::uint32_t decoration) {
            const auto r = at.items + 24 * id;
            menu.bytes(r, head), menu.word(r + 12, buy), menu.word(r + 16, sell), menu.half(r + 22, decoration);
        };
        item(2, {0, 1, 1, 10, 0, 0, 1}, 66, 7, 0);
        item(3, {0, 0, 0, 255, 0, 0, 0}, 5, 1, 0);
        item(4, {0, 0, 2, 9, 0, 1, 0}, 800, 80, 3);
        menu.word(at.item_colours, 0xFFFFFFFF), menu.word(at.item_colours + 4, 0xFFFF0000); // red
        for (std::uint32_t k = 0; k < 11; ++k) menu.word(at.attack_multipliers + 4 * k, 480);
        menu.word(at.rarity_palette, 0x112233);

        // Weapon 1 becomes weapon 2. A bow of model 5.
        menu.bytes(at.blades + 24, {0, 0, 1, 0, 100, 0, 0, 0, 0, 1, 70, 0, 5, 0xF6, 4, 20, 1, 3, 2});
        menu.word(at.sharpness_bars, menu.add(halves({40, 100, 180, 260, 350, 400})));
        menu.bytes(at.weapon_classes + 5, {10});
        menu.bytes(at.guns + 24, {5, 0, 0, 0, 9, 0, 0, 0, 60, 0, 0, 0, 1, 0, 0, 0, 5, 11});
        menu.word(at.equipment_descriptions + 16, menu.add("A blade.")), menu.word(at.equipment_descriptions + 20, menu.add("Sharp."));
        town.halves(at.blade_upgrades + 24, {0, 0, 0, 0, 0, 0, 2});
        town.halves(at.blade_upgrades + 48, {2, 3});
        // Recipes: a blade, a chest piece.
        town.halves(at.weapon_recipes, {6, 1, 3, 5});
        town.bytes(at.weapon_recipes + 24, {0xFF});
        town.halves(at.armor_recipes, {3, 1, 2, 1});
        town.bytes(at.armor_recipes + 24, {0xFF});
        menu.bytes(at.armor[1] + 40, {0, 0, 7, 0, 50, 0, 0, 0, 9, 0xFF, 0, 0, 0, 4, 0, 0, 0, 1});
        menu.bytes(at.armor[1] + 40 + 30, {2, 0xFE});

        menu.bytes(at.skill_activations, {2, 0, 0xEC, 2, 0xF1, 2, 0xF6, 2, 10, 1, 15, 1, 25, 3, 0, 0, 0xFF, 0xFF});
        menu.bytes(at.decorations + 16 * 3, {2, 15, 0, 0, 0, 0, 0, 0, 2, 5, 1, 0xFF});
        town.halves(at.decoration_recipes, {4, 2, 0x0107});

        // 189 combinations under item 2; one of three items.
        menu.bytes(at.combo_index + 4, {189, 0});
        for (std::uint32_t k = 0; k < 189; ++k) menu.halves(at.combos + 8 * k, {3, 1, k == 0 ? 0x0101 : 0});
        menu.bytes(at.triple_index + 4, {1, 0});
        menu.bytes(at.triple_pairs, {3, 0, 1, 0});
        menu.halves(at.triple_combos, {4, 1, 0});
        menu.bytes(at.combo_rates, {90, 85});
        for (std::uint32_t k = 0; k < 2; ++k) menu.word(at.combo_least + 4 * k, menu.add(Data{static_cast<std::uint8_t>(k + 1)}));
        menu.bytes(at.combo_most, {1, 4});

        const auto stock = town.add(halves({2, 3, 0})), first = town.add(halves({2, 0}));
        for (const std::uint32_t shop : {0x80B570u, 0x80B6D0u, 0x80BD70u, 0x80BA30u, 0x80BDC8u, 0x80BF40u, 0x80C030u}) town.word(shop + 4, first);
        town.word(0x80B570, 7), town.word(0x80B574, stock), town.word(0x80B578, 0), town.word(0x80B57C, first);

        // Drops: list 1 carves, list 2 a stone at 100% (nothing), reward list 1.
        const auto carve = field.add(halves({60, 2, 40, 3, 0xFFFF})), nothing = field.add(halves({100, 215, 0xFFFF}));
        field.word(at.carve_lists + 4, carve), field.word(at.carve_lists + 8, nothing);
        field.word(at.reward_lists + 4, field.add(halves({100, 2, 2, 0xFFFF})));
        const auto records = at.carves - 32;
        field.halves(records, {1, 1, 2, 3, 0, 0x43C8, 0, 0});
        field.halves(records + 16, {2, 1, 2, 1, 0, 0x4348, 0, 0});
        field.word(at.carves + 4, records);
        field.halves(at.rewards, {0x8001, 1, 0xFFFF, 2, 0x0102, 1, 1, 0xFFFF, 0xFF});
        field.word(at.reward_lists + 8, nothing_reward());

        Data icons;
        put32(icons, 0, 1), put32(icons, 4, 12);
        icons.resize(12 + 16 + 48 + 128 * 320 + 64);
        put(icons, 12, {'T', 'I', 'M', '2', 4, 0, 1, 0});
        put32(icons, 28 + 4, 64), put32(icons, 28 + 8, 128 * 320), put16(icons, 28 + 12, 48), put(icons, 28 + 18, {3, 4});
        put16(icons, 28 + 20, 256), put16(icons, 28 + 22, 320);
        for (std::size_t k = 0; k < 128 * 320; ++k) icons[12 + 16 + 48 + k] = 0x11;
        put32(icons, 12 + 16 + 48 + 128 * 320 + 4, 0xFF808080);
        files[at.icons] = pack(icons);
        // The monsters' icons: 256 x 256, 256 colours.
        Data monsters(16 + 48 + 65536 + 1024);
        put(monsters, 0, {'T', 'I', 'M', '2', 4, 0, 1, 0});
        put32(monsters, 16 + 4, 1024), put32(monsters, 16 + 8, 65536), put16(monsters, 16 + 12, 48), put(monsters, 16 + 18, {3, 5});
        put16(monsters, 16 + 20, 256), put16(monsters, 16 + 22, 256);
        files[at.monster_icons] = pack(monsters);
        for (int v = 0; v < 6; ++v) quest_files.push_back(quest_file(v < 3 ? 2 : 3, v < 3 ? 6 : 20));
        put16(jis, 2 * 0x2422, 0x3042); // a hiragana
    }
    std::uint32_t nothing_reward() { return field.add(halves({0xFFFF})); }

    std::vector<std::uint32_t> pixels;
    Input input() {
        Input in;
        in.file = [this](std::uint32_t f) { return f == at.quests ? archive(quest_files) : files[f]; };
        in.module = [this](std::uint32_t f) { return f == at.menu.file ? menu.data : f == at.town.file ? town.data : f == at.field.file ? field.data : Data{}; };
        in.jis_table = jis;
        in.encode_png = [this](std::uint32_t, std::uint32_t, std::span<const std::uint32_t> rgba) {
            if (pixels.empty()) pixels.assign(rgba.begin(), rgba.end());
            return std::vector<std::uint8_t>{1, 2, 3};
        };
        return in;
    }
    std::string run() { return extract(input()).json; }
};

// Whether the reader refuses the game after `damage`.
bool refused(const std::function<void(Game &)> &damage) {
    Game game;
    damage(game);
    try {
        (void)game.run();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

} // namespace

int main() {
    Game game;
    const auto json = game.run();
    const auto has = [&](const char *text) { return json.find(text) != std::string::npos; };
    MHF_CHECK(json.starts_with(R"({"schema":3,"game":"mhdos","disc":"SLPM-66280-EN","languages":["en"],"items":[)"));

    // Items: the marks and carriage returns go, 255 is no limit, "Dummy" is no item; an icon in its colour.
    MHF_CHECK(has(R"({"id":2,"name":{"en":"Potion"},"description":{"en":"Heals you.\nWell"},"rarity":2,"maxCarry":10,"type":1,"icon":0,"iconColor":1,"buy":66,"sell":7,"iconSprite":1})"));
    MHF_CHECK(has(R"({"id":3,"name":{"en":"Ore"},"description":{"en":""},"rarity":1,"type":0,)"));
    MHF_CHECK(!has("Dummy\"},\"description"));
    MHF_CHECK(has(R"("itemIcons":{"size":30,"columns":16,"count":3,"sheet":"data:image/png;base64,AQID"})"));
    MHF_CHECK(game.pixels.size() == 480 * 30 && game.pixels[0] == 0xFF808080 && game.pixels[30] == 0xFF000080);

    // Weapons.
    MHF_CHECK(has(R"({"uid":"b1","id":1,"kind":"blade","class":0,"className":{"en":"Great Sword"},"name":{"en":"Blade"},"description":{"en":"A blade.\nSharp."},"rarity":2,"price":100,"rawAttack":70,"attack":336,"defense":5,"affinity":-10,"slots":2,"iconSprite":1,"element":{"type":"dragon","value":200,"name":{"en":"Dragon"}},"status":{"type":"poison","value":30,"name":{"en":"Poison"}},"sharpness":{"max":200,"bar":[40,60,80,20,0,0],"barPlus1":[40,60,80,70,0,0]},"upgradeFrom":[],"upgradeInto":[2],"upgradeMaterials":[],"create":[[{"item":3,"quantity":5}]]})"));
    MHF_CHECK(has(R"("upgradeFrom":[1],"upgradeInto":[],"upgradeMaterials":[{"item":2,"quantity":3}],"create":[]})"));
    MHF_CHECK(has(R"({"uid":"g1","id":1,"kind":"gun","class":10,)") && has(R"("element":{"type":"ice","value":110,"name":{"en":"Ice"}},"status":null)"));
    MHF_CHECK(has(R"("rarityColors":["#112233",)"));

    // Armor, skills, decorations, combinations, shops.
    MHF_CHECK(has(R"("male":true,"female":true,"blademaster":true,"gunner":false,"rarity":1,"price":50,"defense":9,"slots":1,"resistances":{"fire":-1,"water":0,"thunder":0,"dragon":0,"ice":4},"skills":[{"tree":2,"points":-2}],"create":[[{"item":2,"quantity":1}]]})"));
    MHF_CHECK(has(R"({"id":2,"name":{"en":"Attack"},"skills":[{"points":25,"skill":3},{"points":10,"skill":1},{"points":-10,"skill":2}]})"));
    MHF_CHECK(has(R"("decorations":[{"item":4,"slots":2,"skills":[{"tree":2,"points":5},{"tree":1,"points":-1}],"create":[[{"item":2,"quantity":7}]]}])"));
    MHF_CHECK(has(R"("combinations":[{"number":1,"a":2,"b":3,"result":1,"rate":85,"min":2,"max":4},{"number":2,"a":2,"b":3,"result":1,"rate":90},)"));
    MHF_CHECK(has(R"("tripleCombinations":[{"number":1,"a":2,"b":3,"c":4,"result":1,"rate":90}])"));
    MHF_CHECK(has(R"("shops":[{"id":"village","stock":[[2],[2,3]]},{"id":"village_market","stock":[[2]]},)"));

    // The quest is listed once for its six files, on the day's map; its areas give what any of the six does.
    MHF_CHECK(has(R"("quests":[{"id":12001,"file":0,"group":"town_high","level":6,"fee":100,"reward":900,"minutes":50,"map":6,"mapName":{"en":"Jungle"},"target":{"kind":"monster","id":1,"count":2},"text":{"en":{"name":"The Hunt","goal":"Hunt 2","subGoal":"Bring 3","failure":"Time","client":"Me","description":"Go!"}}}])"));
    MHF_CHECK(has(R"("questRewards":[{"id":12001,"column":1,"lists":[{"additional":false,"items":[[2,100,3]]},{"additional":false,"subquest":true,"items":[[2,100,3]]}]}])"));
    MHF_CHECK(has(R"("questMonsters":[{"id":12001,"monsters":[1,3]}])"));
    MHF_CHECK(has(R"("gathering":[{"map":6,"mapName":{"en":"Jungle"},"rank":"all","items":[2,3]}])"));

    // Drops: a lone stone is nothing.
    MHF_CHECK(has(R"("dropColumns":["low","high","training"],"monsterDrops":[{"monster":1,"carve":[[[2,60],[3,40]],[[2,60],[3,40]],null],"tail":[null,[[2,60],[3,40]],null],"rewards":[{"capture":true,"lists":[[[2,100,2]],null,null]}]},{"monster":2,"rewards":[{"part":1,"lists":[[[2,100,2]],[[2,100,2]],null]}]}])"));
    MHF_CHECK(json.ends_with(R"("monsters":[{"id":1,"name":{"en":"Rathian"},"icon":11,"weakness":["ice"]},{"id":2,"name":{"en":"Fatalis"}},{"id":3,"name":{"en":"Kelbi"}}]})"));

    // Without a PNG encoder there are no icons; the Japanese copy is known by its letters.
    {
        Game other;
        const auto letter = other.menu.add(std::string("\x82\xA0"));
        for (std::uint32_t i = 1; i < 921; ++i) other.menu.word(other.at.item_names + 4 * i, letter);
        auto in = other.input();
        in.encode_png = nullptr;
        const auto text = extract(in).json;
        MHF_CHECK(text.starts_with(R"({"schema":3,"game":"mhdos","disc":"SLPM-66280","languages":["ja"],"items":[{"id":1,"name":{"ja":"あ"},)"));
        MHF_CHECK(text.find("Icons") == std::string::npos && text.find("iconSprite") == std::string::npos);
    }

    // Damaged data is refused.
    MHF_CHECK(refused([](Game &g) { g.menu.data.resize(0x100000); }));
    MHF_CHECK(refused([](Game &g) { g.town.data.clear(); }));
    MHF_CHECK(refused([](Game &g) { g.field.word(g.field.address + 8, 0x1000); }));
    MHF_CHECK(refused([](Game &g) { g.jis.resize(100); }));
    MHF_CHECK(refused([](Game &g) { g.menu.word(g.at.item_names + 8, 4); }));
    MHF_CHECK(refused([](Game &g) { g.menu.bytes(g.at.blades + 24 + 14, {9}); }));
    MHF_CHECK(refused([](Game &g) { g.town.half(g.at.blade_upgrades + 24 + 12, 600); }));
    MHF_CHECK(refused([](Game &g) { g.town.half(g.at.weapon_recipes + 4, 2000); }));
    MHF_CHECK(refused([](Game &g) { g.menu.half(g.at.combos + 2, 2000); }));
    MHF_CHECK(refused([](Game &g) { g.field.word(g.at.carve_lists + 4, 0xFFFFFFF0); }));
    MHF_CHECK(has(R"("monsterIcons":{"size":42,"columns":6,"count":36,"unknown":31,"sheet":"data:image/png;base64,)"));
    MHF_CHECK(refused([](Game &g) { g.files[g.at.icons].resize(64); }));
    MHF_CHECK(refused([](Game &g) { g.files[g.at.monster_icons].resize(64); }));
    MHF_CHECK(refused([](Game &g) { g.quest_files.pop_back(); }));
    MHF_CHECK(refused([](Game &g) { g.quest_files[0].resize(0x80); }));
    MHF_CHECK(refused([](Game &g) { put32(g.quest_files[0], 0x18, 0xFFFFFFF0); }));

    // The compression: two literals, a copy of four bytes from four back, two zero bytes, the end.
    const auto packed = halves({0x3800, 0x1111, 0x2222, 2 << 11 | 2, 1 << 11, 0, 0});
    MHF_CHECK((unpack(packed) == Data{0x11, 0x11, 0x22, 0x22, 0x11, 0x11, 0x22, 0x22, 0, 0}));
    const auto bad_copy = halves({0x8000, 1 << 11 | 1});
    bool threw = false;
    try {
        (void)unpack(bad_copy);
    } catch (const std::runtime_error &) {
        threw = true;
    }
    MHF_CHECK(threw);

    // Text: double bytes through the table, half-width katakana, one the table does not have, one cut short.
    const Data text{'A', 0x82, 0xA0, 0xB1, '~', 'B', '1', '2', '~', 0x81, 0x40, 0x82};
    MHF_CHECK(to_utf8(text, game.jis) == "Aあｱ~\xEF\xBF\xBD\xEF\xBF\xBD");
    MHF_CHECK(base64(Data{1, 2}) == "AQI=" && base64(Data{1}) == "AQ==");
    return mhf::test::finish("mhdos_wiki");
}
