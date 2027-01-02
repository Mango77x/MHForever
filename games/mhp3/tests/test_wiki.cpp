// Tests Portable 3rd's wiki reader with synthetic files laid out as the game's (no game data).

#include "wiki.hpp"

#include "../../mhfu/wiki/wiki_extract.hpp"
#include "check.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mhf::mhp3::wiki;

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

struct Game {
    Layout layout;
    Data exe = Data(0x80000), lobby = Data(0x1000), quest = Data(0x8000);
    std::map<std::uint32_t, Data> files;

    Game() {
        std::uint32_t next = kExe + 0x100;
        const auto room = [&](std::uint32_t size) { const auto at = next; next += (size + 15) & ~15u; return at; };
        layout.items = room(979 * 20);
        layout.armor = room(1136 * 40);
        layout.ranged_weapons = room(216 * 80);
        layout.blade_weapons = room(783 * 28);
        layout.descriptions = room(5000);
        layout.weapon_upgrades = room(18 * 4);
        const auto upgrades = room(97 * 36);
        for (std::uint32_t k = 0; k < 18; ++k) put32(exe, at(layout.weapon_upgrades) + 4 * k, upgrades);
        for (auto *table : {&layout.weapon_recipes, &layout.armor_recipes, &layout.decoration_recipes}) {
            *table = room(36 * 4);
            exe[at(*table) + 36] = 0xFF; // one recipe each
        }
        layout.decorations = room(165 * 9);
        layout.skill_activations = room(7 * 4);
        layout.sharpness_bars = room(12);
        layout.combo_list = room(117 * 4);
        layout.combo_index = room(979 * 2);
        layout.combo_records = room(10);
        layout.combo_rates = room(8);
        layout.combo_most = room(8);
        layout.combo_least = room(32);
        layout.item_icon_sprites = room(64 * 4);
        layout.weapon_icon_sprites = room(13 * 4);
        layout.sprites = room(8);
        layout.rarity_colors = room(7 * 4);
        layout.color_palettes = room(31 * 4);
        layout.quest_moduli = room(16);
        layout.quest_multipliers = room(16);
        layout.quest_salt = room(16);

        // Items: 2 a potion used in the field, 3 ammunition, 4 a decoration (index 1).
        put(exe, at(layout.items) + 40, {0, 1, 10, 8, 0, 0});
        put32(exe, at(layout.items) + 48, 66), put32(exe, at(layout.items) + 52, 7);
        put(exe, at(layout.items) + 60, {1, 0, 99});
        put(exe, at(layout.items) + 80, {3, 3, 99});
        put16(exe, at(layout.items) + 96, 1);
        put(exe, at(layout.decorations) + 9, {2, 3, 5, 2, 0xFF});

        // Switch axe 1 (the first blade class): 150, an exhaust phial with a hidden status; it becomes switch axe 2.
        const auto axe = at(layout.blade_weapons) + 28;
        put(exe, axe, {0, 0, 1, 0, 100, 0, 0, 0, 0, 1, 150, 0, 5, 0xF6, 4, 20, 1, 0xE8, 2, 4});
        put16(exe, at(upgrades) + 36 + 16, 2);
        put16(exe, at(upgrades) + 72, 2), put16(exe, at(upgrades) + 74, 3); // number 2 of any class: made with 3 of item 2
        // Bow 1: 90, ice 110.
        put(exe, at(layout.ranged_weapons) + 80, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 90, 0, 0, 3, 1, 0, 5, 11});
        // Arms 1: both genders, blademaster; one skill.
        put(exe, at(layout.armor) + 40, {0, 0, 0, 0, 7, 0, 0, 0, 50, 0, 0, 0, 9, 0xFF, 0, 0, 0, 4, 1});
        put(exe, at(layout.armor) + 40 + 28, {3, 0xFE});
        // The description of switch axe 1: its table comes after the five of armor and the three of ranged weapons.
        const std::uint32_t before = 440 + 428 + 428 + 468 + 512 + 164 + 136 + 136;
        put16(exe, at(layout.descriptions) + before + 2, 1);

