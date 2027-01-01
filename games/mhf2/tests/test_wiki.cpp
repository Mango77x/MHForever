// Tests Freedom 2's wiki format with synthetic files laid out as the game's (no game data).

#include "wiki.hpp"

#include "check.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mhf::mhf2::wiki;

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

// A TMH container of one 4-bit image, 128x128, every pixel colour 2.
Data make_icons() {
    Data d(16 + 32 + 128 * 128 / 2 + 16 + 64);
    const std::string magic = ".TMH0.14";
    std::copy(magic.begin(), magic.end(), d.begin());
    put32(d, 8, 1);
    put32(d, 16, static_cast<std::uint32_t>(d.size() - 16));
    put32(d, 40, 4), put32(d, 44, 128 | 128 << 16);
    std::fill(d.begin() + 48, d.begin() + 48 + 128 * 64, std::uint8_t{0x22});
    d[48] = 0x12; // the first pixel is colour 2 (the low half), the second colour 1
    const std::size_t palette = 48 + 128 * 64;
    put32(d, palette + 8, 3), put32(d, palette + 12, 16);
    put32(d, palette + 16 + 4, 0xFF0000FFu), put32(d, palette + 16 + 8, 0xFFFFFFFFu);
    return d;
}

constexpr std::uint32_t kExe = 0x08900000, kLobby = 0x09900000, kSub = 0x09A00000;

struct Game {
    Layout layout;
    Data exe = Data(0x40000), lobby = Data(0x100), sub = Data(0x3000), quest = Data(0x200);
    std::map<std::uint32_t, Data> files;

    static std::size_t at(std::uint32_t address) { return address - kExe; }

