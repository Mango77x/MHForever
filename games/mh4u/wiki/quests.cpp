#include "quests.hpp"

#include "../../shared/monster_weakness.hpp"
#include "texture.hpp"
#include "wiki.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace mhf::mh4u::wiki {
namespace {

using Text = std::map<std::string, std::string>;
using View = std::span<const std::uint8_t>;

constexpr std::uint32_t kTypeGatherLists = 0x25fd693f, kTypeGatherPoints = 0x52776ab1;
constexpr int kRanks = 3; // the drop columns: low, high and G rank (the game counts them from 1)
constexpr std::uint16_t kEnd = 0xFFFF;

// `size` bytes of a file; throws outside it.
View part(View file, std::size_t offset, std::size_t size) {
    if (offset > file.size() || size > file.size() - offset) throw std::runtime_error("a quest or map file is damaged");
    return file.subspan(offset, size);
}
std::uint8_t u8(View file, std::size_t offset) { return part(file, offset, 1)[0]; }
std::uint16_t u16(View file, std::size_t offset) { return le16(part(file, offset, 2), 0); }
std::uint32_t u32(View file, std::size_t offset) { return le32(part(file, offset, 4), 0); }

struct Drop {
    int item, percent, quantity;
};
using Drops = std::vector<Drop>;
using Ranks = std::array<Drops, kRanks>;

// A list of rewards: percent, item, quantity (16 bits each) up to 0xFFFF. An unused list has one entry of zeroes.
template <class Read> Drops read_rewards(const Read &read) {
    Drops out;
    for (std::uint32_t n = 0;; ++n) {
        const int percent = read(n * 6);
        if (percent == kEnd) return out;
        const Drop drop{read(n * 6 + 2), percent, read(n * 6 + 4)};
        if (percent != 0) out.push_back(drop);
    }
}

bool any(const Ranks &ranks) {
    return std::any_of(ranks.begin(), ranks.end(), [](const Drops &l) { return !l.empty(); });
}

// [item, percent, quantity]...; a carve's quantity is left out when it is 1.
void write_drops(Json &json, std::string_view key, const Drops &list, bool quantity) {
    json.begin_array(key);
    for (const Drop &d : list) {
        json.begin_array().item(d.item).item(d.percent);
        if (quantity || d.quantity != 1) json.item(d.quantity);
        json.end_array();
    }
    json.end_array();
}

void write_ranks(Json &json, std::string_view key, const Ranks &ranks, bool quantity) {
    json.begin_array(key);
    for (const Drops &list : ranks) {
        if (list.empty()) json.null();
        else write_drops(json, {}, list, quantity);
    }
    json.end_array();
}

const std::string *english(const Source &source, const Text &text) {
    const auto it = text.find(source.languages().front().code);
    return it == text.end() ? nullptr : &it->second;
}

// ------------------------------------------------------------------ monsters

struct Notebook {
    int kind;
    bool capturable;
};

struct Monsters {
    std::vector<int> ids;
    std::map<int, Text> names;
    std::map<int, Notebook> notebook;
};

Monsters read_monsters(Source &source, const QuestTables &t) {
    Monsters out;
    for (int id = 0; id < static_cast<int>(t.monster_count); ++id) {
        if (std::find(t.not_monsters.begin(), t.not_monsters.end(), id) != t.not_monsters.end()) continue;
        out.ids.push_back(id);
        out.names.emplace(id, source.string("core_common", "msg\\emName", static_cast<std::size_t>(id)));
    }
    // Monster id, kind, size, 0, then two halves of its picture, whether it is only slain, and whether it has no size.
    const auto records = source.code(t.notebook, std::size_t{t.notebook_count} * 8);
    std::map<std::string, Notebook> by_name;
    for (std::size_t n = 0; n < t.notebook_count; ++n) {
        const auto r = records.subspan(n * 8, 8);
        const Notebook entry{r[0] == t.hidden_kind ? -1 : r[1], r[6] == 0};
        out.notebook.emplace(r[0], entry);
        if (const auto name = out.names.find(r[0]); name != out.names.end())
            if (const auto *text = english(source, name->second)) by_name.emplace(*text, entry);
    }
    std::set<int> settled;
    for (const auto &[form, species] : t.forms) {
        if (form == 0) continue;
        settled.insert(form);
        if (const auto it = out.notebook.find(species); species != 0 && it != out.notebook.end()) out.notebook.emplace(form, Notebook{it->second});
    }
    // The notebook has one entry for all the forms of a monster that share its name.
    for (const auto &[id, name] : out.names) {
        const auto *text = settled.contains(id) ? nullptr : english(source, name);
        if (!text) continue;
        if (const auto it = by_name.find(*text); it != by_name.end()) out.notebook.emplace(id, it->second);
    }
    return out;
}

// The sheet's 36-pixel icons by number: seven a row in its left half, and from the 99th in its right half.
void write_icons(Json &json, Source &source, const QuestTables &t) {
    constexpr std::uint32_t kSize = 36, kColumns = 7, kLeft = 98, kRight = 99, kRightX = 256;
    const Bytes file = source.texture("core_common", "lyt\\common\\texture\\cmn_micon_BM_MQ_NOMIP");
    const auto image = file.empty() ? std::nullopt : decode_texture(file);
    if (!image || !source.input().encode_png) return;
    const std::uint32_t rows = (t.icon_count + kColumns - 1) / kColumns, width = kColumns * kSize;
    std::vector<std::uint32_t> sheet(std::size_t{width} * rows * kSize);
    for (std::uint32_t n = 0; n < t.icon_count; ++n) {
        if (n >= kLeft && n < kRight) continue;
        const std::uint32_t cell = n < kLeft ? n : n - kRight;
        const Image icon = crop(*image, (n < kLeft ? 0 : kRightX) + cell % kColumns * kSize, cell / kColumns * kSize, kSize, kSize);
        for (std::uint32_t y = 0; y < kSize; ++y)
            std::copy_n(icon.rgba.begin() + y * kSize, kSize,
                        sheet.begin() + static_cast<std::ptrdiff_t>((std::size_t{n / kColumns} * kSize + y) * width + n % kColumns * kSize));
    }
    const Bytes png = source.input().encode_png(width, rows * kSize, sheet);
    if (png.empty()) return;
    json.begin_object("monsterIcons").value("size", kSize).value("columns", kColumns).value("count", t.icon_count).value("unknown", 0);
    json.value("sheet", std::string_view("data:image/png;base64," + base64(png))).end_object();
}

// A monster's tuning has the offset of its parts (games/shared/monster_weakness.hpp) at +28, or at +24 when that one is 0.
void write_weakness(Json &json, Source &source, int id) {
    const std::string number = std::to_string(id), name = "em" + std::string(3 - std::min<std::size_t>(number.size(), 3), '0') + number;
    const Bytes tune = source.resource("/data/em_data.arc", "enemy\\" + name + "\\data\\" + name, kTypeEnemyTune);
    if (tune.size() < 32) return;
    constexpr std::size_t kParts = 8, kPartSize = 10;
    const std::size_t at = le32(tune, 28) ? le32(tune, 28) : le32(tune, 24);
    if (at == 0 || at > tune.size() || tune.size() - at < kParts * kPartSize) return;
    games::write_weakness(json, std::span(tune).subspan(at, kParts * kPartSize));
}

void write_monsters(Json &json, Source &source, const QuestTables &t, const Monsters &monsters) {
    const auto icons = source.code(t.icons, t.monster_count);
    json.begin_array("monsters");
    for (const int id : monsters.ids) {
        json.begin_object().value("id", id).text("name", monsters.names.at(id));
        if (const auto it = monsters.notebook.find(id); it != monsters.notebook.end() && it->second.kind >= 0) {
            const Text kind = source.string("core_common", "msg\\common\\HunterNote", t.first_kind + static_cast<std::size_t>(it->second.kind));
            if (!kind.empty()) json.text("kind", kind);
        }
        const Text notes = source.string("core_common", "msg\\emExp", static_cast<std::size_t>(id));
        const auto *text = english(source, notes);
        // What the game's file has for a monster without notes (in Japanese, "dummy" or full-width digits to fill the page).
        constexpr std::string_view kDigitsJa = "\xEF\xBC\x90\xEF\xBC\x91\xEF\xBC\x92";
        if (text && !text->empty() && *text != "DUMMY" && *text != "dummy" && *text != "Invalid Message" && !text->starts_with(kDigitsJa))
            json.begin_array("notes").text({}, notes).end_array();
        if (icons[static_cast<std::size_t>(id)] < t.icon_count) json.value("icon", static_cast<int>(icons[static_cast<std::size_t>(id)]));
        write_weakness(json, source, id);
        json.end_object();
    }
    json.end_array();
}

// ------------------------------------------------------------------ quests

// The game's order of the languages in a quest file (4G has the same five, all of them its Japanese), and of the texts
// in a language.
constexpr std::array<std::string_view, 5> kQuestLanguages = {"en", "fr", "es", "de", "it"};
enum QuestText { kName, kGoal, kFailure, kDescription, kMonsters, kClient, kSubGoal, kQuestTexts };

struct Objective {
    std::uint32_t type{};
    int id{}, count{};
};

struct RewardBox {
    bool additional{}, repel{}, subquest{};
    Drops items;
};

struct Quest {
    int id{}, stars{}, map{}, minutes{}, fee{}, reward{};
    int rank{};   // of its rewards: 1 low, 2 high, 3 G, 0 none
    int gather{}; // of its map's gathering points: 1 low, 2 high, 3 G, 4 arena, 0 none
    std::map<std::string, std::array<std::string, kQuestTexts>> text;
    Objective objective, sub;
    std::vector<RewardBox> boxes;
    std::vector<int> large;
    std::vector<std::pair<int, int>> intruders; // monster, percent
};

// UTF-16LE up to a zero, as UTF-8.
std::string read_string(View file, std::size_t at) {
    std::string out;
    const auto put = [&out](std::uint32_t c) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | c >> 18);
            out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    };
    for (;; at += 2) {
        const std::uint32_t c = u16(file, at);
        if (c == 0) return clean_text(out);
        if (c < 0xD800 || c > 0xDFFF) {
            put(c);
        } else if (const std::uint32_t low = c < 0xDC00 ? u16(file, at + 2) : 0u; low >= 0xDC00 && low <= 0xDFFF) {
            put(0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00));
            at += 2;
        } else {
            put(0xFFFD);
        }
    }
}