        for (std::uint32_t k = 0; k < 6; ++k) put16(exe, at(layout.sharpness_bars) + 2 * k, std::vector<std::uint32_t>{40, 100, 180, 300, 370, 400}[k]);
        put16(exe, at(layout.weapon_recipes), 13), put16(exe, at(layout.weapon_recipes) + 2, 1); // switch axe 1
        put16(exe, at(layout.weapon_recipes) + 4, 3), put16(exe, at(layout.weapon_recipes) + 6, 5);
        put16(exe, at(layout.armor_recipes), 0x101), put16(exe, at(layout.armor_recipes) + 2, 1); // arms 1; the second byte is not the kind's
        put16(exe, at(layout.armor_recipes) + 4, 2), put16(exe, at(layout.armor_recipes) + 6, 1);
        put16(exe, at(layout.decoration_recipes) + 2, 4);
        put16(exe, at(layout.decoration_recipes) + 4, 2), put16(exe, at(layout.decoration_recipes) + 6, 7);
        put(exe, at(layout.skill_activations), {3, 0, 9, 8, 1, 2, 2, 0xFF});

        // Every combination is 3 + 2, recorded under item 3: item 1, 2 to 4 of it at 90%.
        for (std::uint32_t k = 0; k < 117; ++k) put16(exe, at(layout.combo_list) + 4 * k, 2), put16(exe, at(layout.combo_list) + 4 * k + 2, 3);
        exe[at(layout.combo_index) + 6] = 1;
        put(exe, at(layout.combo_records), {2, 0, 1, 0, 1, 1});
        put(exe, at(layout.combo_rates), {100, 90});
        put(exe, at(layout.combo_most), {1, 4});
        const auto least = room(8);
        exe[at(least)] = 1, exe[at(least) + 4] = 2;
        put32(exe, at(layout.combo_least), least), put32(exe, at(layout.combo_least) + 4, least + 4);

        put(exe, at(layout.sprites), {0, 0, 0, 0, 24, 0, 24, 0});
        for (std::uint32_t r = 0; r < 7; ++r) put32(exe, at(layout.rarity_colors) + 4 * r, 1);
        put32(exe, at(layout.color_palettes) + 4, 1);

        // Shops: the same list at each stage.
        layout.lobby = {1, kLobby}, layout.shop_village = kLobby + 0x100, layout.shop_guild = kLobby + 0x100;
        for (std::uint32_t s = 0; s < 8; ++s) put32(lobby, 0x100 + 4 * s, kLobby + 0x200);
        put16(lobby, 0x200, 2), put16(lobby, 0x202, 3), put16(lobby, 0x204, 0xFFFF);

        // Monster 1: a body and a tail carve, a third one that is not named, a capture reward and a part's. Monster 2: a
        // last slot under a condition of its own.
        layout.quest = {2, kQuest};
        layout.reward_first = kQuest + 0x100, layout.reward_lists = kQuest + 0x300, layout.carve_columns = kQuest + 0xC00;
        layout.monster_carves = kQuest + 0xD00, layout.shiny_drops = kQuest + 0x1000;
        for (std::uint32_t m = 0; m < 75; ++m) put32(quest, 0x100 + 4 * m, 0xFFFFFFFF);
        put32(quest, 0x104, 0), put32(quest, 0x108, 8), put32(quest, 0x10C, 16); // monster 3 only ends monster 2's slots
        const auto rewards = [&](std::uint32_t o, int item) { put(quest, o, {100, 0, item, 0, 2, 0, 0xFF, 0xFF}); return kQuest + o; };
        put32(quest, 0x300 + 4, rewards(0x1200, 2));  // slot 0, low rank
        put32(quest, 0x300 + 24, rewards(0x1210, 3)); // slot 1, high rank
        put32(quest, 0x300 + 36, rewards(0x1220, 2)), put32(quest, 0x300 + 52, rewards(0x1230, 3)); // monster 2: slots 0 and 1
        for (std::uint32_t c = 0; c < 3; ++c) put32(quest, 0xC00 + 4 * c, kQuest + 0x2000 + 0x800 * c);
        put32(quest, 0xD04, kQuest + 0xFD0); // three records, up to the shiny drops' table
        put16(quest, 0xFD0, 1), put16(quest, 0xFE0, 69), put16(quest, 0xFF0, 219);
        put(quest, 0x1240, {60, 1, 2, 0, 40, 1, 3, 0, 0xFF});
        put(quest, 0x1250, {100, 1, 4, 0, 0xFF});
        put32(quest, 0x2800 + 4, kQuest + 0x1240), put32(quest, 0x2800 + 4 * 69, kQuest + 0x1250), put32(quest, 0x2800 + 4 * 219, kQuest + 0x1250);