    Game() {
        layout.format = format();
        const auto &f = layout.format;
        std::uint32_t next = kExe;
        const auto room = [&](std::uint32_t size) { const auto a = next; next += (size + 15) & ~15u; return a; };
        layout.items = room(f.items * 24);
        layout.blade_weapons = room(f.blades * 24);
        layout.gun_weapons = room(f.guns * f.gun_size);
        layout.weapon_model_classes = room(16);
        layout.attack_multipliers = room(44);
        layout.sharpness_bars = room(44);
        layout.armor = room(1558 * f.armor_size);
        layout.decorations = room(f.decorations * 16);
        layout.skill_activations = room(48);
        for (std::size_t k = 0; k < 7; ++k) {
            layout.create_recipes[k] = room(f.recipes[k] * f.recipe_size);
            constexpr std::array<std::uint8_t, 7> kTypes{1, 2, 3, 4, 0, 5, 6};
            for (std::uint32_t r = 0; r < f.recipes[k]; ++r) exe[at(*layout.create_recipes[k]) + r * f.recipe_size + 2] = kTypes[k];
        }
        layout.decoration_recipes = room(f.decoration_recipes * f.recipe_size);
        layout.weapon_upgrades = room((f.blades + f.guns) * f.upgrade_size);
        layout.combo_list = room(f.combos * 4);
        layout.combo_index = room(f.items * 2);
        layout.combo_records = room(16);
        layout.combo_rates = room(8);
        const auto bar = room(12);
        layout.capture_draws = room(4), layout.break_draws = room(4);

        // Item 3 is decoration 1; blademaster weapon 1 is a great sword that becomes weapon 2, gunner weapon 1 a bow.
        put(exe, at(*layout.items) + 2 * 24, {0, 1, 1, 10});
        exe[at(*layout.items) + 3 * 24 + 5] = 0x2B, put16(exe, at(*layout.items) + 3 * 24 + 0x16, 1);
        put(exe, at(*layout.weapon_model_classes), {0, 10});
        put32(exe, at(*layout.attack_multipliers), 480), put32(exe, at(*layout.attack_multipliers) + 40, 120);
        for (std::uint32_t c = 0; c < 11; ++c) put32(exe, at(*layout.sharpness_bars) + 4 * c, bar);
        for (std::uint32_t k = 0; k < 6; ++k) put16(exe, at(bar) + 2 * k, 60 * (k + 1));
        for (const std::uint32_t id : {1u, 2u}) put(exe, at(*layout.blade_weapons) + 24 * id, {0, 0, 1, 0, 100, 0, 0, 0, 0, 5, 50, 0, 4, 0xF6, 1, 20, 0, 0, 3});
        put(exe, at(*layout.gun_weapons) + 24, {1, 0, 2, 0, 200, 0, 0, 0, 80, 0, 5, 0, 1, 0xFB, 9, 9, 5, 6});
        const auto up = at(*layout.weapon_upgrades);
        put16(exe, up + 24 + 12, 2);                      // weapon 1: its first next weapon is after three materials
        put16(exe, up + 48, 2), put16(exe, up + 50, 7);   // weapon 2 is made from it with 7 of item 2
        const auto blade = at(*layout.create_recipes[5]); // weapon 1 is created with 4 of item 2
        put16(exe, blade + 4, 1), put16(exe, blade + 6, 2), put16(exe, blade + 8, 4);

        // Chest 1 (the second table): rarity 4, price 300, defense 9, resistances, 2 slots, one skill.
        put(exe, at(*layout.armor) + (327 + 1) * 32, {0, 0, 7, 3, 44, 1, 0, 0, 9, 1, 0, 0xFF, 0, 2, 2, 0, 0, 0, 0, 0, 0, 0, 5, 3});
        put(exe, at(*layout.decorations) + 16, {1, 0, 0, 0, 0, 0, 0, 0, 5, 2, 6, 0xFF});
        const auto deco = at(*layout.decoration_recipes);
        put16(exe, deco + 6, 3), put16(exe, deco + 8, 2), put16(exe, deco + 10, 6);
        // Tree 5 has its own points: 25 and 10, -10.
        put(exe, at(*layout.skill_activations), {5, 0, 0xE7, 0, 0xF1, 0, 0xF6, 9, 10, 7, 15, 7, 25, 8});
        exe[at(*layout.skill_activations) + 16] = 0xFF;

        for (std::uint32_t k = 0; k < f.combos; ++k) put16(exe, at(*layout.combo_list) + 4 * k, 1), put16(exe, at(*layout.combo_list) + 4 * k + 2, 2);
        put(exe, at(*layout.combo_index) + 2, {1, 1});
        put(exe, at(*layout.combo_records) + 8, {2, 0, 3, 0, 1, 0, 0, 1}); // the second record of 8 bytes
        put(exe, at(*layout.combo_rates), {100, 95});
        put(exe, at(*layout.capture_draws), {32, 32, 22, 0}), put(exe, at(*layout.break_draws), {32});

        // A shop; a Mining Point stage of two spots, an Insect Thicket stage, the boat's tiers (tier 9 has its own list).
        layout.lobby_overlay = Layout::Overlay{60, kLobby}, layout.farm_overlay = Layout::Overlay{65, kSub};
        layout.shops = {{"village", kLobby, 1}};
        put32(lobby, 0, kLobby + 0x10), put16(lobby, 0x10, 2), put16(lobby, 0x12, 0xFFFF);
        layout.farm_mining_spots = {{kSub, kSub + 0x10}};
        put(sub, 0x00, {1, 0, 60, 1, 2, 0, 40, 1}), put(sub, 0x10, {2, 0, 50, 1, 3, 0, 50, 1});
        layout.farm_bugs = {kSub + 0x20};
        put(sub, 0x20, {1, 0, 0, 0, 9, 5, 2, 0, 0, 0, 0, 5}); // item 1 at the last weight; item 2 has only a quantity
        layout.farm_trenya = kSub + 0x40;
        put(sub, 0x30, {1, 0, 1, 100}), put(sub, 0x38, {2, 0, 1, 100});
        for (std::uint32_t k = 0; k < 66; ++k) put32(sub, 0x40 + 4 * k, kSub + (k == 9 ? 0x38 : 0x30));

        // Drops: monster 1's body at low rank, its tail at high rank, a capture reward.
        layout.carve_lists = kSub + 0x200, layout.carve_list_count = 1, layout.reward_lists = kSub + 0x210, layout.reward_list_count = 1;
        put32(sub, 0x200, kSub + 0x220), put32(sub, 0x210, kSub + 0x230);
        put16(sub, 0x220, 100), put16(sub, 0x222, 2), put16(sub, 0x224, 0xFFFF);
        put16(sub, 0x230, 100), put16(sub, 0x232, 3), put16(sub, 0x234, 2), put16(sub, 0x236, 0xFFFF);
        layout.reward_descriptors = kSub + 0x240;
        put(sub, 0x240, {1, 0x80, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
        layout.drop_rows = kSub + 0x300;
        std::fill(sub.begin() + 0x300, sub.begin() + 0x300 + 77 * 40, std::uint8_t{0xFF});
        put16(sub, 0x300 + 2, 0), put16(sub, 0x300 + 10 + 4, 0);

        // A quest's data, as it is on the disc: "MHP2", then the offsets.
        put(quest, 0, {'M', 'H', 'P', '2'});
        put32(quest, 4, 0x50), put32(quest, 0xC, 0x90), put32(quest, 0x18, 0xB0), put32(quest, 0x24, 0x88);
        quest[0x34] = 2;
        put16(quest, 0x50 + 0x18, 2001), quest[0x50 + 0x1C] = 2;
        put32(quest, 0x88, 0x40), put16(quest, 0x40, 100), put16(quest, 0x42, 1), put16(quest, 0x44, 0xFFFF);
        put(quest, 0x90, {0, 0x80}), put32(quest, 0x94, 0xA0), put16(quest, 0x98, 0xFFFF);
        put16(quest, 0xA0, 100), put16(quest, 0xA2, 2), put16(quest, 0xA4, 1), put16(quest, 0xA6, 0xFFFF);
        put32(quest, 0xB0, 1), put32(quest, 0xBC, 0xD0), put32(quest, 0xC0, 0);
        put16(quest, 0xD0, 1), put16(quest, 0xD0 + 0x3C, 0xFFFF);
        layout.quest_data_first = layout.quest_data_last = 9;

        std::vector<std::vector<std::string>> text(23);
        text[0].assign(1100, "x");
        text[0][f.text_monsters] = "NO DATA", text[0][f.text_monsters + 1] = "Rathian";
        text[0][f.text_weapon_classes] = "GreatSword", text[0][f.text_elements + 4] = "Ice", text[0][700] = "Hills";
        text[1] = {"-", "Herb", "Potion", "Jewel"}, text[2] = {"-", "a", "b", "c"};
        text[3] = {"-", "Sword", "Sword+"}, text[4] = {"-", "First.", "Second."};
        text[5] = {"-", "Bow"}, text[6] = {"-", "A bow."};
        text[9] = {"-", "Mail"}, text[10] = {"-", "Armor."};
        layout.texts = {{"en", 3}};
        files = {{3, make_text(text)}};
    }

    std::string run() {
        files[60] = lobby, files[65] = sub, files[9] = quest;
        Input input;
        input.disc_id = "TEST";
        input.read = [&](std::uint32_t address, std::span<std::uint8_t> out) {
            if (address < kExe || address - kExe + out.size() > exe.size()) return false;
            std::copy_n(exe.begin() + (address - kExe), out.size(), out.begin());
            return true;
        };
        input.file = [&](std::uint32_t file) { return files.contains(file) ? files.at(file) : Data{}; };
        return mhf::mhfu::wiki::extract(input, layout).json;
    }
    bool fails() {
        try {
            (void)run();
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
    MHF_CHECK(json.starts_with(R"({"schema":3,"game":"mhf2","disc":"TEST","languages":["en"],)"));

    // Weapons: the shorter records, three upgrade materials, six sharpness colours, a description by the weapon's own id.
    MHF_CHECK(has(R"("uid":"b1","id":1,"kind":"blade","class":0,"className":{"en":"GreatSword"},"name":{"en":"Sword"},"description":{"en":"First."},"rarity":2,"price":100,"rawAttack":50,"attack":240,"defense":4,"affinity":-10,"slots":3,"element":{"type":"fire","value":200,)"));
    MHF_CHECK(has(R"("sharpness":{"max":400,"bar":[60,60,60,60,60,60],"barPlus1":[60,60,60,60,60,60]},"upgradeFrom":[],"upgradeInto":[2],"upgradeMaterials":[],"create":[[{"item":2,"quantity":4}]]})"));
    MHF_CHECK(has(R"("upgradeFrom":[1],"upgradeInto":[],"upgradeMaterials":[{"item":2,"quantity":7}],"create":[]})"));
    MHF_CHECK(has(R"("rawAttack":80,"attack":96,"defense":5,"affinity":-5,"slots":1,"element":{"type":"ice","value":60,"name":{"en":"Ice"}})"));

    // Armor, skills with their own points, decorations, combinations.
    MHF_CHECK(has(R"("uid":"c1","id":1,"slot":"chest","name":{"en":"Mail"},"description":{"en":"Armor."},"male":true,"female":true,"blademaster":true,"gunner":false,"rarity":4,"price":300,"defense":9,"slots":2,"resistances":{"fire":1,"water":0,"thunder":-1,"dragon":0,"ice":2},"skills":[{"tree":5,"points":3}])"));
    MHF_CHECK(has(R"("skills":[{"points":25,"skill":8},{"points":10,"skill":7},{"points":-10,"skill":9}]})"));
    MHF_CHECK(has(R"("decorations":[{"item":3,"slots":1,"skills":[{"tree":5,"points":2},{"tree":6,"points":-1}],"materials":[{"item":2,"quantity":6}]}])"));
    MHF_CHECK(has(R"({"number":1,"a":1,"b":2,"result":3,"rate":95,"alchemy":true})"));

    // Shops and the farm: a Mining Point stage joins its spots; the boat's last kind of trip reaches tier 9.
    MHF_CHECK(has(R"("shops":[{"id":"village","stock":[[2]]}])"));
    MHF_CHECK(has(R"("farm":{"mining":[[1,2,3]],"bugs":[[1]],"trenya":[[[1],[1],[1],[1,2]],[[1],[1],[1],[1]],)"));

    // Monsters, quests and drops: five columns.
    MHF_CHECK(has(R"("monsters":[{"id":1,"name":{"en":"Rathian"}},)"));
    MHF_CHECK(has(R"("gathering":[{"map":2,"mapName":{"en":"Hills"},"rank":"high","items":[1]}],"questRewards":[{"id":2001,"column":2,"lists":[{"additional":false,"items":[[2,100,1]]}]}],"questMonsters":[{"id":2001,"monsters":[1]}])"));
    MHF_CHECK(has(R"("captureDraws":[32,32,22,0],"breakDraws":[32,0,0,0],"monsterDrops":[{"monster":1,"carve":[null,[[2,100]],null,null,null],"tail":[null,null,[[2,100]],null,null],"rewards":[{"capture":true,"lists":[null,[[3,100,2]],null,null,null]}]}])"));

    // Two quests of a list: the first is a key quest, the second an urgent one.
    {
        Game g;
        Data list(0xA0);
        put32(list, 0, 8), put32(list, 4, 0x38);
        put32(list, 8, (1u << 26) | 1u), put16(list, 8 + 0x18, 1001);
        put32(list, 0x38, (1u << 25) | 1u), put16(list, 0x38 + 0x18, 1002);
        g.files[10] = list;
        g.layout.quest_files_first = g.layout.quest_files_last = 10;
        const auto listed = g.run();
        MHF_CHECK(listed.find(R"("id":1001,"file":10,"level":0,"keyQuest":true,)") != std::string::npos);
        MHF_CHECK(listed.find(R"("id":1002,"file":10,"level":0,"keyQuest":false,)") != std::string::npos);
    }

    // A 4-bit icon image.
    const auto icons = make_icons();
    const auto image = mhf::mhfu::wiki::decode_icon_atlas(icons);
    MHF_CHECK(image && image->width == 128 && image->rgba[0] == 0xFFFFFFFFu && image->rgba[1] == 0xFF0000FFu && image->rgba[2] == 0xFFFFFFFFu);
    MHF_CHECK(!mhf::mhfu::wiki::decode_icon_atlas(std::span(icons).first(icons.size() - 8)));

    // Damaged data is an error: a quest file of another kind, a reward list past its table, a recipe of another kind.
    game.quest[0] = 'X';
    MHF_CHECK(game.fails());
    game.quest[0] = 'M', game.sub[0x244] = 9;
    MHF_CHECK(game.fails());
    game.sub[0x244] = 0, game.exe[Game::at(*game.layout.create_recipes[0]) + 2] = 9;
    MHF_CHECK(game.fails());
    return mhf::test::finish("test_mhf2_wiki");
}
