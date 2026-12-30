// Tests the monster and quest section of the 4 Ultimate wiki (quests.hpp) with synthetic tables and files laid out as the
// game's (no game data).

#include "quests.hpp"
#include "wiki.hpp"

#include "check.hpp"

#include <initializer_list>
#include <map>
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
void set16(Bytes &v, std::size_t o, std::uint32_t x) {
    v.at(o) = static_cast<std::uint8_t>(x);
    v.at(o + 1) = static_cast<std::uint8_t>(x >> 8);
}
void set32(Bytes &v, std::size_t o, std::uint32_t x) {
    set16(v, o, x & 0xFFFF);
    set16(v, o + 2, x >> 16);
}
void put_all16(Bytes &v, std::initializer_list<std::uint32_t> list) {
    for (const std::uint32_t x : list) put16(v, x);
}

struct Resource {
    std::string name;
    std::uint32_t type;
    Bytes data;
};

Bytes make_archive(const std::vector<Resource> &resources) {
    Bytes out = {'A', 'R', 'C', 0};
    put16(out, 0x13);
    put16(out, static_cast<std::uint32_t>(resources.size()));
    put32(out, 0);
    std::size_t at = 12 + resources.size() * 80;
    for (const Resource &r : resources) {
        for (std::size_t n = 0; n < 64; ++n) out.push_back(n < r.name.size() ? static_cast<std::uint8_t>(r.name[n]) : std::uint8_t{0});
        put32(out, r.type);
        put32(out, static_cast<std::uint32_t>(r.data.size()));
        put32(out, static_cast<std::uint32_t>(r.data.size()));
        put32(out, static_cast<std::uint32_t>(at));
        at += r.data.size();
    }
    for (const Resource &r : resources) out.insert(out.end(), r.data.begin(), r.data.end());
    return out;
}

// A text resource with one message per text.
Bytes make_text(const std::vector<std::u16string> &texts) {
    const std::size_t n = texts.size(), messages = 36, commands = messages + n * 8, table = commands + n * 32, strings = table + n * 12;
    Bytes out = {'l', 'm', 'd', 0};
    for (const std::size_t x : {std::size_t{1}, n, n * 2, n, messages, commands, table, strings}) put32(out, static_cast<std::uint32_t>(x));
    for (std::uint32_t i = 0; i < n; ++i) {
        put32(out, 0);
        put32(out, i * 2);
    }
    for (std::uint32_t i = 0; i < n; ++i)
        for (const std::uint32_t x : {1u, i, 0u, 0u, 22u, 0u, 0u, 0u}) put32(out, x);
    std::size_t at = strings;
    for (const auto &t : texts) {
        put32(out, static_cast<std::uint32_t>(at));
        put32(out, static_cast<std::uint32_t>(t.size()));
        put32(out, static_cast<std::uint32_t>(t.size()));
        at += t.size() * 2;
    }
    for (const auto &t : texts)
        for (const char16_t c : t) put16(out, c);
    return out;
}