// A quest's reward lists: a kind and a pointer each, up to kind 0xFFFF.
void read_boxes(View file, std::uint32_t at, bool additional, bool subquest, std::vector<RewardBox> &out) {
    constexpr std::uint16_t kRepel = 4;
    for (; u16(file, at) != kEnd; at += 8) {
        const std::uint32_t list = u32(file, at + 4);
        RewardBox box{additional, u16(file, at) == kRepel, subquest,
                      read_rewards([&](std::uint32_t o) { return u16(file, list + std::size_t{o}); })};
        if (!box.items.empty()) out.push_back(std::move(box));
    }
}

// `only`: the language of a release that has one.
Quest read_quest(View file, std::string_view only) {
    constexpr std::size_t kSpawn = 40;
    Quest q;
    const std::uint32_t d = u32(file, 0);
    q.gather = u8(file, 0x89);
    q.rank = u8(file, 0x8A);
    q.fee = static_cast<int>(u32(file, d + std::size_t{4}));
    q.reward = static_cast<int>(u32(file, d + std::size_t{8}));
    q.minutes = static_cast<int>(u32(file, d + std::size_t{0x14}));
    q.id = u16(file, d + std::size_t{0x20});
    q.stars = u16(file, d + std::size_t{0x22});
    q.map = u8(file, d + std::size_t{0x24});
    const auto objective = [&](std::size_t o) { return Objective{u32(file, d + o), u16(file, d + o + 4), u16(file, d + o + 6)}; };
    q.objective = objective(0x2C);
    q.sub = objective(0x3C);
    const std::uint32_t languages = u32(file, d + std::size_t{0x1C});
    for (std::size_t l = 0; l < (only.empty() ? kQuestLanguages.size() : 1); ++l) {
        const std::uint32_t strings = u32(file, languages + l * 4);
        auto &text = q.text[std::string(only.empty() ? kQuestLanguages[l] : only)];
        for (std::size_t n = 0; n < text.size(); ++n) text[n] = read_string(file, u32(file, strings + n * 4));
    }
    // The main rewards, the additional ones, and the sub-quest's (often the main ones again).
    const std::array<std::uint32_t, 3> boxes = {u32(file, 0x1C), u32(file, 0x20), u32(file, 0x24)};
    for (std::size_t n = 0; n < boxes.size(); ++n)
        if (boxes[n] != 0 && (n != 2 || (q.sub.type != 0 && boxes[2] != boxes[0]))) read_boxes(file, boxes[n], n != 0, n == 2, q.boxes);
    // The large monsters: a list per wave, a monster a record, up to monster 0xFFFFFFFF.
    for (std::uint32_t wave = u32(file, 0x28); const std::uint32_t list = u32(file, wave); wave += 4)
        for (std::size_t at = list; u32(file, at) != 0xFFFFFFFF; at += kSpawn) {
            const int monster = static_cast<int>(u32(file, at));
            if (monster != 0 && std::find(q.large.begin(), q.large.end(), monster) == q.large.end()) q.large.push_back(monster);
        }
    // Those that may come besides: a percentage before each record.
    for (std::size_t at = u32(file, 0x30); u32(file, at) != 0xFFFF; at += 4 + kSpawn)
        if (u32(file, at) != 0 && u32(file, at + 8) != 0) q.intruders.emplace_back(static_cast<int>(u32(file, at + 4)), static_cast<int>(u32(file, at)));
    return q;
}