        // Monster 1's own overlay: a part, then what is not one.
        files[5227].resize(0x19B00);
        put(files[5227], 0x19A18, {90, 80, 70, 0, 15, 15, 20, 35, 100, 100, 1, 0, 0, 255, 200, 0, 0, 0, 0, 0});

        // The texts.
        layout.text = 3;
        std::vector<std::vector<std::string>> tables(49);
        tables[0].resize(1300, "x");
        tables[0][384] = "Ra~C03th~C00ian";
        tables[0][577] = "Switch Axe", tables[0][741] = "Exhaust Phial", tables[0][892] = "Peaks";
        tables[1].resize(979, "Item");
        tables[1][2] = "Potion";
        tables[2].resize(979, "Text");
        tables[17] = {"-", "Axe", "Axe+"}, tables[18] = {"none", "An axe."};
        files[3] = make_text(tables);

        // The icons: 32 x 24, colour 15 of two palettes everywhere.
        layout.icons = 4;
        Data icons(48 + 16 * 24, 0xFF);
        const std::string magic = ".TMH0.14";
        std::copy(magic.begin(), magic.end(), icons.begin());
        put32(icons, 8, 1), put32(icons, 40, 4), put16(icons, 44, 32), put16(icons, 46, 24);
        const auto palette = icons.size();
        put32(icons, palette + 8, 3), put32(icons, palette + 12, 32);
        icons.resize(palette + 16 + 32 * 4);
        put32(icons, palette + 16 + 31 * 4, 0xFF332211);
        // Two images the reader does not use, then the monsters': 352 x 352, 64 palettes.
        put32(icons, 8, 4), put32(icons, 16, static_cast<std::uint32_t>(icons.size() - 16));
        for (int k = 0; k < 2; ++k) {
            const auto at = icons.size();
            icons.resize(at + 32);
            put32(icons, at, 32);
        }
        const auto monsters = icons.size();
        icons.resize(monsters + 32 + 176 * 352 + 16 + 1024 * 4);
        put32(icons, monsters, static_cast<std::uint32_t>(icons.size() - monsters)), put32(icons, monsters + 24, 4);
        put16(icons, monsters + 28, 352), put16(icons, monsters + 30, 352);
        put32(icons, monsters + 32 + 176 * 352 + 8, 3), put32(icons, monsters + 32 + 176 * 352 + 12, 1024);
        files[4] = icons;

        // A quest's text, listed twice.
        layout.quest_files_first = 5, layout.quest_files_last = 6;
        Data q(0x200);
        put32(q, 0, 4);
        put32(q, 8, 100), put32(q, 12, 900), put32(q, 0x14, 90000), put32(q, 0x1C, 0x60);
        put16(q, 0x20, 10601), q[0x22] = 6, q[0x24] = 12, q[0x2C] = 1, put16(q, 0x30, 1), put16(q, 0x32, 2);
        put32(q, 0x60, 0x70);
        for (std::uint32_t f = 0; f < 6; ++f) put32(q, 0x70 + 4 * f, 0x100);
        put(q, 0x100, {'H', 'u', 'n', 't', 0});
        files[5] = q, files[6] = q;