// A quest: to hunt monster 1, with a sub-quest to break its part 2.
Bytes make_quest(std::uint32_t id, std::uint32_t stars, const std::u16string &name) {
    Bytes f(0x100, 0);
    const auto here = [&f] { return static_cast<std::uint32_t>(f.size()); };
    constexpr std::size_t d = 0xA0;
    set32(f, 0, d);
    f[0x89] = 1; // low rank points
    f[0x8A] = 2; // high rank rewards
    set32(f, d + 4, 100);
    set32(f, d + 8, 900);
    set32(f, d + 0x14, 50);
    set16(f, d + 0x20, id);
    set16(f, d + 0x22, stars);
    f[d + 0x24] = 1;
    set32(f, d + 0x2C, 1);
    set16(f, d + 0x30, 1);
    set16(f, d + 0x32, 1);
    set32(f, d + 0x3C, 0x204);
    set16(f, d + 0x40, 1);
    set16(f, d + 0x42, 2);

    const std::u16string goal = u"Hunt\nit", rest = u"\u00E9\U0001F409", sub = u"Its head";
    std::vector<std::uint32_t> strings;
    for (const auto *s : {&name, &goal, &rest, &rest, &rest, &rest, &sub}) {
        strings.push_back(here());
        for (const char16_t c : *s) put16(f, c);
        put16(f, 0);
    }
    const std::uint32_t language = here();
    for (const std::uint32_t s : strings) put32(f, s);
    set32(f, d + 0x1C, here());
    for (int n = 0; n < 5; ++n) put32(f, language);

    const std::uint32_t main = here();
    put_all16(f, {60, 7, 2, 40, 8, 1, 0xFFFF, 0});
    const std::uint32_t repel = here();
    put_all16(f, {100, 9, 1, 0xFFFF});
    set32(f, 0x1C, here());
    set32(f, 0x24, here()); // the sub-quest's are the main ones
    put32(f, 0x8000);
    put32(f, main);
    put32(f, 4);
    put32(f, repel);
    put32(f, 0xFFFF);
    set32(f, 0x20, here());
    put32(f, 0x8003);
    put32(f, repel);
    put32(f, 0xFFFF);

    const auto spawn = [&f](std::uint32_t monster) {
        put32(f, monster);
        put32(f, 1);
        for (int n = 0; n < 8; ++n) put32(f, 0);
    };
    const std::uint32_t wave = here();
    spawn(1);
    spawn(2);
    spawn(1);
    put32(f, 0xFFFFFFFF);
    set32(f, 0x28, here());
    put32(f, wave);
    put32(f, 0);
    set32(f, 0x30, here());
    put32(f, 30);
    spawn(3);
    put32(f, 0xFFFF);
    return f;
}

// Three lists for fixed points, one for random ones; the second is used by no point.
Bytes gather_lists() {
    Bytes f(0x24, 0);
    set32(f, 0x10, 3);
    const auto list = [&f](std::size_t base, std::size_t entry, std::initializer_list<std::uint32_t> drops) {
        set32(f, base + entry * 8, static_cast<std::uint32_t>(f.size() - base));
        set32(f, base + entry * 8 + 4, static_cast<std::uint32_t>(drops.size()));
        for (const std::uint32_t item : drops) {
            put16(f, 50 | 1 << 8);
            put16(f, item);
        }
        put32(f, 0xFF);
    };
    f.resize(0x24 + 24);
    list(0x24, 0, {5, 6});
    list(0x24, 1, {77});
    list(0x24, 2, {5, 4});
    const std::size_t random = f.size();
    set32(f, 0x18, static_cast<std::uint32_t>(random - 0x24));
    set32(f, 0x1C, 1);
    f.resize(random + 8);
    list(random, 0, {9});
    return f;
}
Bytes gather_points() {
    Bytes f(0x34 + 8 + 72, 0);
    set32(f, 8, 1);
    set32(f, 0x34, 8);
    set32(f, 0x38, 2);
    set32(f, 0x34 + 8 + 36, 2); // the second point has the third list
    const std::size_t slots = f.size();
    set32(f, 0x28, static_cast<std::uint32_t>(slots - 0x34));
    put32(f, 8);
    put32(f, 1);
    put32(f, 16);
    put32(f, 1);
    f.push_back(100); // weight, list, 4 more
    f.resize(f.size() + 5);
    return f;
}

struct Game {
    Bytes code;
    QuestTables tables;
    std::map<std::string, Bytes> files;

    std::uint32_t here() const { return kCodeBase + static_cast<std::uint32_t>(code.size()); }