// The quests the game does not offer: without a name or "???"; in Japanese, "???" in full width and what the makers
// called them ("for the gallery", "level quest 00").
bool offered(const std::string &name) {
    constexpr std::array<std::string_view, 4> kUnused = {"???", "\xEF\xBC\x9F\xEF\xBC\x9F\xEF\xBC\x9F", "\xE2\x96\xA0",
                                                         "\xE3\x83\xAC\xE3\x83\x99\xE3\x83\xAB\xE3\x82\xAF\xE3\x82\xA8\xE3\x82\xB9\xE3\x83\x88"};
    return !name.empty() && std::none_of(kUnused.begin(), kUnused.end(), [&](std::string_view start) { return name.starts_with(start); });
}

std::vector<Quest> read_quests(Source &source) {
    std::vector<Quest> out;
    std::set<int> seen;
    const auto &language = source.languages().front();
    const std::string only = language.only ? language.code : std::string{};
    for (const char *archive : {"quest00", "quest01"}) {
        const std::string path = source.shared_path(archive);
        const std::vector<ArchiveEntry> entries = source.archive(path);
        for (const ArchiveEntry &e : entries) {
            if (e.type != kTypeQuest) continue;
            Quest q = read_quest(source.resource(path, e.name, e.type), only);
            // Both archives have a few of the quests.
            if (offered(q.text.at(language.code)[kName]) && seen.insert(q.id).second) out.push_back(std::move(q));
        }
    }
    std::sort(out.begin(), out.end(), [](const Quest &a, const Quest &b) { return a.id < b.id; });
    return out;
}

