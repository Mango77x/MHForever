// Tests the items section of the 4 Ultimate wiki (items.hpp) and its texture reader (texture.hpp) with synthetic tables
// laid out as the game's (no game data).

#include "items.hpp"
#include "texture.hpp"
#include "wiki.hpp"

#include "check.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace mhf::mh4u::wiki;

namespace {

void put16(Bytes &v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>(x));
    v.push_back(static_cast<std::uint8_t>(x >> 8));
}
void put32(Bytes &v, std::uint32_t x) {
    put16(v, x & 0xFFFF);
    put16(v, x >> 16);
}

template <class F> bool throws(F &&f) {
    try {
        f();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

// A text resource of one message per text (ASCII).
Bytes make_text(const std::vector<std::string> &texts) {
    const std::size_t n = texts.size(), messages = 36, commands = messages + n * 8, table = commands + n * 32, strings = table + n * 12;
    Bytes out = {'l', 'm', 'd', 0};
    for (const std::size_t x : {std::size_t{1}, n, n * 2, n, messages, commands, table, strings}) put32(out, static_cast<std::uint32_t>(x));
    for (std::uint32_t i = 0; i < n; ++i) {
        put32(out, 0);
        put32(out, i * 2);
    }
    for (std::uint32_t i = 0; i < n; ++i)
        for (const std::uint32_t x : {1u, i, 0u, 0u, 22u, 0u, 0u, 0u}) put32(out, x); // append text i, end
    std::size_t at = strings;
    for (const auto &t : texts) {
        put32(out, static_cast<std::uint32_t>(at));
        put32(out, static_cast<std::uint32_t>(t.size()));
        put32(out, static_cast<std::uint32_t>(t.size()));
        at += t.size() * 2;
    }
    for (const auto &t : texts)
        for (const char c : t) put16(out, static_cast<std::uint8_t>(c));
    return out;
}

Bytes make_archive(const std::vector<std::pair<std::string, Bytes>> &resources) {
    Bytes out = {'A', 'R', 'C', 0};
    put16(out, 0x13);
    put16(out, static_cast<std::uint32_t>(resources.size()));
    put32(out, 0);
    std::size_t at = 12 + resources.size() * 80;
    for (const auto &[name, data] : resources) {
        for (std::size_t n = 0; n < 64; ++n) out.push_back(n < name.size() ? static_cast<std::uint8_t>(name[n]) : std::uint8_t{0});
        put32(out, data[0] == 'T' ? kTypeTexture : kTypeText);
        put32(out, static_cast<std::uint32_t>(data.size()));
        put32(out, static_cast<std::uint32_t>(data.size()));
        put32(out, static_cast<std::uint32_t>(at));
        at += data.size();
    }
    for (const auto &[name, data] : resources) out.insert(out.end(), data.begin(), data.end());
    return out;
}

Bytes make_texture(std::uint32_t width, std::uint32_t height, std::uint8_t format, const Bytes &data) {
    Bytes out = {'T', 'E', 'X', 0, 0, 0, 0, 0};
    put32(out, 1 | width << 6 | height << 19);
    out.insert(out.end(), {1, format, 0, 0, 0, 0, 0, 0});
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

void test_texture() {
    // LA4: the pixels of a tile are in Morton order, the tiles left to right.
    Bytes data(128, 0x0F);
    data[1] = 0xFF;      // (1, 0)
    data[2] = 0x80;      // (0, 1)
    data[64 + 4] = 0x3C; // (8 + 2, 0)
    const auto image = decode_texture(make_texture(16, 8, 16, data));
    MHF_CHECK(image && image->width == 16 && image->height == 8 && image->rgba.size() == 128);
    if (!image) return;
    MHF_CHECK(image->rgba[0] == 0xFF000000 && image->rgba[1] == 0xFFFFFFFF && image->rgba[16] == 0x00888888 && image->rgba[10] == 0xCC333333);
    const Image cut = crop(*image, 10, 0, 8, 2);
    MHF_CHECK(cut.rgba.size() == 16 && cut.rgba[0] == 0xCC333333 && cut.rgba[1] == 0xFF000000 && cut.rgba[6] == 0);
    MHF_CHECK(crop(*image, 16, 0, 1, 1).rgba[0] == 0);
    MHF_CHECK(tint(0x80FF80FF, {255, 255, 0}) == 0x800080FF && tint(0xFFFFFFFF, {1, 2, 3}) == 0xFF030201);

    const auto first = [](std::uint8_t format, std::vector<std::uint8_t> pixel, std::size_t size) {
        pixel.resize(size);
        const auto out = decode_texture(make_texture(8, 8, format, pixel));
        return out ? out->rgba[0] : 0x12345678;
    };
    MHF_CHECK(first(1, {0x4F, 0xF2}, 128) == 0xFF4422FF);       // RGBA4
    MHF_CHECK(first(2, {0x01, 0xF8}, 128) == 0xFF0000FF);       // RGB5A1
    MHF_CHECK(first(3, {4, 3, 2, 1}, 256) == 0x04030201);       // RGBA8
    MHF_CHECK(first(4, {0xE0, 0x07}, 128) == 0xFF00FF00);       // RGB565
    MHF_CHECK(first(17, {3, 2, 1}, 192) == 0xFF030201);         // RGB8
    MHF_CHECK(first(14, {0x05}, 32) == 0x55FFFFFF);             // A4
    MHF_CHECK(first(15, {0x05}, 32) == 0xFF555555);             // L4
    MHF_CHECK(first(11, {0, 0, 0, 0, 0, 0x30, 0x20, 0x10}, 32) == 0xFF352413); // ETC1: 4 bits a channel, plus 2
    // Damaged, or a format it does not know.
    const Bytes whole = make_texture(16, 8, 16, data);
    MHF_CHECK(!decode_texture(std::span(whole).first(whole.size() - 1)) && !decode_texture(std::span(whole).first(12)));
    MHF_CHECK(!decode_texture(make_texture(16, 8, 7, data)) && !decode_texture(make_texture(12, 8, 16, data)));
}

// The executable: tables put one after the other.
struct Code {
    Bytes bytes = Bytes(16);
    std::uint32_t here() const { return kCodeBase + static_cast<std::uint32_t>(bytes.size()); }
    std::uint32_t halves(const std::vector<int> &values) {
        const auto at = here();
        for (const int v : values) put16(bytes, static_cast<std::uint32_t>(v) & 0xFFFF);
        return at;
    }
    std::uint32_t words(const std::vector<std::uint32_t> &values) {
        const auto at = here();
        for (const auto v : values) put32(bytes, v);
        return at;
    }
    std::uint32_t raw(const std::vector<int> &values) {
        const auto at = here();
        for (const int v : values) bytes.push_back(static_cast<std::uint8_t>(v));
        return at;
    }
};

constexpr std::uint32_t kColours = 0x02000000; // where the synthetic initialiser writes, outside the executable

struct Game {
    Code code;
    ItemTables t;
    Bytes common;
    std::uint32_t encoded_width = 0, encoded_height = 0;
    std::vector<std::uint32_t> encoded;

    Game() {
        // Items: type, rarity - 1, flags, carry, icon, colour, order, 0, decoration, sell, buy.
        t.items = code.here();
        item(0, 0, 0, 0, 0, 0, 0, 0, 0);
        item(0, 0, 8, 10, 1, 0, 0, 7, 66);     // 1 used in the field
        item(1, 1, 0x40, 99, 2, 1, 0, 1, 2);   // 2 ammunition without a limit
        item(3, 3, 0, 99, 1, 0, 1, 40, 400);   // 3 a decoration, the icon and colour of item 1
        item(0, 0, 0, 99, 1, 0, 0, 5, 50);     // 4 a dummy
        item(4, 0, 0, 20, 1, 1, 0, 5, 70000);  // 5 a coating
        item(0, 0, 0, 99, 1, 9, 0, 5, 50);     // 6 a colour that does not exist: no icon
        item(0, 0, 8, 0, 0, 0, 0, 0, 0);       // 7 none
        t.item_count = 8;
        // ldr r0, [pc, #28]; mov r1, #0x10; mov r1, r1, lsl #8; orr r1, r1, #0xFF000020; str r1, [r0]; bic r1, r1, #0x20;
        // and r1, r1, #0xFF00; str r1, [r0, #4]; and its literal.
        t.colour_code = code.words({0xE59F001C, 0xE3A01010, 0xE1A01401, 0xE3811020, 0xE5801000, 0xE3C11020, 0xE2011CFF, 0xE5801004});
        t.colour_code_end = code.here();
        code.words({0, kColours});
        t.colours = kColours;
        t.colour_count = 2;
        t.decorations = code.halves({0, 0, 0, 0});
        code.raw({3, 0, 2, 1, 4, 2, 0xFE, 0});
        t.decoration_count = 2;
        t.recipes = code.halves({1, 3, 1, 5, 2, 1, 0, 0, 0, 0, 2, 0, 0, 3, 6, 2, 0, 0, 0, 0, 0, 0, 2, 0});
        t.recipe_count = 2;
        // Tree 1: -20 and -10 skill 3, +10 and +15 skill 1, +20 skill 2.
        t.activation = code.halves({1, 0xEC, 3, 0xF1, 0, 0xF6, 3, 10, 1, 15, 1, 20, 2, 25, 0, 0xFFFF});
        t.tree_count = 3;
        t.skill_count = 5;
        t.combo_groups = code.raw({1, 0, 1, 1, 2, 0, 1, 0});
        t.combo_group_count = 2;
        t.combos = code.halves({5, 6, 0x0001, 0});
        code.halves({2, 5, 0x0100, 0});
        t.combo_count = 2;
        t.combo_list = code.halves({2, 1, 2, 5, 0xFFFF, 0});
        t.combo_rates = code.raw({95, 75});
        t.combo_rate_count = 2;
        t.combo_maximum = code.raw({1, 4});
        const auto chances = code.raw({1, 100, 2, 25, 50, 25});
        t.combo_quantities = code.words({chances, chances + 2});
        t.combo_quantity_count = 2;
        t.village_shop = code.halves({1, 0, 0, 2, 20, 0, 5, 4, 0, 3, 1572, 1, 0});
        t.guild_shop = code.halves({1, 31, 0, 0});
        t.elder_shop = code.halves({0});
        t.merchant.fill(code.halves({6, 45, 0, 0}));

        const std::vector<std::string> names = {"--------", "Tonic", "Pellet", "Jewel", "dummy", "Coating", "Rock", "(None)"};
        const std::vector<std::string> notes = {"Invalid Message", "Heals.", "A shell.", "Shines.", "dummy", "Coats.", "A rock.", "None."};
        common = make_archive({{"eng\\msg\\itemName_eng", make_text(names)},
                               {"eng\\msg\\itemExp_eng", make_text(notes)},
                               {"eng\\msg\\skillType_eng", make_text({"-", "Might", "Torso"})},
                               {"eng\\msg\\skillTypeExp_eng", make_text({"-", "Stronger.", "Doubles."})},
                               {"eng\\msg\\skillName_eng", make_text({"-", "Up S", "Up L", "Down", "Unused"})},
                               {"eng\\msg\\skillExp_eng", make_text({"-", "a", "b", "c", "d"})},
                               {"eng\\lyt\\common\\texture\\cmn_icon_GSM_NOMIP", make_texture(256, 256, 16, Bytes(256 * 256, 0xFF))}});
    }
    void item(int type, int rarity, int flags, int carry, int icon, int colour, int decoration, std::uint32_t sell, std::uint32_t buy) {
        code.raw({type, rarity, flags, carry, icon, colour});
        code.halves({1, 0, decoration});
        code.words({sell, buy});
    }

    std::string json(bool with_png = true) {
        Input input;
        input.code = code.bytes;
        input.file = [this](const std::string &path) { return path == "/eng/data/core_common.arc" ? common : Bytes{}; };
        input.inflate = [](std::span<const std::uint8_t> data, std::size_t) { return Bytes(data.begin(), data.end()); };
        if (with_png)
            input.encode_png = [this](std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba) {
                encoded_width = width, encoded_height = height;
                encoded.assign(rgba.begin(), rgba.end());
                return Bytes{'f', 'o', 'o'};
            };
        Source source(input, {{"en", "eng"}, {"fr", "fre"}});
        Json out;
        out.begin_object();
        write_items(out, source, t);
        return out.end_object().str();
    }
};

void test_items() {
    Game game;
    const std::string json = game.json();
    const auto has = [&](std::string_view text) { return json.find(text) != std::string::npos; };
    MHF_CHECK(has(R"({"id":1,"name":{"en":"Tonic"},"description":{"en":"Heals."},"rarity":1,"maxCarry":10,"type":1,"icon":1,"iconColor":0,)"
                  R"("buy":66,"sell":7,"iconSprite":0})"));
    MHF_CHECK(has(R"("description":{"en":"A shell."},"rarity":2,"type":2,"icon":2,"iconColor":1,"buy":2,"sell":1,"iconSprite":1})"));
    MHF_CHECK(has(R"("maxCarry":20,"type":4,"icon":1,"iconColor":1,"buy":70000,"sell":5,"iconSprite":2})"));
    MHF_CHECK(has(R"("en":"A rock."},"rarity":1,"maxCarry":99,"type":0,"icon":1,"iconColor":9,"buy":50,"sell":5})"));
    MHF_CHECK(!has("dummy") && !has("(None)") && !has("--------"));
    // The sheet: 16 squares a row, each in its colour.
    MHF_CHECK(has(R"("itemIcons":{"size":24,"columns":16,"count":3,"sheet":"data:image/png;base64,Zm9v"})"));
    MHF_CHECK(game.encoded_width == 384 && game.encoded_height == 24 && game.encoded.size() == 384 * 24);
    if (game.encoded.size() == 384 * 24)
        MHF_CHECK(game.encoded[0] == 0xFF001020 && game.encoded[24] == 0xFF001000 && game.encoded[48] == 0xFF001000 && game.encoded[72] == 0);
    const std::string plain = game.json(false);
    MHF_CHECK(plain.find("iconSprite") == std::string::npos && plain.find("itemIcons") == std::string::npos);
}

void test_skills() {
    Game game;
    const std::string json = game.json();
    const auto has = [&](std::string_view text) { return json.find(text) != std::string::npos; };
    MHF_CHECK(has(R"("skillTrees":[{"id":1,"name":{"en":"Might"},"description":{"en":"Stronger."},"skills":[{"points":20,"skill":2},)"
                  R"({"points":10,"skill":1},{"points":-10,"skill":3}]},{"id":2,"name":{"en":"Torso"},"description":{"en":"Doubles."},"skills":[]}])"));
    MHF_CHECK(has(R"("skills":[{"id":1,"name":{"en":"Up S"},"description":{"en":"a"}},{"id":2,)") && !has("Unused"));
    MHF_CHECK(has(R"("decorations":[{"item":3,"slots":2,"skills":[{"tree":1,"points":4},{"tree":2,"points":-2}],)"
                  R"("materials":[{"item":1,"quantity":5},{"item":2,"quantity":1}],)"
                  R"("create":[[{"item":1,"quantity":5},{"item":2,"quantity":1}],[{"item":6,"quantity":2}]]}])"));
}

void test_combinations_and_shops() {
    Game game;
    const std::string json = game.json();
    const auto has = [&](std::string_view text) { return json.find(text) != std::string::npos; };
    MHF_CHECK(has(R"("combinations":[{"number":1,"a":1,"b":2,"result":5,"rate":95,"min":2,"max":4},{"number":2,"a":2,"b":5,"result":6,"rate":75}])"));
    MHF_CHECK(has(R"("shops":[{"id":"village","stock":[[1],[1,5],[1,2,5]],"special":[3]},{"id":"guild","stock":[[1]]},)"
                  R"({"id":"elder_hall","stock":[]},{"id":"merchant","stock":[[6],[6],[6],[6],[6],[6]]}])"));
}

void test_damaged() {
    // A table that is not what it should be is refused rather than written.
    const auto refused = [](auto &&change) {
        Game game;
        change(game);
        return throws([&] { (void)game.json(); });
    };
    MHF_CHECK(!refused([](Game &) {}));
    MHF_CHECK(refused([](Game &g) { g.t.items = kCodeBase - 4; }));
    MHF_CHECK(refused([](Game &g) { g.t.item_count = 0x10000000; }));
    MHF_CHECK(refused([](Game &g) { g.t.colour_code_end += 4; })); // not an instruction it runs
    MHF_CHECK(refused([](Game &g) { g.t.decorations += 8; }));
    MHF_CHECK(refused([](Game &g) { g.t.recipe_count = 1000; }));
    MHF_CHECK(refused([](Game &g) { g.t.tree_count = 1; }));
    MHF_CHECK(refused([](Game &g) { g.t.skill_count = 2; }));
    MHF_CHECK(refused([](Game &g) { g.t.combo_rate_count = 1; }));
    MHF_CHECK(refused([](Game &g) { g.t.combo_count = 1; }));
    MHF_CHECK(refused([](Game &g) { g.t.village_shop = g.code.halves({500, 0, 0, 0}); }));
    MHF_CHECK(refused([](Game &g) { g.t.guild_shop = g.code.halves({1}); })); // no end
}

} // namespace

int main() {
    test_texture();
    test_items();
    test_skills();
    test_combinations_and_shops();
    test_damaged();
    return mhf::test::finish("mh4u wiki items");
}