    // Monsters: 0 none, 1 with everything, 2 slain only, 3 another form of 1, 4 not in the notebook.
    Game() {
        tables.monster_count = 5;
        tables.icon_count = 4;
        tables.icons = here();
        code = {0, 3, 0x7F, 0, 0x7F, 0, 0, 0};
        tables.notebook = here();
        tables.notebook_count = 2;
        tables.first_kind = 1;
        tables.hidden_kind = 99;
        for (const int x : {1, 1, 3, 0, 0, 0, 0, 0, 2, 0, 5, 0, 0, 0, 1, 1}) code.push_back(static_cast<std::uint8_t>(x));
        tables.frenzy_items = {50, 51, 52, 53, 54, 55};
        const auto rewards = [this](std::initializer_list<std::uint32_t> list) {
            const std::uint32_t at = here();
            put_all16(code, list);
            put16(code, 0xFFFF);
            return at;
        };
        const std::uint32_t low = rewards({70, 10, 1, 30, 11, 2}), frenzy = rewards({100, 50, 1}), none = rewards({0, 0, 0});
        // Monster 1: the capture, frenzy, a part, an empty row. Monster 2 (and 4): one part.
        tables.reward_lists = here();
        tables.reward_list_count = 24;
        for (const std::uint32_t p : {0u, low, 0u, low, 0u, frenzy, frenzy, frenzy, 0u, low, low, low, 0u, none, none, none, 0u, low, 0u, 0u,
                                      0u, low, 0u, 0u})
            put32(code, p);
        tables.reward_index = here();
        for (const std::uint32_t p : {0xFFFFFFFFu, 0u, 16u, 0xFFFFFFFFu, 20u}) put32(code, p);
        const auto carve = [this](std::initializer_list<std::uint32_t> list) {
            const std::uint32_t at = here();
            for (const std::uint32_t x : list) put32(code, x);
            put32(code, 0xFFFF);
            return at;
        };
        const std::uint32_t body = carve({60 | 1 << 8 | 20 << 16, 40 | 2 << 8 | 21 << 16}), tail = carve({100 | 1 << 8 | 22 << 16});
        tables.carve_lists = here();
        for (const std::uint32_t p : {body, body, 0u, 0u, tail, 0u, 0u, tail}) put32(code, p);
        tables.first_tail = 4;
        tables.first_other = 8;
        const std::uint32_t points = here();
        for (const std::uint32_t list : {0u, 4u, 0u}) {
            put16(code, list);
            code.resize(code.size() + 14);
        }
        tables.carve_points_end = here();
        tables.carve_points = here();
        for (const std::uint32_t p : {0u, points, points + 32, 0u, 0u}) put32(code, p);
        tables.shiny = here();
        put_all16(code, {0xFFFF, 4, 0xFFFF, 0xFFFF, 0xFFFF});
        tables.capture_draws = {32, 32, 8};
        tables.break_draws = {32};
        tables.map_count = 1;

        const std::vector<std::u16string> monsters = {u"-", u"Drake", u"Titan", u"Drake", u"Stranger"};
        const auto text = [](const char *folder, const char *name, const std::vector<std::u16string> &strings) {
            return Resource{std::string(folder) + "\\msg\\" + name + "_" + folder, kTypeText, make_text(strings)};
        };
        files["/eng/data/core_common.arc"] = make_archive({
            text("eng", "emName", monsters),
            text("eng", "emExp", {u"-", u"It bites.", u"DUMMY", u"Invalid Message", u""}),
            text("eng", "common\\HunterNote", {u"?", u"Giant", u"Dragon"}),
            text("eng", "common\\mapName", {u"-", u"Hills"}),
        });
        files["/fre/data/core_common.arc"] = make_archive({text("fre", "emName", monsters)});
        const Bytes quest = make_quest(10801, 8, u"First");
        files["/loc/data/quest00.arc"] = make_archive({{"loc\\quest\\m10801", kTypeQuest, quest}, {"other", kTypeTexture, {1}}});
        files["/loc/data/quest01.arc"] = make_archive({{"loc\\quest\\m10801", kTypeQuest, quest},
                                                       {"loc\\quest\\m00201", kTypeQuest, make_quest(201, 2, u"Second")},
                                                       {"loc\\quest\\m45100", kTypeQuest, make_quest(45100, 1, u"")},
                                                       {"loc\\quest\\m00351", kTypeQuest, make_quest(351, 1, u"???")}});
        files["/loc/data/m01.arc"] = make_archive({{"stage\\m01d\\m01d", 0x52776ab1, gather_points()},
                                                   {"stage\\m01d\\m01d", 0x25fd693f, gather_lists()},
                                                   {"stage\\m01d\\m01d_high", 0x25fd693f, gather_lists()}});
    }