// Where a quest is taken, by its number.
std::string_view group_of(int id) {
    if (id < 100) return "training";
    if (id < 10000) return "caravan";
    if (id < 10800) return "gathering";
    if (id < 20000) return "g";
    return id < 45000 ? "arena" : "expedition";
}

void write_quest_list(Json &json, Source &source, const std::vector<Quest> &quests) {
    json.begin_array("quests");
    for (const Quest &q : quests) {
        const std::string_view group = group_of(q.id);
        // The Elder Hall's quests are the 8th to 10th stars in the file, G1 to G3 in the game.
        json.begin_object().value("id", q.id).value("group", group).value("level", group == "g" ? q.stars - 7 : q.stars);
        json.value("fee", q.fee).value("reward", q.reward).value("minutes", q.minutes).value("map", q.map);
        if (const Text name = source.string("core_common", "msg\\common\\mapName", static_cast<std::size_t>(q.map)); !name.empty())
            json.text("mapName", name);
        const bool monster = (q.objective.type & 1) != 0;
        if (q.objective.id != 0 && (monster || q.objective.type == 2)) {
            json.begin_object("target").value("kind", std::string_view(monster ? "monster" : "item"));
            json.value("id", q.objective.id).value("count", q.objective.count).end_object();
        }
        json.begin_object("text");
        for (const auto &language : source.languages()) {
            const auto it = q.text.find(language.code);
            if (it == q.text.end()) continue;
            const auto &s = it->second;
            json.begin_object(language.code).value("name", std::string_view(s[kName])).value("goal", std::string_view(s[kGoal]));
            json.value("failure", std::string_view(s[kFailure])).value("description", std::string_view(s[kDescription]));
            json.value("monsters", std::string_view(s[kMonsters])).value("client", std::string_view(s[kClient]));
            if (q.sub.type != 0) json.value("subGoal", std::string_view(s[kSubGoal]));
            json.end_object();
        }
        json.end_object().end_object();
    }
    json.end_array();

    json.begin_array("questRewards");
    for (const Quest &q : quests) {
        if (q.boxes.empty() && (q.rank < 1 || q.rank > kRanks)) continue;
        json.begin_object().value("id", q.id);
        if (q.rank >= 1 && q.rank <= kRanks) json.value("column", q.rank - 1);
        json.begin_array("lists");
        for (const RewardBox &box : q.boxes) {
            json.begin_object().value("additional", box.additional);
            if (box.repel) json.value("repel", true);
            if (box.subquest) json.value("subquest", true);
            write_drops(json, "items", box.items, true);
            json.end_object();
        }
        json.end_array().end_object();
    }
    json.end_array();

    json.begin_array("questMonsters");
    for (const Quest &q : quests) {
        if (q.large.empty() && q.intruders.empty()) continue;
        json.begin_object().value("id", q.id).begin_array("monsters");
        for (const int id : q.large) json.item(id);
        json.end_array();
        if (!q.intruders.empty()) {
            json.begin_array("intruders");
            for (const auto &[id, percent] : q.intruders) json.begin_array().item(id).item(percent).end_array();
            json.end_array();
        }
        json.end_object();
    }
    json.end_array();
}

