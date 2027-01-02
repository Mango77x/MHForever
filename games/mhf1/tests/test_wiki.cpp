// Tests Freedom's wiki reader with synthetic files laid out as the game's (no game data).

#include "wiki.hpp"

#include "check.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mhf::mhf1::wiki;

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
void put16s(Data &d, std::size_t o, std::initializer_list<std::uint32_t> values) {
    for (const auto v : values) put16(d, o, v), o += 2;
}

Data make_text(const std::vector<std::vector<std::string>> &tables) {
    Data out(8 + 4 * tables.size());
    put32(out, 0, static_cast<std::uint32_t>(tables.size()));
    for (std::size_t t = 0; t < tables.size(); ++t) {
        const auto base = out.size();
        put32(out, 8 + 4 * t, static_cast<std::uint32_t>(base));
        out.resize(base + 4 * (tables[t].size() + 1));
        for (std::size_t i = 0; i < tables[t].size(); ++i) {
            put32(out, base + 4 * i, static_cast<std::uint32_t>(out.size() - base));
            out.insert(out.end(), tables[t][i].begin(), tables[t][i].end());
            out.push_back(0);
        }
        put32(out, base + 4 * tables[t].size(), 0xFFFFFFFFu);
    }
    return out;
}

constexpr std::uint32_t kExe = 0x08800000, kLobby = 0x0A000000, kQuest = 0x0B000000;

// A quest at `o`: its header, and its text in five languages at o + 0x40.
void put_quest(Data &d, std::uint32_t o, std::uint32_t id, std::uint32_t level, char letter) {
    d.resize(std::max<std::size_t>(d.size(), o + 0x200));
    d[o + 2] = static_cast<std::uint8_t>(level);
    put32(d, o + 4, 100), put32(d, o + 8, 900), put32(d, o + 0x10, 90000), put32(d, o + 0x14, 2), put32(d, o + 0x18, o + 0x40);
    put16(d, o + 0x1E, id);
    for (std::uint32_t l = 0; l < 5; ++l) {
        put32(d, o + 0x40 + 4 * l, o + 0x60 + 16 * l);
        for (std::uint32_t f = 0; f < 4; ++f) put32(d, o + 0x60 + 16 * l + 4 * f, o + 0x100 + 4 * f);
    }
    for (std::uint32_t f = 0; f < 4; ++f) put(d, o + 0x100 + 4 * f, {letter, static_cast<char>('0' + f), 0});
}

struct Game {
    Layout layout;
    Data exe = Data(0x40000), lobby = Data(0x1000), quest = Data(0x4000);
    std::map<std::uint32_t, Data> files;
    std::vector<std::vector<std::string>> text;

