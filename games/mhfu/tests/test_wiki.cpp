// Tests the wiki extraction with synthetic files laid out as the game's (no game data).

#include "wiki_extract.hpp"

#include "check.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mhf::mhfu::wiki;

namespace {

void put32(std::vector<std::uint8_t> &v, std::size_t o, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v[o + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(x >> (8 * i));
}
void put16(std::vector<std::uint8_t> &v, std::size_t o, std::uint32_t x) {
    v[o] = static_cast<std::uint8_t>(x);
    v[o + 1] = static_cast<std::uint8_t>(x >> 8);
}

// A menu text resource: `tables` tables of strings.
std::vector<std::uint8_t> make_text(const std::vector<std::vector<std::string>> &tables) {
    std::vector<std::uint8_t> out(8 + 4 * tables.size());
    put32(out, 0, static_cast<std::uint32_t>(tables.size()));
    put32(out, 4, 8);
    for (std::size_t t = 0; t < tables.size(); ++t) {
        const auto base = out.size();
        put32(out, 8 + 4 * t, static_cast<std::uint32_t>(base));
        out.resize(base + 4 * (tables[t].size() + 1));
        std::size_t at = out.size();
        for (std::size_t i = 0; i < tables[t].size(); ++i) {
            put32(out, base + 4 * i, static_cast<std::uint32_t>(at - base));
            out.insert(out.end(), tables[t][i].begin(), tables[t][i].end());
            out.push_back(0);
            at = out.size();
        }
        put32(out, base + 4 * tables[t].size(), 0xFFFFFFFFu);
    }
    return out;
}

std::vector<std::vector<std::string>> text_tables(const std::string &potion) {
    std::vector<std::vector<std::string>> tables(23);
    tables[0].resize(1200, "x");
    tables[0][103] = "dummy";       // monster 0: left out
    tables[0][104] = "Ra~C03th~C00ian"; // monster 1, with markup
    tables[1] = {"-", "Herb", potion};
    tables[2] = {"-", "A herb.", "Heals \"a\" bit.\nMore."};
    return tables;
}

} // namespace

int main() {
    // Text parsing and markup.
    const auto en = make_text(text_tables("Potion"));
    const auto parsed = parse_text(en);
    MHF_CHECK(parsed.size() == 23);
    MHF_CHECK(parsed[1].size() == 3 && parsed[1][2] == "Potion");
    MHF_CHECK(clean_text("~C03Fire~C00 ~B10x") == "Fire x");
    MHF_CHECK(clean_text("~C3 ok~") == "~C3 ok~");
    MHF_CHECK(parse_text(std::vector<std::uint8_t>(4)).empty());

    // An ELF with one PT_LOAD segment at 0x08804000.
    std::vector<std::uint8_t> elf(0x34 + 32 + 0x100);
    elf[0] = 0x7F, elf[1] = 'E', elf[2] = 'L', elf[3] = 'F', elf[4] = 1;
    put32(elf, 0x1C, 0x34);
    put16(elf, 0x2C, 1);
    put32(elf, 0x34, 1);
    put32(elf, 0x34 + 4, 0x54);
    put32(elf, 0x34 + 8, 0x08804000);
    put32(elf, 0x34 + 16, 0x100);
    elf[0x54 + 0x10] = 0xAB;
    const ElfImage image(elf);
    std::uint8_t byte = 0;
    MHF_CHECK(image.read(0x08804010, {&byte, 1}) && byte == 0xAB);
    std::uint8_t two[2];
    MHF_CHECK(!image.read(0x088040FF, two));
    MHF_CHECK(!image.read(0x08803FFF, {&byte, 1}));
    bool threw = false;
    try {
        ElfImage bad(std::vector<std::uint8_t>(8));
    } catch (const std::runtime_error &) {
        threw = true;
    }
    MHF_CHECK(threw);

    // Items from a synthetic table: id 2 is a "Potion" at 66 / 7.
    constexpr std::uint32_t kBase = 0x08900000;
    std::vector<std::uint8_t> memory(1261 * 24);
    memory[2 * 24 + 2] = 0;  // rarity 1
    memory[2 * 24 + 3] = 10; // max carry
    memory[2 * 24 + 1] = 1;  // used in the field
    put32(memory, 2 * 24 + 0x0C, 66);
    put32(memory, 2 * 24 + 0x10, 7);
    const auto fr = make_text(text_tables("Potion FR"));
    Input input;
    input.disc_id = "TEST00000";
    input.read = [&](std::uint32_t address, std::span<std::uint8_t> out) {
        if (address < kBase || address - kBase + out.size() > memory.size()) return false;
        std::memcpy(out.data(), memory.data() + (address - kBase), out.size());
        return true;
    };
    input.file = [&](std::uint32_t file) { return file == 19 ? en : file == 20 ? fr : std::vector<std::uint8_t>{}; };
    Layout layout;
    layout.items = kBase;
    layout.texts = {{"en", 19}, {"fr", 20}};
    const auto result = extract(input, layout);
    const auto &json = result.json;
    MHF_CHECK(json.starts_with("{\"schema\":12,\"game\":\"mhfu\",\"disc\":\"TEST00000\",\"languages\":[\"en\",\"fr\"]"));
    MHF_CHECK(json.find("{\"id\":2,\"name\":{\"en\":\"Potion\",\"fr\":\"Potion FR\"}") != std::string::npos);
    MHF_CHECK(json.find("\"rarity\":1,\"maxCarry\":10,\"type\":1,") != std::string::npos);
    MHF_CHECK(json.find("\"buy\":66,\"sell\":7") != std::string::npos);
    MHF_CHECK(json.find("Heals \\\"a\\\" bit.\\nMore.") != std::string::npos); // escaped
    MHF_CHECK(json.find("\"monsters\":[{\"id\":1,\"name\":{\"en\":\"Rathian\"") != std::string::npos);
    MHF_CHECK(json.find("\"weapons\"") == std::string::npos); // not mapped: left out
    MHF_CHECK(result.summary.starts_with("items 1260, item icons 0"));
    MHF_CHECK(json.find("\"itemIcons\"") == std::string::npos); // not mapped: no icons

    // Quest-list flags: bit 26 is above the objective byte and must be exported as a JSON boolean.
    {
        std::vector<std::uint8_t> quests(4 + 0x30);
        put32(quests, 0, 4);
        put32(quests, 4, (1u << 26) | 3u);
        put16(quests, 4 + 0x18, 1000);
        auto quest_input = input;
        quest_input.file = [&](std::uint32_t file) { return file == 30 ? quests : en; };
        Layout quest_layout;
        quest_layout.texts = {{"en", 19}};
        quest_layout.quest_files_first = quest_layout.quest_files_last = 30;
        const auto key = extract(quest_input, quest_layout).json;
        MHF_CHECK(key.find("\"keyQuest\":true") != std::string::npos);
        MHF_CHECK(key.find("\"objective\":3,") != std::string::npos);
        for (const auto flags : {3u, 3u | (1u << 25) | (1u << 27)}) {
            put32(quests, 4, flags);
            const auto ordinary = extract(quest_input, quest_layout).json;
            MHF_CHECK(ordinary.find("\"keyQuest\":false") != std::string::npos);
        }

        // The runtime's eligibility ranges exclude training, treasure and event ids, even if the bit is set.
        put32(quests, 4, 1u << 26);
        for (const auto id : {999, 1000, 3999, 4000, 9999, 10000, 11999, 12000, 20004}) {
            put16(quests, 4 + 0x18, static_cast<std::uint32_t>(id));
            const bool eligible = (id >= 1000 && id < 4000) || (id >= 10000 && id < 12000);
            const auto classified = extract(quest_input, quest_layout).json;
            MHF_CHECK(classified.find(eligible ? "\"keyQuest\":true" : "\"keyQuest\":false") != std::string::npos);
        }

        // The shared parser must not claim this capability for Freedom 2 or other game formats.
        for (const auto *game : {"mhf2", "another-title"}) {
            quest_layout.format.game = game;
            quest_layout.format.schema = 1;
            MHF_CHECK(extract(quest_input, quest_layout).json.find("\"keyQuest\"") == std::string::npos);
        }
        quest_layout.format = Format{};

        // Duplicate ids remain separate occurrences, including repeats across files. The consumer deduplicates them.
        quests.assign(8 + 0x30, 0);
        put32(quests, 0, 8);
        put32(quests, 4, 8);
        put32(quests, 8, (1u << 26) | 2u);
        put16(quests, 8 + 0x18, 11000);
        const auto count = [](const std::string &text, const std::string &needle) {
            std::size_t n = 0;
            for (std::size_t at = 0; (at = text.find(needle, at)) != std::string::npos; at += needle.size()) ++n;
            return n;
        };
        for (const auto first_file : {5342u, 5310u}) {
            quest_input.file = [&](std::uint32_t file) { return file == 19 ? en : quests; };
            quest_layout.quest_files_first = first_file;
            quest_layout.quest_files_last = first_file + 1;
            const auto repeated = extract(quest_input, quest_layout);
            MHF_CHECK(count(repeated.json, "\"id\":11000,") == 4);
            MHF_CHECK(count(repeated.json, "\"keyQuest\":true") == 4);
            MHF_CHECK(repeated.summary.ends_with("quests 4"));
        }

        // Regional text-slot layouts do not affect flag decoding, including deliberately skipped slots.
        quests.resize(8 + 0x30 + 4 * 3 + 24 + 8);
        constexpr std::uint32_t languages = 8 + 0x30, block = languages + 12, text = block + 24;
        put32(quests, 8 + 0x14, languages);
        for (std::size_t slot = 0; slot < 3; ++slot) put32(quests, languages + slot * 4, block);
        for (std::size_t field = 0; field < 6; ++field) put32(quests, block + field * 4, text);
        std::memcpy(quests.data() + text, "Fixture", 8);
        for (const auto &slots : std::vector<std::vector<std::string>>{{"en", "fr"}, {"ja"}, {"", "en", "ja"}}) {
            quest_layout.quest_languages = slots;
            const auto localized = extract(quest_input, quest_layout).json;
            MHF_CHECK(count(localized, "\"keyQuest\":true") == 4);
            MHF_CHECK(localized.find("\"name\":\"Fixture\"") != std::string::npos);
        }

        // An incomplete header is rejected, not assigned a fabricated false status.
        quests.resize(8 + 0x2F);
        threw = false;
        try {
            (void)extract(quest_input, quest_layout);
        } catch (const std::runtime_error &) {
            threw = true;
        }
        MHF_CHECK(threw);
    }

    // Skill activations: per tree, the skill at -20, -15, -10, +10, +15 and +20 points; each skill once, where it starts.
    {
        const auto at = static_cast<std::uint32_t>(memory.size());
        memory.resize(at + 128 * 7, 0);
        const std::uint8_t records[] = {2, 3, 3, 3, 1, 2, 2, 9, 30, 29, 28, 25, 26, 27, 0xFF};
        std::copy(std::begin(records), std::end(records), memory.begin() + at);
        auto with_skills = layout;
        with_skills.skill_activations = kBase + at;
        const auto skills = extract(input, with_skills).json;
        MHF_CHECK(skills.find("\"skills\":[{\"points\":15,\"skill\":2},{\"points\":10,\"skill\":1},"
                              "{\"points\":-10,\"skill\":3}]") != std::string::npos);
        MHF_CHECK(skills.find("\"skills\":[{\"points\":20,\"skill\":27},{\"points\":15,\"skill\":26},{\"points\":10,"
                              "\"skill\":25},{\"points\":-10,\"skill\":28},{\"points\":-15,\"skill\":29},{\"points\":-20,"
                              "\"skill\":30}]") != std::string::npos);
        MHF_CHECK(json.find("\"points\"") == std::string::npos); // without the table: no activations
        memory.resize(at);
    }

    // A table outside the executable, or a missing text, is an error rather than a half-written file.
    layout.items = kBase + 8;
    threw = false;
    try {
        (void)extract(input, layout);
    } catch (const std::runtime_error &) {
        threw = true;
    }
    MHF_CHECK(threw);
    layout.items = kBase;
    layout.texts = {{"en", 99}};
    threw = false;
    try {
        (void)extract(input, layout);
    } catch (const std::runtime_error &) {
        threw = true;
    }
    MHF_CHECK(threw);

    // Item icons. A synthetic atlas of 192x48 (8 cells by 2), 8-bit, swizzled, with a grey palette (0 transparent).
    {
        constexpr std::uint32_t w = 192, h = 48;
        std::vector<std::uint8_t> tmh(16 + 32 + w * h + 16 + 1024);
        std::memcpy(tmh.data(), ".TMH0.14", 8);
        put32(tmh, 8, 1);
        put32(tmh, 16, static_cast<std::uint32_t>(tmh.size() - 16));
        put32(tmh, 16 + 24, 5);
        put32(tmh, 16 + 28, w | h << 16);
        const std::size_t pixels = 48, palette = pixels + w * h;
        put32(tmh, palette, 1040);
        put32(tmh, palette + 8, 3);
        put32(tmh, palette + 12, 256);
        for (std::uint32_t k = 1; k < 256; ++k) put32(tmh, palette + 16 + 4 * k, 0xFF000000u | k << 16 | k << 8 | k);
        const auto set = [&](std::uint32_t u, std::uint32_t v, std::uint8_t index) {
            tmh[pixels + (v / 8) * w * 8 + (u / 16) * 128 + (v % 8) * 16 + u % 16] = index;
        };
        set(24 + 6, 5, 200); // icon 0 is in cell 1
        set(0, 0, 9);        // cell 0 is never an icon
        set(191, 47, 50);    // the last pixel: icon 14 (cell 15)
        const auto atlas = decode_icon_atlas(tmh);
        MHF_CHECK(atlas && atlas->width == w && atlas->height == h);
        MHF_CHECK(atlas->rgba[5 * w + 30] == 0xFFC8C8C8u && atlas->rgba[0] == 0xFF090909u && atlas->rgba[1] == 0u);
        const auto icon = tinted_icon(*atlas, 0, {255, 0, 128});
        MHF_CHECK(icon.size() == kIconSize * kIconSize);
        MHF_CHECK(icon[5 * kIconSize + 6] == 0xFF6400C8u); // R 200, G 0, B 200 * 128 / 255 = 100
        MHF_CHECK(icon[0] == 0u);
        MHF_CHECK(tinted_icon(*atlas, 14, {255, 255, 255})[kIconSize * kIconSize - 1] == 0xFF323232u);
        MHF_CHECK(tinted_icon(*atlas, 15, {255, 255, 255}).empty()); // outside the atlas
        auto bad = tmh;
        put32(bad, 16 + 24, 4); // 4-bit: not the item atlas
        MHF_CHECK(!decode_icon_atlas(bad));
        MHF_CHECK(!decode_icon_atlas(std::span(tmh).first(100)));
        MHF_CHECK(base64(std::vector<std::uint8_t>{'M', 'a', 'n'}) == "TWFu" &&
                  base64(std::vector<std::uint8_t>{'M', 'a'}) == "TWE=" && base64(std::vector<std::uint8_t>{'M'}) == "TQ==");

        // Weapon icons: a sprite's square anywhere in the atlas, in a later image of the container.
        MHF_CHECK(tinted_square(*atlas, 24, 0, {255, 0, 128}) == icon);
        MHF_CHECK(tinted_square(*atlas, 170, 0, {255, 255, 255}).empty()); // outside the atlas
        MHF_CHECK(!decode_icon_atlas(tmh, 1));                              // a single image
        auto two = tmh;
        put32(two, 8, 2);
        two.insert(two.end(), tmh.begin() + 16, tmh.end()); // image 1: the same, but its first pixel is 77
        two[two.size() - (w * h + 16 + 1024)] = 77;
        const auto second = decode_icon_atlas(two, 1);
        MHF_CHECK(second && second->width == w && second->rgba[0] == 0xFF4D4D4Du);
        MHF_CHECK(decode_icon_atlas(two, 0)->rgba[0] == 0xFF090909u);
        MHF_CHECK(!decode_icon_atlas(std::span(two).first(two.size() - 100), 1)); // cut short
        // Rarity colours: an index per rarity byte, then the palette.
        const std::vector<std::uint8_t> indices{0, 0, 1}, colours{1, 2, 3, 0, 4, 5, 6, 0};
        MHF_CHECK((rarity_colour(indices, colours, 1) == std::array<std::uint8_t, 3>{1, 2, 3}));
        MHF_CHECK((rarity_colour(indices, colours, 2) == std::array<std::uint8_t, 3>{4, 5, 6}));
        MHF_CHECK(!rarity_colour(indices, colours, 3));
        MHF_CHECK(!rarity_colour(indices, std::span(colours).first(6), 2));

        // In the file: every item gets the square of its (icon, colour); the sheet holds each pair once.
        constexpr std::uint32_t kColours = 1261 * 24;
        memory.resize(kColours + 11 * 4);
        memory[kColours + 4 * 1] = 255; // colour 1: red
        memory[2 * 24 + 6] = 1;         // the Potion: icon 0, red; every other item: icon 0, colour 0 (black)
        memory[2 * 24 + 5] = 0;
        layout.texts = {{"en", 19}, {"fr", 20}};
        layout.item_icon_file = 5355;
        layout.item_icon_colors = kBase + kColours;
        input.file = [&](std::uint32_t file) {
            return file == 19 ? en : file == 20 ? fr : file == 5355 ? tmh : std::vector<std::uint8_t>{};
        };
        std::uint32_t sheet_w = 0, sheet_h = 0;
        std::vector<std::uint32_t> sheet;
        input.encode_png = [&](std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
            sheet_w = width, sheet_h = height;
            sheet.assign(rgba.begin(), rgba.end());
            return std::vector<std::uint8_t>{1, 2, 3};
        };
        const auto with_icons = extract(input, layout);
        MHF_CHECK(with_icons.summary.starts_with("items 1260, item icons 2"));
        MHF_CHECK(sheet_w == 16 * kIconSize && sheet_h == kIconSize);
        MHF_CHECK(sheet[5 * sheet_w + 6] == 0xFF000000u);              // square 0: black
        MHF_CHECK(sheet[5 * sheet_w + kIconSize + 6] == 0xFF0000C8u);  // square 1: red
        MHF_CHECK(with_icons.json.find("\"buy\":0,\"sell\":0,\"iconSprite\":0}") != std::string::npos);
        MHF_CHECK(with_icons.json.find("\"buy\":66,\"sell\":7,\"iconSprite\":1}") != std::string::npos);
        MHF_CHECK(with_icons.json.find("\"itemIcons\":{\"size\":24,\"columns\":16,\"count\":2,"
                                       "\"sheet\":\"data:image/png;base64,AQID\"}") != std::string::npos);
        MHF_CHECK(with_icons.json.find("monsterIcons") == std::string::npos); // no image 2

        // With the game's table from an icon to its sprite: here every icon is sprite 0, image 1's first square.
        {
            const auto sprites = static_cast<std::uint32_t>(memory.size());
            memory.resize(sprites + 12 + 56 * 2);
            memory[sprites + 4] = 24, memory[sprites + 6] = 24, memory[sprites + 9] = 0x80, memory[sprites + 8] = 1;
            auto by_sprite = layout;
            by_sprite.sprites = kBase + sprites;
            by_sprite.item_icon_sprites = kBase + sprites + 12;
            auto from_two = input;
            from_two.file = [&](std::uint32_t file) {
                return file == 19 ? en : file == 20 ? fr : file == 5355 ? two : std::vector<std::uint8_t>{};
            };
            MHF_CHECK(extract(from_two, by_sprite).summary.starts_with("items 1260, item icons 2"));
            MHF_CHECK(sheet[kIconSize] == 0xFF00004Du); // the Potion's square: image 1's pixel 77, red
            memory[sprites + 8] = 0, memory[sprites + 9] = 0; // texture 0: not an atlas image
            MHF_CHECK(extract(from_two, by_sprite).summary.starts_with("items 1260, item icons 0"));
        }

        // Monster icons: image 2 of the same file, 36-pixel cells, 7 a row; monster 1 (Rathian) is cell 12.
        {
            constexpr std::uint32_t mw = 256, mh = 288;
            std::vector<std::uint8_t> image(32 + mw * mh + 16 + 1024);
            put32(image, 0, static_cast<std::uint32_t>(image.size()));
            put32(image, 24, 5);
            put32(image, 28, mw | mh << 16);
            const std::size_t at = 32 + mw * mh;
            put32(image, at, 1040), put32(image, at + 8, 3), put32(image, at + 12, 256);
            for (std::uint32_t k = 1; k < 256; ++k) put32(image, at + 16 + 4 * k, 0xFF000000u | k << 16 | k << 8 | k);
            const std::uint32_t u = 12 % 7 * 36, v = 12 / 7 * 36;
            image[32 + (v / 8) * mw * 8 + (u / 16) * 128 + (v % 8) * 16 + u % 16] = 100;
            auto three = tmh;
            put32(three, 8, 3);
            three.insert(three.end(), tmh.begin() + 16, tmh.end());
            three.insert(three.end(), image.begin(), image.end());
            input.file = [&](std::uint32_t file) {
                return file == 19 ? en : file == 20 ? fr : file == 5355 ? three : std::vector<std::uint8_t>{};
            };
            const auto monsters = extract(input, layout);
            MHF_CHECK(sheet_w == 7 * 36 && sheet_h == 8 * 36 && sheet[v * sheet_w + u] == 0xFF646464u);
            MHF_CHECK(monsters.json.find("\"monsterIcons\":{\"size\":36,\"columns\":7,\"unknown\":36,"
                                         "\"sheet\":\"data:image/png;base64,AQID\"}") != std::string::npos);
            MHF_CHECK(monsters.json.find("{\"id\":1,\"name\":{\"en\":\"Rathian\",\"fr\":") != std::string::npos);
            MHF_CHECK(monsters.json.find("},\"icon\":12}") != std::string::npos);
            input.file = [&](std::uint32_t file) {
                return file == 19 ? en : file == 20 ? fr : file == 5355 ? tmh : std::vector<std::uint8_t>{};
            };
        }
        // Without an encoder, or with an atlas that cannot be read, the wiki goes on without icons.
        input.encode_png = nullptr;
        MHF_CHECK(extract(input, layout).json.find("iconSprite") == std::string::npos);
    }
    // Shops and the Pokke Farm, from two synthetic overlays: a shop with two stages (the second empty), a farm with a
    // Mining Point stage (item 202 has a chance, item 203 none) and an Insect Thicket stage.
    {
        constexpr std::uint32_t kLobby = 0x09A00000, kFarm = 0x09C00000;
        std::vector<std::uint8_t> lobby(0x40), farm(0x40);
        put32(lobby, 0x00, kLobby + 0x10);
        put32(lobby, 0x04, kLobby + 0x20);
        put16(lobby, 0x10, 7), put16(lobby, 0x12, 2), put16(lobby, 0x14, 0xFFFF);
        put16(lobby, 0x20, 0xFFFF);
        put16(farm, 0x00, 202), farm[0x02] = 2, farm[0x05] = 9;   // 6-byte records
        put16(farm, 0x06, 203), farm[0x08] = 1;                   // no weight: never found
        put16(farm, 0x0C, 202), farm[0x0F] = 1;                   // listed twice: once in the file
        put16(farm, 0x20, 246), farm[0x22] = 1, farm[0x28] = 3; // a 10-byte record, its last weight
        input.file = [&](std::uint32_t file) {
            return file == 19 ? en : file == 20 ? fr : file == 70 ? lobby : file == 76 ? farm : std::vector<std::uint8_t>{};
        };
        layout.lobby_overlay = Layout::Overlay{70, kLobby};
        layout.farm_overlay = Layout::Overlay{76, kFarm};
        layout.shops = {{"village", kLobby, 2}};
        layout.farm_mining = {kFarm};
        layout.farm_bugs = {kFarm + 0x20};
        const auto with_shops = extract(input, layout);
        MHF_CHECK(with_shops.json.find("\"shops\":[{\"id\":\"village\",\"stock\":[[7,2],[]]}]") != std::string::npos);
        MHF_CHECK(with_shops.json.find("\"farm\":{\"mining\":[[202]],\"bugs\":[[246]]}") != std::string::npos);
        MHF_CHECK(with_shops.summary.find("shops 1, farm tables 2") != std::string::npos);
        // A list outside the overlay, or an item id out of range, is an error.
        layout.shops = {{"village", kLobby + 0x3E, 1}};
        threw = false;
        try {
            (void)extract(input, layout);
        } catch (const std::runtime_error &) {
            threw = true;
        }
        MHF_CHECK(threw);
        layout.shops = {{"village", kLobby, 1}};
        put16(lobby, 0x12, 5000);
        threw = false;
        try {
            (void)extract(input, layout);
        } catch (const std::runtime_error &) {
            threw = true;
        }
        MHF_CHECK(threw);
    }
    // The rest of the farm (fishing, fields, Trenya's boat) and quest gathering, from a synthetic overlay and two
    // synthetic encrypted quest files.
    {
        const auto abc = sha1(std::vector<std::uint8_t>{'a', 'b', 'c'});
        MHF_CHECK(abc[0] == 0xA9 && abc[1] == 0x99 && abc[19] == 0x9D);
        MHF_CHECK(quest_rank(1) == 0 && quest_rank(10203) == 0 && quest_rank(2201) == 1 && quest_rank(11107) == 1);
        MHF_CHECK(quest_rank(3101) == 2 && !quest_rank(4005) && !quest_rank(20004));

        constexpr std::uint32_t kFarm = 0x09C00000;
        const Format format;
        std::vector<std::uint8_t> farm(0x380 + format.drop_monsters * format.drop_row_size);
        put16(farm, 0x00, 300), farm[0x02] = 2, farm[0x03] = 1; // fishing: u16 item, u8 weight, u8 quantity
        put16(farm, 0x04, 301), farm[0x07] = 1;                 // no weight: never caught
        put16(farm, 0x10, 93), farm[0x12] = 1;                  // any field
        put16(farm, 0x20, 205), farm[0x22] = 3;                 // a Red Seed's field
        put16(farm, 0x30, 210), farm[0x32] = 1, farm[0x33] = 5; // Trenya: u16 item, u8 quantity, u8 weight
        put16(farm, 0x38, 211), farm[0x3A] = 1, farm[0x3B] = 5;
        for (std::uint32_t i = 0; i < format.trenya_destinations * format.trenya_tiers; ++i) put32(farm, 0x40 + 4 * i, kFarm + 0x30);
        put32(farm, 0x40 + 4 * 7, kFarm + 0x38); // destination 0, tier 7: the second kind of trip
        // Monster drops: two carve lists, one reward list, a capture for monster 1, its row (the rest: none).
        put32(farm, 0x300, kFarm + 0x320), put32(farm, 0x304, kFarm + 0x330);
        put16(farm, 0x320, 60), put16(farm, 0x322, 520), put16(farm, 0x324, 40), put16(farm, 0x326, 526), put16(farm, 0x328, 0xFFFF);
        put16(farm, 0x330, 100), put16(farm, 0x332, 529), put16(farm, 0x334, 0xFFFF);
        put32(farm, 0x340, kFarm + 0x350);
        put16(farm, 0x350, 52), put16(farm, 0x352, 520), put16(farm, 0x354, 2), put16(farm, 0x356, 0xFFFF);
        std::fill(farm.begin() + 0x360, farm.end(), std::uint8_t{0xFF});
        farm[0x360] = 1, farm[0x361] = 0x80, put16(farm, 0x362, 0); // monster 1's capture: column 0 only
        put16(farm, 0x380 + 2 * 1, 0);                              // body carve, column 1
        put16(farm, 0x380 + 2 * (format.carve_columns + 5), 0x8001);       // tail carve, column 5 (a flag bit)
        // The reward draws, in the executable.
        const auto draws_at = static_cast<std::uint32_t>(memory.size());
        memory.insert(memory.end(), {32, 32, 22, 0, 32, 0, 0, 0});

        // The key: multipliers, moduli and the salt.
        const auto key_at = static_cast<std::uint32_t>(memory.size());
        memory.resize(memory.size() + kQuestKeySize);
        for (std::uint32_t k = 0; k < 4; ++k) {
            put32(memory, key_at + 4 * k, 123 + 100 * k);
            put32(memory, key_at + 16 + 4 * k, 65521 - 2 * k);
            memory[key_at + 32 + 4 * k] = static_cast<std::uint8_t>('a' + k);
        }
        const std::span<const std::uint8_t> key(memory.data() + key_at, kQuestKeySize);
        // A quest block: its header at 0x50 (id, map), its column, its gathering table at 0x90 with one list at 0x30,
        // its rewards at 0xA0 with one list at 0xB0, its large monsters at 0xC0: one wave, its records at 0xE0.
        const auto quest = [&](std::uint32_t id, std::uint8_t map, std::uint16_t item) {
            std::vector<std::uint8_t> block(0x120);
            put32(block, 0, 0x50);
            put16(block, 0x50 + 0x18, id);
            block[0x50 + 0x1C] = map;
            block[0x44] = 2;
            put32(block, 0xC, 0xA0);
            block[0xA1] = 0x80, block[0xA3] = 5, put32(block, 0xA4, 0xB0);
            put16(block, 0xA8, 0xFFFF);
            put16(block, 0xB0, 50), put16(block, 0xB2, 7), put16(block, 0xB4, 2), put16(block, 0xB6, 0xFFFF);
            put32(block, 0x24, 0x90);
            put32(block, 0x90, 0x30);
            put16(block, 0x30, 10), put16(block, 0x32, item);
            put16(block, 0x34, 0), put16(block, 0x36, 201); // no weight
            put16(block, 0x38, 0xFFFF);
            put32(block, 0x14, 0xC0);
            put32(block, 0xC0, 1), put32(block, 0xCC, 0xE0);
            put32(block, 0xE0, 0x10001);    // monster 1 (a flag in the high half)
            put16(block, 0xE0 + 0x3C, 0xFFFF);
            std::vector<std::uint8_t> salted(block);
            salted.insert(salted.end(), key.begin() + 32, key.end());
            const auto digest = sha1(salted);
            std::vector<std::uint8_t> file(0x20);
            put16(file, 0, 1), put16(file, 2, 2), put16(file, 4, 0), put16(file, 6, 4); // seeds (0: the multiplier)
            put32(file, 8, static_cast<std::uint32_t>(block.size()));
            std::copy(digest.begin(), digest.end(), file.begin() + 12);
            file.insert(file.end(), block.begin(), block.end());
            quest_cipher(file, key);
            MHF_CHECK(decrypt_quest(file, key) == block);
            return file;
        };
        auto high = quest(2005, 2, 200);
        const auto training = quest(20004, 2, 202); // left out
        input.file = [&](std::uint32_t file) {
            return file == 19 ? en : file == 20 ? fr : file == 76 ? farm : file == 30 ? high : file == 31 ? training
                                                                                                            : std::vector<std::uint8_t>{};
        };
        layout.shops.clear();
        layout.lobby_overlay.reset();
        layout.farm_overlay = Layout::Overlay{76, kFarm};
        layout.farm_mining.clear();
        layout.farm_bugs.clear();
        layout.farm_fishing = kFarm;
        layout.farm_field = kFarm + 0x10;
        layout.farm_seeds = {{194, kFarm + 0x20}};
        layout.farm_trenya = kFarm + 0x40;
        layout.quest_data_first = 30;
        layout.quest_data_last = 31;
        layout.quest_key = kBase + key_at;
        layout.carve_lists = kFarm + 0x300, layout.carve_list_count = 2;
        layout.reward_lists = kFarm + 0x340, layout.reward_list_count = 1;
        layout.reward_descriptors = kFarm + 0x360;
        layout.drop_rows = kFarm + 0x380;
        layout.capture_draws = kBase + draws_at, layout.break_draws = kBase + draws_at + 4;
        // Monster 1's parts: weak to dragon, with a second part that only takes thunder, then a row that fills the table.
        std::vector<std::uint8_t> game(0x400);
        constexpr std::uint32_t kGame = 0x09A00000;
        put32(game, 0x300, kGame + 0x310);
        const std::uint8_t parts[]{100, 90, 80, 70, 0, 10, 5, 15, 40, 100, 100, 50, 50, 50, 0, 0, 0, 20, 10, 100,
                                   100, 100, 100, 100, 100, 100, 100, 100, 100, 100};
        std::copy(std::begin(parts), std::end(parts), game.begin() + 0x310);
        const auto files = input.file;
        input.file = [&](std::uint32_t file) { return file == 71 ? game : files(file); };
        layout.game_overlay = Layout::Overlay{71, kGame}, layout.monster_parts = kGame;
        layout.format.monster_size = 8;
        put32(game, 8, kGame + 0x300);
        MHF_CHECK(extract(input, layout).json.find("\"weakness\":[\"dragon\"]}") != std::string::npos);
        put32(game, 8, 0); // no parts of its own
        MHF_CHECK(extract(input, layout).json.find("weakness") == std::string::npos);
        layout.game_overlay.reset();
        const auto rest = extract(input, layout);
        MHF_CHECK(rest.json.find("\"farm\":{\"fishing\":[300],\"fields\":{\"any\":[93],\"seeds\":[{\"seed\":194,\"items\":[205]}]},"
                                 "\"trenya\":[[[210],[210,211],[210],[210],[210]],[[210],") != std::string::npos);
        MHF_CHECK(rest.json.find("\"gathering\":[{\"map\":2,\"mapName\":{\"en\":\"x\",\"fr\":\"x\"},\"rank\":\"high\","
                                 "\"items\":[200]}]") != std::string::npos);
        MHF_CHECK(rest.summary.find("farm tables 143") != std::string::npos);
        MHF_CHECK(rest.summary.ends_with("gathering 1, quest rewards 2, quest monsters 2, monster drops 1"));
        MHF_CHECK(rest.json.find("\"questMonsters\":[{\"id\":2005,\"monsters\":[1]},{\"id\":20004,\"monsters\":[1]}]") !=
                  std::string::npos);
        MHF_CHECK(rest.json.find("\"questRewards\":[{\"id\":2005,\"column\":2,\"lists\":[{\"additional\":false,"
                                 "\"items\":[[7,50,2]]}]},{\"id\":20004,") != std::string::npos);
        MHF_CHECK(rest.json.find("\"captureDraws\":[32,32,22,0],\"breakDraws\":[32,0,0,0],\"monsterDrops\":[{\"monster\":1,"
                                 "\"carve\":[null,[[520,60],[526,40]],null,null,null,null,null],"
                                 "\"tail\":[null,null,null,null,null,[[529,100]],null],"
                                 "\"rewards\":[{\"capture\":true,\"lists\":[[[520,52,2]],null,null,null,null,null]}]}]")
                  != std::string::npos);
        // A damaged quest file is an error.
        high[0x40] ^= 1;
        threw = false;
        try {
            (void)extract(input, layout);
        } catch (const std::runtime_error &) {
            threw = true;
        }
        MHF_CHECK(threw);
    }
    // A subspecies is named from the second monster list, aligned with the first by the names' last word.
    {
        auto tables = text_tables("Potion");
        tables[0][104] = "Rathian";
        tables[0][194] = "Pink Rathian";
        tables[0][682] = " [Opening] A movie."; // not a monster's
        tables[0][700] = "   [Pink Rathian: Wyvern]\nA ~C03pink~C00\nwyvern."; // its note, the lines joined
        const auto named = make_text(tables);
        Input only_text = input;
        only_text.file = [&](std::uint32_t file) { return file == 19 ? named : std::vector<std::uint8_t>{}; };
        Layout text_layout;
        text_layout.texts = {{"en", 19}};
        MHF_CHECK(extract(only_text, text_layout).json.find("{\"id\":1,\"name\":{\"en\":\"Pink Rathian\"},\"kind\":{\"en\":\"Wyvern\"},"
                                                                  "\"notes\":[{\"en\":\"A pink wyvern.\"}]}") != std::string::npos);
    }
    // The Japanese text: no spaces (a full name starts with the first list's name), the note's header in full-width
    // brackets and colon and its lines joined without spaces, "NO DATA" in full-width letters, and the ids that are not
    // monsters named (and left out).
    {
        const std::string lb = "\xE3\x80\x90", rb = "\xE3\x80\x91", colon = "\xEF\xBC\x9A";
        auto tables = text_tables("Potion");
        tables[0][103] = "\xEF\xBC\xAE\xEF\xBC\xAF\xE3\x80\x80\xEF\xBC\xA4\xEF\xBC\xA1\xEF\xBC\xB4\xEF\xBC\xA1";
        tables[0][104] = "Rathian";
        tables[0][113] = "Elder"; // id 10: named, not a monster
        tables[0][194] = "RathianSub";
        tables[0][700] = lb + "RathianSub" + colon + "Wyvern" + rb + "\nA wy\nvern."; // its lines joined as they are
        const auto named = make_text(tables);
        Input only_text = input;
        only_text.file = [&](std::uint32_t file) { return file == 15 ? named : std::vector<std::uint8_t>{}; };
        Layout text_layout;
        text_layout.texts = {{"ja", 15}};
        const auto ja = extract(only_text, text_layout).json;
        MHF_CHECK(ja.find("{\"id\":1,\"name\":{\"ja\":\"RathianSub\"},\"kind\":{\"ja\":\"Wyvern\"},"
                            "\"notes\":[{\"ja\":\"A wyvern.\"}]}") != std::string::npos);
        MHF_CHECK(ja.find("\"monsters\":[{\"id\":1,") != std::string::npos);
        MHF_CHECK(ja.find("\"Elder\"") == std::string::npos);
    }
    return mhf::test::finish("test_wiki");
}