    // A release of one language: its files are outside the languages' folders, and it calls its unused quests otherwise.
    void make_japanese() {
        files.clear();
        const auto text = [](const char *name, const std::vector<std::u16string> &strings) {
            return Resource{std::string("msg\\") + name + "_jpn", kTypeText, make_text(strings)};
        };
        files["/data/core_common.arc"] = make_archive({
            text("emName", {u"-", u"Drake", u"Titan", u"Drake", u"Stranger"}),
            text("emExp", {u"-", u"It bites.", u"dummy", u"\uFF10\uFF11\uFF12\uFF13", u""}),
            text("common\\HunterNote", {u"?", u"Giant", u"Dragon"}),
            text("common\\mapName", {u"-", u"Hills"}),
        });
        files["/data/quest00.arc"] = make_archive({{"quest\\m00201", kTypeQuest, make_quest(201, 2, u"Second")},
                                                   {"quest\\m00351", kTypeQuest, make_quest(351, 1, u"\uFF1F\uFF1F\uFF1F")},
                                                   {"quest\\m00001", kTypeQuest, make_quest(1, 1, u"\u25A0gallery")},
                                                   {"quest\\m45100", kTypeQuest, make_quest(45100, 1, u"\u30EC\u30D9\u30EB\u30AF\u30A8\u30B9\u30C8" u"00")}});
        files["/data/m01.arc"] = make_archive({{"stage\\m01d\\m01d", 0x52776ab1, gather_points()},
                                               {"stage\\m01d\\m01d", 0x25fd693f, gather_lists()},
                                               {"stage\\m01d\\m01d_high", 0x25fd693f, gather_lists()}});
    }

    std::string write(std::vector<Source::Language> languages = {{"en", "eng"}, {"fr", "fre"}}) const {
        Input input;
        input.code = code;
        input.file = [this](const std::string &path) {
            const auto it = files.find(path);
            return it == files.end() ? Bytes{} : it->second;
        };
        input.inflate = [](std::span<const std::uint8_t> data, std::size_t) { return Bytes(data.begin(), data.end()); };
        Source source(input, std::move(languages));
        Json json;
        json.begin_object();
        write_quests(json, source, tables);
        json.end_object();
        return json.str();
    }
};

bool has(const std::string &json, std::string_view part) {
    const bool found = json.find(part) != std::string::npos;
    if (!found) std::printf("missing: %.*s\n", static_cast<int>(part.size()), part.data());
    return found;
}
std::size_t count(const std::string &json, std::string_view part) {
    std::size_t n = 0;
    for (std::size_t at = json.find(part); at != std::string::npos; at = json.find(part, at + 1)) ++n;
    return n;
}

void test_monsters(const std::string &json) {
    MHF_CHECK(has(json, R"({"id":1,"name":{"en":"Drake","fr":"Drake"},"kind":{"en":"Dragon"},"notes":[{"en":"It bites."}],"icon":3})"));
    // Icon 0x7F is none; "DUMMY" and "Invalid Message" are no notes; a form has the kind of its name.
    MHF_CHECK(has(json, R"({"id":2,"name":{"en":"Titan","fr":"Titan"},"kind":{"en":"Giant"}})"));
    MHF_CHECK(has(json, R"({"id":3,"name":{"en":"Drake","fr":"Drake"},"kind":{"en":"Dragon"},"icon":0})"));
    MHF_CHECK(has(json, R"({"id":4,"name":{"en":"Stranger","fr":"Stranger"}}])"));
}

void test_drops(const std::string &json) {
    MHF_CHECK(has(json, R"("dropColumns":["low","high","g"])"));
    MHF_CHECK(has(json, R"({"monster":1,"carve":[[[20,60],[21,40,2]],null,null],"tail":[null,null,[[22,100]]],"shiny":[null,null,[[22,100]]],)"
                        R"("frenzy":[[[50,100,1]],[[50,100,1]],[[50,100,1]]],"rewards":[)"
                        R"({"capture":true,"lists":[[[10,70,1],[11,30,2]],null,[[10,70,1],[11,30,2]]]},)"
                        R"({"part":2,"name":{"en":"Its head","fr":"Its head"},"lists":)"));
    // Slain only: its first row is a part. Not in the notebook: its first row could be either.
    MHF_CHECK(has(json, R"({"monster":2,"carve":[[[20,60],[21,40,2]],null,null],"rewards":[{"part":0,"lists":[[[10,70,1],[11,30,2]],null,null]}]})"));
    MHF_CHECK(count(json, R"({"monster":)") == 2);
    MHF_CHECK(has(json, R"("captureDraws":[32,32,8],"breakDraws":[32])"));
}