    Game() {
        std::uint32_t next = kExe + 0x100;
        const auto room = [&](std::uint32_t size) { const auto at = next; next += (size + 15) & ~15u; return at; };
        layout.items = room(669 * 20), layout.blade_weapons = room(439 * 20), layout.gun_weapons = room(96 * 20);
        layout.armor = room((297 + 282 + 276 + 254 + 253) * 28);
        layout.weapon_model_classes = room(256), layout.attack_multipliers = room(28), layout.sharpness_bars = room(28);
        layout.armor_recipes = room(24 * 2), layout.weapon_recipes = room(24 * 3), layout.weapon_upgrades = room(439 * 24);
        layout.skill_activations = room(16 * 2);
        layout.combo_list = room(124 * 4), layout.combo_index = room(669 * 2), layout.combo_records = room(124 * 8);
        layout.combo_amounts = room(28), layout.combo_rates = room(5);
        layout.sprites = room(140 * 12), layout.item_icon_colors = room(44), layout.weapon_class_sprites = room(7);
        layout.rarity_colors = room(7), layout.rarity_palette = room(40), layout.monster_notes = room(31 * 8);

        // Items 1 (usable, icon 2, colour 1), 3 (ammunition).
        put(exe, at(layout.items) + 20, {0, 1, 3, 10, 0, 2, 1}), put32(exe, at(layout.items) + 32, 66), put32(exe, at(layout.items) + 36, 7);
        put(exe, at(layout.items) + 60, {0, 2, 0, 99});
        for (std::uint32_t s = 0; s < 140; ++s) put16s(exe, at(layout.sprites) + 12 * s, {0, 0, 24, 24});
        put(exe, at(layout.item_icon_colors), {255, 255, 255, 1, 255, 0, 255, 1});
        put(exe, at(layout.rarity_palette), {0x11, 0x22, 0x33, 0, 0x44, 0x55, 0x66, 0}), exe[at(layout.rarity_colors) + 6] = 1;

        // Blade 1, of class 2: rarity 2, attack 100 (520%), thunder 150, poison 80. It becomes 2, which is also 3.
        exe[at(layout.weapon_model_classes) + 7] = 2;
        for (std::uint32_t c = 0; c < 7; ++c) put32(exe, at(layout.attack_multipliers) + 4 * c, c == 2 ? 520 : 100);
        const auto bars = room(24);
        for (std::uint32_t c = 0; c < 7; ++c) put32(exe, at(layout.sharpness_bars) + 4 * c, bars);
        put16s(exe, at(bars) + 12, {40, 100, 180, 300, 400, 400});
        const auto blade = at(layout.blade_weapons);
        put(exe, blade + 20, {7, 1, 1, 1}), put32(exe, blade + 24, 500), put16(exe, blade + 28, 100);
        put(exe, blade + 30, {5, 0, 0, 15, 0, 8});
        exe[blade + 41] = 3, exe[blade + 61] = 3; // 2 and 3: the same record and name
        put16s(exe, at(layout.weapon_upgrades) + 24, {1, 5, 0, 0, 0, 0, 2});
        put16s(exe, at(layout.weapon_upgrades) + 72, {0, 0, 0, 0, 0, 0, 4}); // the repeated one's own are left out
        put(exe, at(layout.gun_weapons) + 20, {7, 0}), put16(exe, at(layout.gun_weapons) + 28, 90);
        // Chest 1.
        const auto chest = at(layout.armor) + (297 + 1) * 28;
        put(exe, chest, {0, 0, 1 | 4, 2, 0, 0, 0, 0, 9, 1, 0xFF, 0, 4}), put(exe, chest + 16, {3, 5, 2, 0xFE});
        put(exe, at(layout.armor_recipes), {2, 0, 1, 0, 1, 0, 2, 0}), exe[at(layout.armor_recipes) + 24] = 0xFF;
        put(exe, at(layout.weapon_recipes), {5, 0, 1, 0, 3, 0, 4, 0}), put(exe, at(layout.weapon_recipes) + 24, {5, 0, 0xE7, 3, 1, 0, 1, 0});
        exe[at(layout.weapon_recipes) + 48] = 0xFF;
        // Tree 3: skill 8 from -10 down, 1 from 10, 2 from 15, nothing more at 25.
        put(exe, at(layout.skill_activations), {3, 0, 0xE7, 8, 0xF1, 8, 0xF6, 8, 10, 1, 15, 2, 25, 2});
        put16(exe, at(layout.skill_activations) + 16, 0xFFFF);

        // Every combination is 1 + 3, recorded under item 3: item 2, 2 to 4 of it, 85% (90% once known).
        for (std::uint32_t k = 0; k < 124; ++k) put16s(exe, at(layout.combo_list) + 4 * k, {1, 3});
        exe[at(layout.combo_index) + 6] = 1;
        put(exe, at(layout.combo_records), {1, 0, 2, 0, 1, 4});
        put(exe, at(layout.combo_rates), {90, 85, 70, 60, 50});
        const auto amount = room(8);
        put(exe, at(amount), {2, 25, 50, 25});
        for (std::uint32_t q = 0; q < 7; ++q) put32(exe, at(layout.combo_amounts) + 4 * q, amount);
        for (std::uint32_t k = 0; k < 31; ++k) put(exe, at(layout.monster_notes) + 8 * k, {static_cast<int>(k), 0, 0, 2});

        // Key quests: 20001 is the hall's at its second level, 12 the village's at its last; the other lists are empty.
        const auto none = room(2), hall = room(4), village = room(4);
        layout.key_quests_hall = room(20), layout.key_quests_village = room(20);
        for (std::uint32_t l = 0; l < 5; ++l) {
            put32(exe, at(layout.key_quests_hall) + 4 * l, l == 1 ? hall : none);
            put32(exe, at(layout.key_quests_village) + 4 * l, l == 4 ? village : none);
        }
        put16(exe, at(hall), 20001), put16(exe, at(village), 12);

        // Shops: one list.
        layout.lobby = {1, kLobby};
        layout.shop_store = layout.shop_books = layout.shop_peddler = kLobby + 0x100, layout.shop_store_87 = kLobby + 0x200;
        for (std::uint32_t s = 0; s < 5; ++s) put32(lobby, 0x100 + 4 * s, kLobby + 0x200);
        put32(lobby, 0x200, 1), put32(lobby, 0x204, 3), put32(lobby, 0x208, 0xFFFF);

        // Monster 1's parts: 8 bytes each, as weak to water as to thunder. The others have none.
        layout.game = {20, kQuest}, layout.monster_parts = kQuest;
        Data game(400 * 60);
        put32(game, 400, kQuest + 0x10), put32(game, 0x10, kQuest + 0x20);
        put(game, 0x20, {100, 90, 80, 70, 0, 30, 28, 20});
        files[20] = game;

        // Carves of monster 1 (body, tail), column 0; the lists; map 2 is areas 4 and 5; the farm.
        layout.quest = {2, kQuest};
        layout.carve_columns = kQuest + 0x100, layout.draw_lists = kQuest + 0x800, layout.map_areas = kQuest + 0x1400;
        for (std::uint32_t c = 0; c < 6; ++c) put32(quest, 0x100 + 4 * c, kQuest + 0x200 + 0x100 * c);
        put32(quest, 0x204, kQuest + 0x1500); // 24 bytes: two records, up to monster 2's
        put16(quest, 0x1500, 1), put16(quest, 0x150C, 2);
        put32(quest, 0x208, kQuest + 0x1518), put16(quest, 0x1518, 1);
        for (std::uint32_t l = 0; l < 672; ++l) put32(quest, 0x800 + 4 * l, kQuest + 0x1600);
        put32(quest, 0x804, kQuest + 0x1610), put32(quest, 0x808, kQuest + 0x1620);
        put16(quest, 0x1600, 0xFFFF);
        put16s(quest, 0x1610, {60, 1, 40, 3, 0xFFFF});
        put16s(quest, 0x1620, {100, 2, 0xFFFF});
        put32(quest, 0x1410, 2), put32(quest, 0x1414, kQuest + 0x1480), put(quest, 0x1480, {4, 5});
        layout.farm_mining = {kQuest + 0x1700, kQuest + 0x1700, kQuest + 0x1700};
        for (std::uint32_t l = 0; l < 3; ++l) put16s(quest, 0x1700 + 50 * l, {100, 1 + l, 0xFFFF});
        layout.farm_bugs = {kQuest + 0x1800, kQuest + 0x1800, kQuest + 0x1800};
        put(quest, 0x1800, {5, 0, 100, 100, 100, 0, 0, 0});
        layout.farm_fishing = layout.farm_field = layout.farm_seed_red = layout.farm_seed_green = kQuest + 0x1810;
        put16s(quest, 0x1810, {6, 40, 7, 60, 0});

        // The texts.
        layout.text_first = 3;
        text.resize(23);
        const std::array<std::size_t, 23> sizes{1016, 669, 669, 439, 439, 96, 96, 297, 297, 282, 282, 276, 276, 254, 254, 253, 253, 31, 1, 1, 1, 1, 1};
        for (std::size_t t = 0; t < sizes.size(); ++t) text[t].resize(sizes[t], "x");
        text[0][88] = "Ra~C03th~C00ian", text[0][223] = "Hammer", text[0][546] = "Hills";
        text[1][1] = "Potion", text[3][1] = "Maul";
        for (std::uint32_t l = 0; l < 5; ++l) files[3 + l] = make_text(text);

        // The icons: 32 x 24, colour 15 everywhere.
        layout.icons = 8;
        Data icons(48 + 16 * 24, 0xFF);
        const std::string magic = ".TMH0.14";
        std::copy(magic.begin(), magic.end(), icons.begin());
        put32(icons, 8, 1), put32(icons, 40, 4), put16(icons, 44, 32), put16(icons, 46, 24);
        const auto palette = icons.size();
        put32(icons, palette + 8, 3), put32(icons, palette + 12, 16);
        icons.resize(palette + 16 + 16 * 4);
        put32(icons, palette + 16 + 15 * 4, 0xFFFFFFFF);
        // A second image: the monsters' icons, 256 x 256 with 256 colours.
        const auto second = icons.size();
        put32(icons, 8, 2), put32(icons, 16, static_cast<std::uint32_t>(second - 16));
        icons.resize(second + 32 + 256 * 256 + 16 + 1024);
        put32(icons, second, static_cast<std::uint32_t>(icons.size() - second)), put32(icons, second + 24, 5);
        put16(icons, second + 28, 256), put16(icons, second + 30, 256);
        put32(icons, second + 32 + 256 * 256 + 8, 3), put32(icons, second + 32 + 256 * 256 + 12, 256);
        files[8] = icons;

        // A list with quest 11 twice, then the data of 11 and of a training quest that no list has.
        layout.quest_files_first = layout.quest_files_last = 9;
        Data list(0x20);
        put32(list, 0, 0x10), put32(list, 4, 0x10);
        put_quest(list, 0x10, 11, 1, 'A');
        files[9] = list;
        layout.quest_data_first = 10, layout.quest_data_last = 11;
        files[10] = quest_file(11, 0), files[11] = quest_file(20001, 3);
    }
    static Data quest_file(std::uint32_t id, int column) {
        Data d(0x3C);
        put_quest(d, 0x3C, id, 1, 'B');
        put32(d, 0, 0x3C), put32(d, 0xC, 0x300), put32(d, 0x18, 0x380), put32(d, 0x20, 0x500);
        d[0x36] = static_cast<std::uint8_t>(column);
        d.resize(0x800);
        // Its own rewards, a part's, one of another kind (a time).
        put16(d, 0x300, 0x8000), put32(d, 0x304, 0x340), put16(d, 0x308, 1), put32(d, 0x30C, 0x360);
        put16(d, 0x310, 21), put32(d, 0x314, 0x360), put16(d, 0x318, 0xFFFF);
        put16s(d, 0x340, {50, 1, 1, 30, 1, 1, 20, 3, 2, 0xFFFF});
        put16s(d, 0x360, {100, 2, 1, 0xFFFF});
        put32(d, 0x380, 1), put32(d, 0x38C, 0x3C0);
        put16(d, 0x3C0, 1), put16(d, 0x3FC, 0xFFFF);
        // Area 4 has a point of list 1 (the top bit is a flag); area 6 is another map's.
        put32(d, 0x510, 0x440), put32(d, 0x518, 0x480);
        put16(d, 0x450, 0x8001), put32(d, 0x458, 0xBF800000);
        put16(d, 0x490, 2), put32(d, 0x498, 0xBF800000);
        return d;
    }
    static std::size_t at(std::uint32_t address) { return address - kExe; }
    std::string run(bool icons = true) {
        files[1] = lobby, files[2] = quest;
        Input in;
        in.disc_id = "TEST";
        in.read = [&](std::uint32_t address, std::span<std::uint8_t> out) {
            if (address < kExe || address - kExe > exe.size() || exe.size() - (address - kExe) < out.size()) return false;
            std::copy_n(exe.begin() + (address - kExe), out.size(), out.begin());
            return true;
        };
        in.file = [&](std::uint32_t id) { return files.contains(id) ? files[id] : Data{}; };
        if (icons) in.encode_png = [](std::uint32_t, std::uint32_t, std::span<const std::uint32_t>) { return Data{1, 2, 3}; };
        return extract(in, layout).json;
    }
    bool fails() {
        try {
            run();
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    }
};

std::string all(const std::string &text) { // the same text in the five languages
    return R"({"de":")" + text + R"(","en":")" + text + R"(","es":")" + text + R"(","fr":")" + text + R"(","it":")" + text + R"("})";
}

} // namespace