        // The quest's own data, with a file that is something else before it.
        layout.quest_data_first = 7, layout.quest_data_last = 8;
        files[7] = Data(0x200, 0x5A);
        for (std::uint32_t k = 0; k < 4; ++k) put32(exe, at(layout.quest_moduli) + 4 * k, 65000 + k), put32(exe, at(layout.quest_multipliers) + 4 * k, 300 + k);
        Data d(0x200);
        put32(d, 0, 0x94);
        put(d, 4, {'v', '0', '0', '5'});
        put32(d, 0x1C, 0xC0), put32(d, 0x20, 0x100), put32(d, 0x60, 0x180);
        d[0x91] = 2;
        put16(d, 0x94 + 0x1C, 10601), d[0x94 + 0x20] = 12;
        put(d, 0xC0, {0, 0x80}), put32(d, 0xC8, 0xE8);
        put(d, 0xCC, {2, 0x80}), put32(d, 0xD4, 0xE8); // a kind that is left out
        put16(d, 0xD8, 0xFFFF);
        put(d, 0xE8, {100, 0, 2, 0, 3, 0, 0xFF, 0xFF});
        put32(d, 0x100, 1), put32(d, 0x10C, 0x120);
        put16(d, 0x120, 1), put16(d, 0x150, 0xFFFF);
        put32(d, 0x160, 0x1A0);                          // area 1's only point
        put(d, 0x1A0, {100, 1, 3, 0, 0xFF, 0xFF, 0xFF, 0xFF});
        put32(d, 0x184, 0x160);                          // area 0 has none
        put32(d, 0x188, 1);
        files[8] = encrypt(d);
    }
    static std::size_t at(std::uint32_t address) { return address - kExe; }
    Data key() const {
        Data key;
        for (const auto table : {layout.quest_multipliers, layout.quest_moduli, layout.quest_salt})
            key.insert(key.end(), exe.begin() + static_cast<std::ptrdiff_t>(at(table)), exe.begin() + static_cast<std::ptrdiff_t>(at(table) + 16));
        return key;
    }
    Data encrypt(const Data &block) const {
        const auto k = key();
        Data salted = block;
        salted.insert(salted.end(), k.begin() + 32, k.end());
        const auto digest = mhf::mhfu::wiki::sha1(salted);
        Data out{1, 2, 3, 4, 5, 6, 7, 8};
        put32(out, 8, static_cast<std::uint32_t>(block.size()));
        out.insert(out.end(), digest.begin(), digest.end());
        out.insert(out.end(), block.begin(), block.end());
        mhf::mhfu::wiki::quest_cipher(out, k);
        return out;
    }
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

} // namespace