// ------------------------------------------------------------------ monster drops

// A carving or shiny list by rank: percent, quantity (8 bits each) and item, up to 0xFFFF.
Ranks read_carves(const Source &source, const QuestTables &t, std::uint32_t first) {
    Ranks out;
    const auto pointers = source.code(t.carve_lists + first * 4, (kRanks + 1) * 4);
    for (std::size_t rank = 0; rank < kRanks; ++rank) {
        std::uint32_t at = le32(pointers, (rank + 1) * 4);
        if (at == 0) continue;
        for (;; at += 4) {
            if (le16(source.code(at, 2), 0) == kEnd) break;
            const auto r = source.code(at, 4);
            if (r[0] != 0) out[rank].push_back({le16(r, 2), r[0], r[1]});
        }
    }
    return out;
}

struct Reward {
    int part;
    Ranks lists;
};

// A monster's reward rows, one per part: four pointers each (the first is for no rank).
std::vector<Reward> read_parts(const Source &source, const QuestTables &t, std::uint32_t begin, std::uint32_t end) {
    std::vector<Reward> out;
    for (std::uint32_t row = begin; row + 4 <= end; row += 4) {
        Reward reward{static_cast<int>((row - begin) / 4), {}};
        const auto pointers = source.code(t.reward_lists + row * 4, 16);
        for (std::size_t rank = 0; rank < kRanks; ++rank)
            if (const std::uint32_t list = le32(pointers, (rank + 1) * 4))
                reward.lists[rank] = read_rewards([&](std::uint32_t o) { return le16(source.code(list + o, 2), 0); });
        if (any(reward.lists)) out.push_back(std::move(reward));
    }
    return out;
}