int main() {
    Game game;
    const auto json = game.run();
    const auto has = [&](const std::string &text) { return json.find(text) != std::string::npos; };
    MHF_CHECK(json.starts_with(R"({"schema":4,"game":"mhf1","disc":"TEST","languages":["en","fr","de","it","es"],)"));

    // Items and icons.
    MHF_CHECK(has(R"("id":1,"name":)" + all("Potion") + R"(,"description":)" + all("x") + R"(,"rarity":4,"maxCarry":10,"type":1,"icon":2,"iconColor":1,"buy":66,"sell":7,"iconSprite":0})"));
    MHF_CHECK(has(R"("itemIcons":{"size":24,"columns":16,"count":2,"sheet":"data:image/png;base64,AQID"})"));
    MHF_CHECK(has(R"("weaponIcons":{"size":24,"columns":7,"count":49,)"));
    MHF_CHECK(has(R"("rarityColors":["#112233","#112233","#112233","#112233","#112233","#112233","#445566"])"));

    // Weapons: the repeated record is one weapon, and an upgrade to it is one to the first; a recipe for 999 is no weapon's.
    MHF_CHECK(has(R"("uid":"blade-1","id":1,"kind":"blade","class":2,"className":)" + all("Hammer") + R"(,"name":)" + all("Maul")));
    MHF_CHECK(has(R"("rarity":2,"price":500,"rawAttack":100,"attack":520,"defense":5,"iconSprite":15,"element":{"type":"thunder","value":150,)"));
    MHF_CHECK(has(R"("status":{"type":"poison","value":80,)"));
    MHF_CHECK(has(R"("sharpness":{"max":200,"bar":[40,60,80,20,0,0],"barPlus1":[40,60,80,70,0,0]},"upgradeFrom":[],"upgradeInto":[2],"upgradeMaterials":[{"item":1,"quantity":5}],"create":[[{"item":3,"quantity":4}]]})"));
    MHF_CHECK(has(R"("upgradeFrom":[1],"upgradeInto":[],"upgradeMaterials":[],"create":[]})") && !has(R"("uid":"blade-3")"));
    MHF_CHECK(has(R"("uid":"gun-1","id":1,"kind":"gun","class":2,)") && has(R"("rawAttack":90,"attack":468,)"));

    // Armor, skills, combinations, shops, the farm.
    MHF_CHECK(has(R"("male":true,"female":false,"blademaster":true,"gunner":false,"rarity":3,"price":0,"defense":9,"resistances":{"fire":1,"water":-1,"thunder":0,"dragon":4},"skills":[{"tree":3,"points":5},{"tree":2,"points":-2}],"create":[[{"item":1,"quantity":2}]]})"));
    MHF_CHECK(has(R"("skills":[{"points":15,"skill":2},{"points":10,"skill":1},{"points":-10,"skill":8}]})"));
    MHF_CHECK(has(R"({"number":1,"a":1,"b":3,"result":2,"rate":90,"min":2,"max":4})"));
    MHF_CHECK(has(R"({"id":"store","stock":[[1,3],[1,3],[1,3],[1,3],[1,3]]})") && has(R"({"id":"store_87","stock":[[1,3]]})"));
    MHF_CHECK(has(R"({"id":"peddler","stock":[[1,3],[1,3],[1,3],[1,3]]})"));
    MHF_CHECK(has(R"("farm":{"mining":[[1,2,3],[1,2,3],[1,2,3]],"bugs":[[5],[5],[5]],"fishing":[6,7],"fields":{"any":[6,7],"seeds":[{"seed":157,"items":[6,7]},{"seed":158,"items":[6,7]}]}})"));

    // Monsters and quests: the list's text comes first, a quest without a list is read from its own file.
    MHF_CHECK(has(R"("monsters":[{"id":1,"name":)" + all("Rathian") + R"(,"icon":1,"weakness":["water","thunder"]},{"id":2,)"));
    MHF_CHECK(has(R"("monsterIcons":{"size":51,"columns":5,"count":28,"unknown":19,"sheet":"data:image/png;base64,AQID"})"));
    const auto quests = json.substr(json.find(R"("quests":)"));
    MHF_CHECK(quests.starts_with(R"("quests":[{"id":11,"file":9,"level":1,"keyQuest":false,"fee":100,"reward":900,"minutes":50,"map":2,"mapName":)" + all("Hills") +
                                 R"(,"text":{"en":{"name":"A0","goal":"A1","description":"A3"},"fr":)"));
    MHF_CHECK(has(R"({"id":20001,"file":11,"level":1,"keyQuest":true,)") && !has(R"({"id":11,"file":10,)"));
    MHF_CHECK(has(R"("questRewards":[{"id":11,"column":0,"lists":[{"additional":false,"items":[[1,80,1],[3,20,2]]},{"additional":true,"condition":"part","items":[[2,100,1]]}]},{"id":20001,"column":3,)"));
    MHF_CHECK(has(R"("questMonsters":[{"id":11,"monsters":[1]},)"));
    MHF_CHECK(has(R"("gathering":[{"map":2,"mapName":)" + all("Hills") + R"(,"rank":"low","items":[1,3]}])"));
    MHF_CHECK(has(R"("monsterDrops":[{"monster":1,"carve":[[[1,60],[3,40]],null,null,null,null,null],"tail":[[[2,100]],null,null,null,null,null]},{"monster":2,)"));

    // Without a PNG encoder there are no icons.
    MHF_CHECK(game.run(false).find("Icons") == std::string::npos);
    MHF_CHECK(decode_icons(Data(64)).rgba.empty());

    // Damaged data is an error, never a wrong wiki.
    { Game g; g.files[5].resize(100); MHF_CHECK(g.fails()); }
    { Game g; g.exe[Game::at(g.layout.items) + 21] = 9; MHF_CHECK(g.fails()); }
    { Game g; g.exe.resize(0x2000); MHF_CHECK(g.fails()); }
    { Game g; put16(g.exe, Game::at(g.layout.armor_recipes) + 4, 700); MHF_CHECK(g.fails()); }
    { Game g; put16(g.exe, Game::at(g.layout.weapon_upgrades) + 36, 439); MHF_CHECK(g.fails()); }
    { Game g; g.exe[Game::at(g.layout.skill_activations) + 3] = 250; MHF_CHECK(g.fails()); }
    { Game g; g.exe[Game::at(g.layout.combo_index) + 6] = 0; MHF_CHECK(g.fails()); }        // a combination without a record
    { Game g; put32(g.lobby, 0x204, 2000); MHF_CHECK(g.fails()); }
    { Game g; put32(g.exe, Game::at(g.layout.key_quests_village) + 8, 0x100); MHF_CHECK(g.fails()); } // a list outside the executable
    { Game g; put32(g.quest, 0x100, 0x100); MHF_CHECK(g.fails()); }                          // a pointer outside the overlay
    { Game g; put16(g.quest, 0x1500, 672); MHF_CHECK(g.fails()); }
    { Game g; put32(g.files[9], 0x10 + 0x18, 0xFFFFFFF0); MHF_CHECK(g.fails()); }
    { Game g; g.files[10][0x36] = 9; MHF_CHECK(g.fails()); }
    { Game g; g.files[10].resize(0x3D0); MHF_CHECK(g.fails()); }                             // a quest cut in its monsters
    { Game g; put16(g.files[11], 0x342, 700); MHF_CHECK(g.fails()); }
    { Game g; g.files.erase(10); MHF_CHECK(g.fails()); }
    return mhf::test::finish("test_mhf1_wiki");
}