int main() {
    Game game;
    const auto json = game.run();
    const auto has = [&](const char *text) { return json.find(text) != std::string::npos; };
    MHF_CHECK(json.starts_with(R"({"schema":4,"game":"mhp3","disc":"TEST","languages":["en"],)"));

    // Items, their types and icons.
    MHF_CHECK(has(R"("id":2,"name":{"en":"Potion"},"description":{"en":"Text"},"rarity":2,"maxCarry":10,"type":1,"icon":0,"iconColor":0,"buy":66,"sell":7,"iconSprite":0})"));
    MHF_CHECK(has(R"("rarity":1,"maxCarry":99,"type":2)"));
    MHF_CHECK(has(R"("itemIcons":{"size":24,"columns":16,"count":1,"sheet":"data:image/png;base64,AQID"})"));

    // A switch axe: its phial, the hidden status left out, its upgrade, its recipe, its description.
    MHF_CHECK(has(R"("uid":"w8-1","id":8001,"kind":"blade","class":8,"className":{"en":"Switch Axe"},"name":{"en":"Axe"},"description":{"en":"An axe."},"rarity":2,"price":100,"rawAttack":150,"attack":150,"defense":5,"affinity":-10,"slots":2,"iconSprite":57,"element":{"type":"dragon","value":200,"name":{"en":"x"}},"status":null)"));
    MHF_CHECK(has(R"("sharpness":{"max":200,"bar":[40,60,80,20,0,0],"barPlus1":[40,60,80,70,0,0]},"phial":{"en":"Exhaust Phial"},"upgradeFrom":[],"upgradeInto":[8002],"upgradeMaterials":[],"create":[[{"item":3,"quantity":5}]]})"));
    MHF_CHECK(has(R"("upgradeFrom":[8001],"upgradeInto":[],"upgradeMaterials":[{"item":2,"quantity":3}],"create":[]})"));
    MHF_CHECK(has(R"("uid":"w10-1","id":10001,"kind":"gun","class":10)"));
    MHF_CHECK(has(R"("element":{"type":"ice","value":110,)"));
    MHF_CHECK(has(R"("rarityColors":["#112233",)"));

    // Armor, skills, decorations, combinations, shops.
    MHF_CHECK(has(R"("male":true,"female":true,"blademaster":true,"gunner":false,"rarity":1,"price":50,"defense":9,"slots":1,"resistances":{"fire":-1,"water":0,"thunder":0,"dragon":0,"ice":4},"skills":[{"tree":3,"points":-2}],"create":[[{"item":2,"quantity":1}]]})"));
    MHF_CHECK(has(R"("skills":[{"points":15,"skill":2},{"points":10,"skill":1},{"points":-10,"skill":8},{"points":-15,"skill":9}]})"));
    MHF_CHECK(has(R"("decorations":[{"item":4,"slots":2,"skills":[{"tree":3,"points":5},{"tree":2,"points":-1}],"create":[[{"item":2,"quantity":7}]]}])"));
    MHF_CHECK(has(R"({"number":1,"a":2,"b":3,"result":1,"rate":90,"min":2,"max":4})"));
    MHF_CHECK(has(R"({"id":"village","stock":[[2,3],[2,3],)"));

    // Monsters and quests: the quest is listed once, its data is read.
    const auto monsters = json.substr(json.find(R"("monsters":[{)"), json.find(R"("quests":)") - json.find(R"("monsters":[{)"));
    MHF_CHECK(monsters.starts_with(R"("monsters":[{"id":1,"name":{"en":"Rathian"},"icon":0,"weakness":["dragon"]},)") && monsters.find(R"({"id":35,)") == std::string::npos && monsters.find(R"({"id":74,)") == std::string::npos);
    const auto quests = json.substr(json.find(R"("quests":)"));
    MHF_CHECK(quests.starts_with(R"("quests":[{"id":10601,"file":5,"level":6,"keyQuest":false,"fee":100,"reward":900,"minutes":50,"map":12,"mapName":{"en":"Peaks"},"target":{"kind":"monster","id":1,"count":2},"text":{"en":{"name":"Hunt",)"));
    MHF_CHECK(!has(R"("file":6)"));
    {
        Game g;
        put32(g.files[5], 8 - 4, (1u << 14) | 1u); // the quest's first word: bit 14 a key quest, bit 13 an urgent one
        MHF_CHECK(g.run().find(R"("id":10601,"file":5,"level":6,"keyQuest":true,)") != std::string::npos);
        put32(g.files[5], 8 - 4, (1u << 13) | 1u);
        MHF_CHECK(g.run().find(R"("keyQuest":false)") != std::string::npos);
    }
    MHF_CHECK(has(R"("questRewards":[{"id":10601,"column":2,"lists":[{"additional":false,"items":[[2,100,3]]}]}])"));
    MHF_CHECK(has(R"("questMonsters":[{"id":10601,"monsters":[1]}])"));
    MHF_CHECK(has(R"("gathering":[{"map":12,"mapName":{"en":"Peaks"},"rank":"high","items":[3]}])"));

    // Drops: what is not named, and a slot with a condition of its own, are left out.
    MHF_CHECK(has(R"("monsterDrops":[{"monster":1,"carve":[null,[[2,60,1],[3,40,1]],null],"tail":[null,[[4,100,1]],null],"rewards":[{"capture":true,"lists":[null,[[2,100,2]],null]},{"part":1,"lists":[null,null,[[3,100,2]]]}]},{"monster":2,"rewards":[{"capture":true,"lists":[null,[[2,100,2]],null]}]},{"monster":3,"rewards":[]}])"));

    MHF_CHECK(has(R"("monsterIcons":{"size":42,"columns":8,"count":61,"unknown":60,"sheet":"data:image/png;base64,AQID"})"));
    MHF_CHECK(decode_icons(game.files[4], 3).width == 352 && decode_icons(game.files[4], 4).pixels.empty());
    // Without a PNG encoder there are no icons; a Japanese text is known by its letters.
    MHF_CHECK(game.run(false).find("Icons") == std::string::npos);
    MHF_CHECK(decode_icons(Data(64)).pixels.empty());
    {
        Game ja;
        std::vector<std::vector<std::string>> tables(49);
        tables[0].resize(1300, "x"), tables[1].resize(979, "\xE8\x96\xAC"), tables[2].resize(979);
        ja.files[3] = make_text(tables);
        MHF_CHECK(ja.run().find(R"("languages":["ja"])") != std::string::npos);
    }

    // Damaged data is an error, never a wrong wiki.
    { Game g; g.files[8][0x60] ^= 1; MHF_CHECK(g.fails()); }                        // a quest that does not match its SHA-1
    { Game g; put16(g.lobby, 0x204, 5), put16(g.lobby, 0x206, 2000); MHF_CHECK(g.fails()); }
    { Game g; put32(g.quest, 0xC04, 0x100); MHF_CHECK(g.fails()); }                  // a pointer outside the overlay
    { Game g; g.exe[Game::at(g.layout.items) + 20] = 9; MHF_CHECK(g.fails()); }
    { Game g; g.files[3].resize(100); MHF_CHECK(g.fails()); }
    { Game g; put32(g.files[5], 0, 0x1F0), put32(g.files[5], 4, 0x1F0); g.files[6].clear(); MHF_CHECK(g.fails()); }
    return mhf::test::finish("test_mhp3_wiki");
}