void write_monster_drops(Json &json, const Source &source, const QuestTables &t, const Monsters &monsters, const std::vector<Quest> &quests) {
    // A sub-quest to break a part says which one it is.
    constexpr std::uint32_t kBreakPart = 0x204;
    std::map<std::pair<int, int>, Text> part_names;
    for (const Quest &q : quests) {
        if (q.sub.type != kBreakPart) continue;
        Text name;
        for (const auto &language : source.languages())
            if (const auto it = q.text.find(language.code); it != q.text.end() && !it->second[kSubGoal].empty())
                name.emplace(language.code, it->second[kSubGoal]);
        part_names.emplace(std::pair{q.sub.id, q.sub.count}, std::move(name));
    }
    const auto reward_index = source.code(t.reward_index, std::size_t{t.monster_count} * 4);
    const auto carve_index = source.code(t.carve_points, std::size_t{t.monster_count} * 4);
    const auto shiny_index = source.code(t.shiny, std::size_t{t.monster_count} * 2);
    // A monster's records run up to the next ones in use.
    std::set<std::uint32_t> reward_ends = {t.reward_list_count}, carve_ends = {t.carve_points_end};
    for (std::size_t id = 0; id < t.monster_count; ++id) {
        reward_ends.insert(le32(reward_index, id * 4));
        carve_ends.insert(le32(carve_index, id * 4));
    }
    json.begin_array("dropColumns");
    for (const char *rank : {"low", "high", "g"}) json.item(std::string_view(rank));
    json.end_array();
    json.begin_array("monsterDrops");
    for (const int id : monsters.ids) {
        const auto n = static_cast<std::size_t>(id);
        Ranks carve, tail, shiny;
        if (const std::uint32_t begin = le32(carve_index, n * 4); begin != 0 && begin < t.carve_points_end) {
            const std::uint32_t end = *carve_ends.upper_bound(begin);
            for (std::uint32_t at = begin; at + 16 <= end; at += 16) {
                const std::uint32_t list = le16(source.code(at, 16), 0);
                if (list < t.first_tail && !any(carve)) carve = read_carves(source, t, list);
                else if (list >= t.first_tail && list < t.first_other && !any(tail)) tail = read_carves(source, t, list);
            }
        }
        if (const std::uint32_t list = le16(shiny_index, n * 2); list != kEnd) shiny = read_carves(source, t, list);
        std::vector<Reward> rewards;
        if (const std::uint32_t begin = le32(reward_index, n * 4); begin < t.reward_list_count)
            rewards = read_parts(source, t, begin, *reward_ends.upper_bound(begin));

        // The first row is the capture's, when the monster can be captured.
        const auto notes = monsters.notebook.find(id);
        const Ranks *frenzy = nullptr;
        std::vector<const Reward *> shown;
        for (const Reward &r : rewards) {
            const bool only_frenzy = std::all_of(r.lists.begin(), r.lists.end(), [&](const Drops &l) {
                return std::all_of(l.begin(), l.end(), [&](const Drop &d) {
                    return std::find(t.frenzy_items.begin(), t.frenzy_items.end(), d.item) != t.frenzy_items.end();
                });
            });
            if (r.part == 1 && only_frenzy) frenzy = &r.lists;
            else if (r.part != 0 || notes != monsters.notebook.end()) shown.push_back(&r); // else not known which it is
        }
        if (!any(carve) && !any(tail) && !any(shiny) && shown.empty() && !frenzy) continue;
        json.begin_object().value("monster", id);
        if (any(carve)) write_ranks(json, "carve", carve, false);
        if (any(tail)) write_ranks(json, "tail", tail, false);
        if (any(shiny)) write_ranks(json, "shiny", shiny, false);
        if (frenzy) write_ranks(json, "frenzy", *frenzy, true);
        if (!shown.empty()) {
            json.begin_array("rewards");
            for (const Reward *r : shown) {
                json.begin_object();
                if (r->part == 0 && notes->second.capturable) {
                    json.value("capture", true);
                } else {
                    json.value("part", r->part);
                    if (const auto it = part_names.find({id, r->part}); it != part_names.end()) json.text("name", it->second);
                }
                write_ranks(json, "lists", r->lists, true);
                json.end_object();
            }
            json.end_array();
        }
        json.end_object();
    }
    json.end_array();
    const auto draws = [&](std::string_view key, const auto &chances) {
        json.begin_array(key);
        for (const int c : chances) json.item(c);
        json.end_array();
    };
    draws("captureDraws", t.capture_draws);
    draws("breakDraws", t.break_draws);
}

// ------------------------------------------------------------------ gathering

