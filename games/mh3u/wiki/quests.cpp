#include "../../shared/monster_weakness.hpp"
#include "icons.hpp"
#include "wiki.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <set>
#include <stdexcept>

namespace mhf::mh3u::wiki {
namespace {
using View = std::span<const std::uint8_t>;
using Text = std::map<std::string, std::string>;
constexpr auto kMenu = "/arc/ID/ID_stmenu";
constexpr auto kNames = "GUI\\font\\Monster";

Text map_name(Source &source, int map) {
    return source.string("/arc/ID/ID_res", "GUI\\font\\questdata\\QuestMap", map);
}

View take(View &file, std::size_t n) {
    if (file.size() < n) throw std::runtime_error("truncated QTDS quest");
    const auto part = file.first(n);
    file = file.subspan(n);
    return part;
}

// A QTDS text is five length-prefixed UTF-8 strings, not in menu language order.
Text messages(View &file) {
    Text text;
    for (const char *lang : {"en", "fr", "de", "it", "es"}) {
        const auto size = le32(take(file, 4), 0);
        const auto bytes = take(file, size);
        text.emplace(lang, clean_text({reinterpret_cast<const char *>(bytes.data()), size}));
    }
    return text;
}

struct Quest {
    int id;
    Bytes data;
    std::vector<int> large;
};

// The key quests. No table or flag has them: the code that moves the village's and the port's progress on asks, one quest
// at a time, whether it is done (docs/26-wiki-mh3u.md). Their ids are the constants it gives kQuestDone in r1, so this
// follows the constants in the registers through both functions.
constexpr std::uint32_t kQuestDone = 0x0099b62c;
struct Progress {
    std::uint32_t begin, steps, end; // what is asked before `steps` is for something else
};
constexpr std::array<Progress, 2> kProgress{{{0x0060c4c4, 0x0060c644, 0x0060d1c8}, {0x00606f3c, 0x00606f3c, 0x0060793c}}};

std::set<int> key_quests(const Source &source) {
    std::set<int> found;
    for (const auto &[begin, steps, end] : kProgress) {
        const auto before = found.size();
        std::array<std::optional<std::uint32_t>, 16> r;
        for (auto pc = begin; pc < end; pc += 4) {
            const auto w = le32(source.code(pc, 4), 0);
            const auto d = w >> 12 & 15, offset = w & 0xfff;
            if ((w & 0x0f7f0000) == 0x051f0000) { // ldr d, [pc, #offset]
                r[d] = le32(source.code(w & 0x00800000 ? pc + 8 + offset : pc + 8 - offset, 4), 0);
            } else if ((w & 0x0f000000) == 0x0b000000) { // bl
                const auto distance = ((w & 0xffffff) ^ 0x800000) - 0x800000;
                if (pc >= steps && pc + 8 + distance * 4 == kQuestDone) {
                    if (!r[1]) throw std::runtime_error("the key quests do not look as expected");
                    const auto place = *r[1] / 10000, tier = *r[1] % 10000 / 1000; // 1 a quest, 2 an urgent one
                    if (place > 1 || tier < 1 || tier > 2) throw std::runtime_error("the key quests do not look as expected");
                    if (tier == 1) found.insert(static_cast<int>(*r[1]));
                }
                for (const auto k : {0, 1, 2, 3, 12}) r[k].reset();
            } else if ((w & 0x0c000000) == 0 && ((w & 0x02000000) || (w & 0x90) != 0x90)) { // data processing
                const auto op = w >> 21 & 15;
                if (op >= 8 && op <= 11) continue; // tst, teq, cmp, cmn
                std::optional<std::uint32_t> b;
                if (w & 0x02000000) {
                    b = std::rotr(w & 0xff, static_cast<int>(w >> 7 & 30));
                } else if (!(w & 0x10) && r[w & 15]) { // a register, as it is or shifted by a constant (ids are positive)
                    const auto shift = w >> 7 & 31, kind = w >> 5 & 3;
                    if (kind == 0) b = *r[w & 15] << shift;
                    else if (kind != 3 && shift) b = *r[w & 15] >> shift;
                }
                const auto a = r[w >> 16 & 15];
                r[d].reset();
                if (b && op == 13) r[d] = b;
                else if (a && b && op == 4) r[d] = *a + *b;
                else if (a && b && op == 2) r[d] = *a - *b;
                else if (a && b && op == 12) r[d] = *a | *b;
            } else if ((w & 0x0c100000) == 0x04100000) { // another load
                r[d].reset();
            } else if ((w & 0x0e100000) == 0x08100000) { // ldm
                for (unsigned k = 0; k < 16; ++k)
                    if (w >> k & 1) r[k].reset();
            }
        }
        if (found.size() == before) throw std::runtime_error("the key quests do not look as expected");
    }
    return found;
}

std::optional<Quest> write_quest(Json &json, Source &source, View file, const std::set<int> &keys) {
    const auto header = take(file, 8);
    if (le32(header, 0) != 0x53445451 || le32(header, 4) != 5) throw std::runtime_error("unknown QTDS format");
    const auto name = messages(file);
    const int id = le16(take(file, 2), 0);
    if (id < 1100) return std::nullopt; // Internal tutorials and free-roam presets.
    const auto goal = messages(file);
    const auto info = take(file, 24);
    const auto failure = messages(file);
    take(file, 6);
    const auto client = messages(file);
    const auto description = messages(file);
    const auto data = take(file, 442); // Arena equipment follows this common block.
    Quest q{id, Bytes(data.begin(), data.end()), {}};
    for (std::size_t i = 10; i < 65; i += 11) {
        const int monster = le16(data, i);
        if (monster && std::find(q.large.begin(), q.large.end(), monster) == q.large.end()) q.large.push_back(monster);
    }
    const char *group = id >= 60000 ? "arena" : id >= 11000 ? "port" : "village";
    json.begin_object().value("id", id).value("group", group).value("level", info[0]);
    json.value("keyQuest", keys.contains(id));
    json.value("fee", le32(data, 327)).value("reward", le32(data, 331)).value("minutes", le16(info, 22)).value("map", info[1]);
    json.text("mapName", map_name(source, info[1]));
    // Do not turn a repel threshold or just one of several objectives into a kill count.
    const int type = data[405];
    if ((type == 1 || type == 129 || type == 2) && !le16(data, 413) && q.large.size() <= 1) {
        json.begin_object("target").value("kind", type == 2 ? "item" : "monster");
        json.value("id", le16(data, 409)).value("count", le16(data, 411)).end_object();
    }
    json.begin_object("text");
    for (const auto &l : source.languages()) {
        if (!name.contains(l.code)) continue;
        json.begin_object(l.code).value("name", name.at(l.code)).value("goal", goal.at(l.code));
        json.value("failure", failure.at(l.code)).value("client", client.at(l.code)).value("description", description.at(l.code));
        std::string small;
        for (int monster : {data[0], data[1]}) {
            if (!monster) continue;
            const auto names = source.string(kMenu, kNames, monster);
            if (names.contains(l.code)) {
                if (!small.empty()) small += '\n';
                small += names.at(l.code);
            }
        }
        if (!small.empty()) json.value("monsters", small);
        json.end_object();
    }
    json.end_object().end_object();
    return q;
}

void write_rewards(Json &json, const Quest &q) {
    const View data = q.data;
    json.begin_object().value("id", q.id);
    if (data[347] < 3) json.value("column", data[347]);
    json.begin_array("lists");
    // Two interleaved boxes of 32 slots. Fixed rewards have no draw weight.
    for (std::size_t box : {71, 75}) {
        bool open = false;
        for (auto i = box; i < 327; i += 8) {
            const int item = le16(data, i);
            if (!item) continue;
            if (!open) json.begin_object().value("additional", false).begin_array("items");
            open = true;
            json.begin_array().item(item).item(data[i + 3] ? data[i + 3] : 100).item(data[i + 2]).end_array();
        }
        if (open) json.end_array().end_object();
    }
    json.end_array().end_object();
}

void write_list(Json &json, Source &source) {
    const std::string path = "/arc/quest/eu/quest00.arc";
    const auto keys = key_quests(source);
    std::vector<Quest> quests;
    json.begin_array("quests");
    for (const auto &entry : source.archive(path)) {
        if (entry.type != 0x1bbfd18e) continue;
        const auto file = source.resource(path, entry.name, entry.type);
        if (auto q = write_quest(json, source, file, keys)) quests.push_back(std::move(*q));
    }
    json.end_array().begin_array("questRewards");
    for (const auto &q : quests) write_rewards(json, q);
    json.end_array().begin_array("questMonsters");
    for (const auto &q : quests) {
        json.begin_object().value("id", q.id).begin_array("monsters");
        for (int id : q.large) json.item(id);
        json.end_array().end_object();
    }
    json.end_array();
}

struct Drop { int item, percent, quantity; };
using List = std::vector<Drop>;
using Ranks = std::array<List, 3>;

std::uint32_t pointer(Source &source, std::uint32_t base, unsigned index) {
    return le32(source.code(base + index * 4, 4), 0);
}

// Carving and gathering: u16 percentage, item; terminated by percentage 0xffff.
// Capture and break: u16 item, u8 count, percentage; terminated by item 0.
List drops(Source &source, std::uint32_t address, bool reward = false) {
    List out;
    if (!address) return out;
    int total = 0;
    for (int i = 0; i < 32; ++i, address += 4) {
        const int first = le16(source.code(address, 2), 0);
        if (first == (reward ? 0 : 0xffff)) {
            if (!out.empty() && total != 100) throw std::runtime_error("invalid drop weights");
            return out;
        }
        const auto row = source.code(address, 4);
        total += reward ? row[3] : first;
        if (reward) out.push_back({first, row[3], row[2]});
        else if (first) out.push_back({le16(row, 2), first, 1});
    }
    throw std::runtime_error("unterminated drop list");
}

void write_ranks(Json &json, std::string_view key, const Ranks &ranks, bool quantity = false) {
    if (std::all_of(ranks.begin(), ranks.end(), [](const List &l) { return l.empty(); })) return;
    json.begin_array(key);
    for (const auto &list : ranks) {
        if (list.empty()) {
            json.null();
            continue;
        }
        json.begin_array();
        for (auto d : list) {
            json.begin_array().item(d.item).item(d.percent);
            if (quantity) json.item(d.quantity);
            json.end_array();
        }
        json.end_array();
    }
    json.end_array();
}

void write_drops(Json &json, Source &source, unsigned id) {
    const auto body = pointer(source, 0xc21d98, id);
    const unsigned shiny = le16(source.code(0xc21ef0 + id * 2, 2), 0);
    Ranks carves, tails, shinies;
    std::array<bool, 3> unused{};
    for (unsigned rank = 0; rank < 3; ++rank) {
        const auto base = 0xc1f610 + rank * 0x7e8;
        if (body) {
            const auto part = source.code(body, 18);
            const unsigned index = le16(part, 0);
            carves[rank] = drops(source, pointer(source, base, index));
            // Large monsters have a single dummy entry in unavailable ranks.
            if (le16(part, 2) >= 3 && carves[rank].size() == 1) {
                unused[rank] = true;
                carves[rank].clear();
                continue;
            }
            // A severed part has a second record in the next 101-entry bank.
            // For ids 20 and 70 that record is a horn, not a tail.
            if (id != 20 && id != 70 && le16(part, 16) == index + 101) tails[rank] = drops(source, pointer(source, base, index + 101));
        }
        if (shiny) shinies[rank] = drops(source, pointer(source, base, shiny));
    }
    json.begin_object().value("monster", id);
    write_ranks(json, "carve", carves);
    write_ranks(json, "tail", tails);
    write_ranks(json, "shiny", shinies);
    const unsigned first = le16(source.code(0xb0544a + id * 2, 2), 0);
    const unsigned end = le16(source.code(0xb054f6 + id * 2, 2), 0);
    // The capture slot is followed by the break slots and a separate alternate list.
    if (first < end && end < 203) {
        json.begin_array("rewards");
        for (unsigned slot = first; slot < end; ++slot) {
            Ranks ranks;
            for (unsigned rank = 0; rank < 3; ++rank)
                if (!unused[rank]) ranks[rank] = drops(source, pointer(source, 0xc21f9c, rank * 203 + slot), true);
            if (std::all_of(ranks.begin(), ranks.end(), [](const List &l) { return l.empty(); })) continue;
            json.begin_object();
            if (slot == first) json.value("capture", true);
            else json.value("part", slot - first);
            write_ranks(json, "lists", ranks, true);
            json.end_object();
        }
        json.end_array();
    }
    json.end_object();
}

// The monsters' icons: cells of 54 pixels, nine to a row (read by 0x0051B380).
bool monster_icons(Json &json, Source &source) {
    const auto texture = icon_texture(source, "/arc/ID/ID_com_eng.arc", "GUI\\Texture\\common\\td_icon_m_ID_eng");
    constexpr std::uint32_t kSize = 54, kColumns = 9, kUnknown = 35;
    if (!texture || texture->width < kColumns * kSize || texture->height < kColumns * kSize) return false;
    Sheet sheet{kSize, kColumns, {}};
    for (std::uint32_t n = 0; n < kColumns * kColumns; ++n)
        sheet.squares.push_back(mh4u::wiki::crop(*texture, n % kColumns * kSize, n / kColumns * kSize, kSize, kSize));
    const auto url = sheet.url(source);
    if (url.empty()) return false;
    json.begin_object("monsterIcons").value("size", kSize).value("columns", kColumns).value("count", kColumns * kColumns);
    json.value("unknown", kUnknown).value("sheet", std::string_view(url)).end_object();
    return true;
}

// A monster's own archive has its health, then three tables of 16, 16 and 48 bytes an entry, each after 16 bytes that start
// with its u32 count, then 10 bytes per part (games/shared/monster_weakness.hpp).
void write_weakness(Json &json, Source &source, unsigned id) {
    const std::string number = std::to_string(id), name = "em" + std::string(3 - number.size(), '0') + number;
    const auto path = "/arc/enemy/" + name + ".arc";
    const auto status = source.resource(path, "enemy\\" + name + "\\em_status00", kTypeEnemyStatus);
    source.forget(path);
    constexpr std::size_t kTables = 0xA0, kParts = 8, kPartSize = 10;
    std::size_t at = kTables;
    for (const std::size_t size : {0x10, 0x10, 0x30}) {
        if (at + 4 > status.size()) return;
        at += 0x10 + std::size_t{le32(status, at)} * size;
    }
    if (at > status.size() || status.size() - at < kParts * kPartSize) return;
    games::write_weakness(json, std::span(status).subspan(at, kParts * kPartSize));
}

void write_monsters(Json &json, Source &source) {
    // u16 per monster id: its icon. 0 is Aptonoth's (id 27), and what the ids without one have.
    const bool icons = monster_icons(json, source);
    const auto numbers = icons ? source.code(0xB91572, 2 * 86) : std::span<const std::uint8_t>{};
    // The notebook's order is the note index, not the monster id. Several forms share a page.
    std::map<std::string, std::pair<int, int>> pages;
    const auto &lang = source.languages().front().code;
    const auto book = source.code(0xba338c, 72 * 6);
    for (int page = 0; page < 72; ++page) {
        const auto name = source.string(kMenu, kNames, book[6 * page]);
        if (name.contains(lang)) pages.try_emplace(name.at(lang), page, book[6 * page + 2]);
    }
    std::vector<unsigned> ids;
    json.begin_array("monsters");
    for (unsigned id = 1; id <= 85; ++id) {
        const auto name = source.string(kMenu, kNames, id);
        if (!name.contains(lang)) continue;
        const auto it = pages.find(name.at(lang));
        if (it == pages.end()) continue;
        ids.push_back(id);
        const auto [page, kind] = it->second;
        json.begin_object().value("id", id).text("name", name);
        json.text("kind", source.string(kMenu, kNames, 128 + kind));
        if (icons)
            if (const auto n = le16(numbers, 2 * id); n || id == 27) json.value("icon", n);
        write_weakness(json, source, id);
        const auto note = source.string(kMenu, "GUI\\font\\HNote", id == 71 ? 72 : page);
        if (!note.empty()) json.begin_array("notes").text({}, note).end_array();
        json.end_object();
    }
    json.end_array().begin_array("dropColumns").item("low").item("high").item("g").end_array();
    json.begin_array("monsterDrops");
    for (auto id : ids) write_drops(json, source, id);
    json.end_array();
}

void write_gathering(Json &json, Source &source) {
    // The map's fixed and random point banks each contain lists for multiple ranks.
    // Report their union rather than assigning higher-rank materials to low rank.
    json.begin_array("gathering");
    // Pointer-array extents in this build. Index zero is reserved in each array.
    constexpr std::array<unsigned, 15> fixed{0, 41, 22, 28, 23, 25, 2, 3, 9, 0, 2, 9, 65, 1, 2};
    constexpr std::array<unsigned, 15> random{0, 52, 24, 31, 26, 26, 0, 0, 0, 0, 0, 0, 26, 0, 0};
    for (int map : {1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14, 15}) {
        const unsigned stage = map >= 11 ? map - 1 : map;
        std::set<int> items;
        for (unsigned bank : {stage, stage + 15}) {
            const unsigned count = bank == stage ? fixed[stage] : random[stage];
            if (!count) continue;
            const auto lists = pointer(source, 0xc17a18, bank);
            if (!lists) continue;
            for (unsigned i = 1; i <= count; ++i)
                for (auto d : drops(source, pointer(source, lists, i))) items.insert(d.item);
        }
        if (items.empty()) continue;
        json.begin_object().value("map", map).text("mapName", map_name(source, map));
        json.value("rank", "rank_unspecified").begin_array("items");
        for (int item : items) json.item(item);
        json.end_array().end_object();
    }
    json.end_array();
}
} // namespace

void write_quests(Json &json, Source &source) {
    write_list(json, source);
    write_monsters(json, source);
    write_gathering(json, source);
}

} // namespace mhf::mh3u::wiki