void test_quests(const std::string &json) {
    // Once each, by number, without those that have no name; the Elder Hall's levels from 1.
    // (Outside the macro: MSVC cannot make a string of a raw string that holds a backslash.)
    const std::string first =
        R"("quests":[{"id":201,"group":"caravan","level":2,"fee":100,"reward":900,"minutes":50,"map":1,"mapName":{"en":"Hills"},)"
        R"("target":{"kind":"monster","id":1,"count":1},"text":{"en":{"name":"Second","goal":"Hunt\nit","failure":")"
        "\xC3\xA9\xF0\x9F\x90\x89\"";
    MHF_CHECK(has(json, first));
    MHF_CHECK(has(json, R"({"id":10801,"group":"g","level":1,)") && count(json, R"("group":)") == 2);
    MHF_CHECK(has(json, R"("questRewards":[{"id":201,"column":1,"lists":[{"additional":false,"items":[[7,60,2],[8,40,1]]},)"
                        R"({"additional":false,"repel":true,"items":[[9,100,1]]},{"additional":true,"items":[[9,100,1]]}]})"));
    MHF_CHECK(count(json, R"("subquest")") == 0);
    MHF_CHECK(has(json, R"("questMonsters":[{"id":201,"monsters":[1,2],"intruders":[[3,30]]})"));
}

void test_japanese() {
    Game game;
    game.make_japanese();
    const std::string json = game.write({{"ja", "jpn", true}});
    MHF_CHECK(has(json, R"({"id":1,"name":{"ja":"Drake"},"kind":{"ja":"Dragon"},"notes":[{"ja":"It bites."}],"icon":3})"));
    MHF_CHECK(has(json, R"({"id":2,"name":{"ja":"Titan"},"kind":{"ja":"Giant"}})"));
    MHF_CHECK(has(json, R"({"id":3,"name":{"ja":"Drake"},"kind":{"ja":"Dragon"},"icon":0})"));
    MHF_CHECK(has(json, R"("quests":[{"id":201,)") && count(json, R"("group":)") == 1);
    MHF_CHECK(has(json, R"("text":{"ja":{"name":"Second",)") && count(json, R"("en":)") == 0);
    MHF_CHECK(has(json, R"("part":2,"name":{"ja":"Its head"})"));
    // Forms told by number: one that has another name than its species, and one that is not the monster it is named as.
    game.tables.forms = {{{4, 2}, {3, 0}}};
    const std::string forms = game.write({{"ja", "jpn", true}});
    MHF_CHECK(has(forms, R"({"id":3,"name":{"ja":"Drake"},"icon":0})"));
    MHF_CHECK(has(forms, R"({"id":4,"name":{"ja":"Stranger"},"kind":{"ja":"Giant"}})"));
    MHF_CHECK(has(json, R"("gathering":[{"map":1,"mapName":{"ja":"Hills"},"rank":"low","items":[4,5,6,9]}])"));
}

void test_gathering(const std::string &json) {
    // Only the ranks the map has quests of, and the lists its points use.
    MHF_CHECK(has(json, R"("gathering":[{"map":1,"mapName":{"en":"Hills"},"rank":"low","items":[4,5,6,9]}])"));
}

void test_damaged() {
    const auto throws = [](const Game &game) {
        try {
            (void)game.write();
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    };
    // A quest file cut anywhere says so rather than being read past its end.
    const Bytes quest = make_quest(10801, 8, u"First");
    Game game;
    bool all = true;
    for (std::size_t n = 0; n < quest.size(); n += 3) {
        game.files["/loc/data/quest00.arc"] = make_archive({{"q", kTypeQuest, Bytes(quest.begin(), quest.begin() + static_cast<std::ptrdiff_t>(n))}});
        all = all && throws(game);
    }
    MHF_CHECK(all);
    Game lists;
    Bytes cut = gather_lists();
    cut.resize(cut.size() - 4);
    lists.files["/loc/data/m01.arc"] = make_archive({{"stage\\m01d\\m01d", 0x52776ab1, gather_points()}, {"stage\\m01d\\m01d", 0x25fd693f, cut}});
    MHF_CHECK(throws(lists));
    Game table;
    table.tables.reward_index = kCodeBase + static_cast<std::uint32_t>(table.code.size()) - 4;
    MHF_CHECK(throws(table));
}

} // namespace

int main() {
    const std::string json = Game().write();
    MHF_CHECK(json.find("\"monsterIcons\"") == std::string::npos); // no sheet in this copy
    test_monsters(json);
    test_drops(json);
    test_quests(json);
    test_gathering(json);
    test_japanese();
    test_damaged();
    return mhf::test::finish("test_wiki_quests");
}