// The items of a map's lists: those of the fixed points and those of the points placed at random, when a point uses them.
std::set<int> read_gathering(View lists, View points) {
    std::set<int> items;
    const auto add = [&](std::size_t table, std::uint32_t count, const std::set<std::uint32_t> &used) {
        for (std::uint32_t n = 0; n < count; ++n) {
            if (!used.contains(n)) continue;
            // Percent, quantity (8 bits each) and item, up to percent 0xFF.
            for (std::size_t at = table + u32(lists, table + n * std::size_t{8}); u8(lists, at) != 0xFF; at += 4)
                if (u8(lists, at) != 0 && u16(lists, at + 2) != 0) items.insert(u16(lists, at + 2));
        }
    };
    const std::uint32_t areas = u32(points, 8);
    constexpr std::size_t kPoints = 0x34, kLists = 0x24;
    std::set<std::uint32_t> fixed, random;
    const std::size_t slots = kPoints + u32(points, 0x28);
    for (std::uint32_t area = 0; area < areas; ++area) {
        // The fixed points: an offset and a count per area, 36 bytes a point, its list first.
        const std::size_t entry = kPoints + area * std::size_t{8};
        for (std::uint32_t n = 0; n < u32(points, entry + 4); ++n) fixed.insert(u8(points, kPoints + u32(points, entry) + n * std::size_t{36}));
        // The random ones: per area and slot, the lists it draws from (a weight and a list in 6 bytes).
        const std::size_t slot_entry = slots + area * std::size_t{8};
        for (std::uint32_t s = 0; s < u32(points, slot_entry + 4); ++s) {
            const std::size_t draws = slots + u32(points, slot_entry) + s * std::size_t{8};
            for (std::uint32_t n = 0; n < u32(points, draws + 4); ++n) {
                const std::size_t at = slots + u32(points, draws) + n * std::size_t{6};
                if (u8(points, at) != 0) random.insert(u8(points, at + 1));
            }
        }
    }
    add(kLists, u32(lists, 0x10), fixed);
    add(kLists + u32(lists, 0x18), u32(lists, 0x1C), random);
    return items;
}

void write_gathering(Json &json, Source &source, const QuestTables &t, const std::vector<Quest> &quests) {
    struct Rank {
        const char *name, *suffix;
    };
    constexpr std::array<Rank, 4> kFiles = {{{"low", ""}, {"high", "_high"}, {"g", "_g"}, {"arena", "_arena"}}};
    // The ranks each map has a quest of: the game has files for more.
    std::set<std::pair<int, int>> used;
    for (const Quest &q : quests) used.emplace(q.map, q.gather);
    json.begin_array("gathering");
    for (int map = 1; map <= static_cast<int>(t.map_count); ++map) {
        char archive[16], stage[32];
        std::snprintf(archive, sizeof archive, "m%02d", map);
        const std::string path = source.shared_path(archive);
        const int files = map == 21 ? 14 : map; // the game reads map 21 as map 14
        std::snprintf(stage, sizeof stage, "stage\\m%02dd\\m%02dd", files, files);
        for (std::size_t rank = 0; rank < kFiles.size(); ++rank) {
            if (!used.contains({map, static_cast<int>(rank) + 1})) continue;
            const std::string name = std::string(stage) + kFiles[rank].suffix;
            const Bytes lists = source.resource(path, name, kTypeGatherLists);
            Bytes points = source.resource(path, name, kTypeGatherPoints);
            if (points.empty()) points = source.resource(path, stage, kTypeGatherPoints);
            if (lists.empty() || points.empty()) continue;
            const std::set<int> items = read_gathering(lists, points);
            if (items.empty()) continue;
            json.begin_object().value("map", map);
            if (const Text text = source.string("core_common", "msg\\common\\mapName", static_cast<std::size_t>(map)); !text.empty())
                json.text("mapName", text);
            json.value("rank", std::string_view(kFiles[rank].name)).begin_array("items");
            for (const int item : items) json.item(item);
            json.end_array().end_object();
        }
    }
    json.end_array();
}

} // namespace

void write_quests(Json &json, Source &source, const QuestTables &tables) {
    const Monsters monsters = read_monsters(source, tables);
    const std::vector<Quest> quests = read_quests(source);
    write_icons(json, source, tables);
    write_monsters(json, source, tables, monsters);
    write_monster_drops(json, source, tables, monsters, quests);
    write_quest_list(json, source, quests);
    write_gathering(json, source, tables, quests);
}

} // namespace mhf::mh4u::wiki
