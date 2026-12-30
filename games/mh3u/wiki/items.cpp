#include "icons.hpp"
#include "wiki.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <stdexcept>

namespace mhf::mh3u::wiki {
namespace {
constexpr auto kLobby = "/arc/ID/ID_lb";
constexpr unsigned kItemCount = 1533, kTreeCount = 127;
using Items = std::array<bool, kItemCount>;

bool placeholder(std::string_view text) {
    return text.empty() || text == "Invalid Message" || text.starts_with("DUMMY") || text.starts_with("Dummy data");
}

// A few named skills have a dummy explanation, not a missing activation.
void skill_description(Json &json, Source &source, const char *table, unsigned id) {
    const auto description = source.string(kLobby, table, id);
    const auto ref = description.find(source.languages().front().code);
    if (ref != description.end() && !placeholder(ref->second)) json.text("description", description);
}

Items items(Json &json, Source &source) {
    // EU message lookup at 0x134050 redirects both item tables, not gameplay IDs.
    static constexpr std::pair<unsigned, unsigned> redirects[] = {
        {1096, 1536}, {1100, 1541}, {1101, 1538}, {1102, 1540}, {1363, 1548}, {1364, 1549},
        {1365, 1550}, {1366, 1533}, {1427, 1539}, {1429, 1537}, {1430, 1534}, {1433, 1535},
        {1434, 1542}, {1436, 1543}, {1439, 1544}, {1440, 1545}, {1443, 1546}, {1444, 1547},
    };
    Items used{};
    const auto records = source.code(0xb92a78, 20 * kItemCount);
    const auto texture = icon_texture(source, "/arc/ID/ID_lb_eng.arc", "GUI\\Texture\\common\\td_icon_ID");
    const auto colours = texture ? item_colours(source) : std::vector<Colour>{};
    Sheet sheet{kIconSize, 16, {}};
    std::map<std::pair<unsigned, unsigned>, unsigned> squares; // (icon, colour)
    json.begin_array("items");
    for (unsigned id = 2; id < kItemCount; ++id) {
        unsigned message = id;
        for (const auto &[item, index] : redirects)
            if (item == id) message = index;
        const auto name = source.string(kLobby, "GUI\\font\\Item00", message);
        const auto description = source.string(kLobby, "GUI\\font\\ItemDetail", message);
        const auto &language = source.languages().front().code;
        if (!name.contains(language) || placeholder(name.at(language))) continue;
        if (description.contains(language) && placeholder(description.at(language))) continue;
        used[id] = true;
        const auto r = records.subspan(id * 20, 20);
        const int type = r[0] == 1 ? 2 : r[0] == 4 ? 4 : (r[2] & 8) ? 1 : 0;
        json.begin_object().value("id", id).text("name", name).text("description", description)
            .value("rarity", r[1] + 1).value("maxCarry", r[3]).value("type", type)
            .value("icon", r[4]).value("iconColor", r[5]).value("buy", le32(r, 12)).value("sell", le32(r, 16));
        if (texture && r[5] < colours.size()) {
            auto square = squares.find({r[4], r[5]});
            if (square == squares.end())
                if (auto image = icon(*texture, r[4], colours[r[5]])) {
                    square = squares.emplace(std::pair<unsigned, unsigned>{r[4], r[5]}, static_cast<unsigned>(sheet.squares.size())).first;
                    sheet.squares.push_back(std::move(*image));
                }
            if (square != squares.end()) json.value("iconSprite", square->second);
        }
        json.end_object();
    }
    json.end_array();
    if (const auto url = sheet.url(source); !url.empty())
        json.begin_object("itemIcons").value("size", sheet.size).value("columns", sheet.columns).value("count", static_cast<unsigned>(sheet.squares.size()))
            .value("sheet", std::string_view(url)).end_object();
    return used;
}

void require(bool valid, const char *table) {
    if (!valid) throw std::runtime_error(std::string("Unexpected 3 Ultimate table: ") + table);
}

void skills(Json &json, Source &source) {
    // Six (signed threshold, skill) pairs in ascending order. The same effect can
    // occupy several consecutive thresholds: retain the one nearest zero.
    std::array<std::map<int, unsigned, std::greater<>>, kTreeCount> trees;
    std::set<unsigned> used;
    for (unsigned i = 0; i < 125; ++i) {
        const auto row = source.code(0xba468c + 28 * i, 28);
        const auto tree = le16(row, 0);
        require(tree < kTreeCount, "skill trees");
        for (unsigned j = 2; j < 26; j += 4) {
            const int points = static_cast<std::int8_t>(row[j]);
            const auto skill = le16(row, j + 2);
            if (!skill) continue;
            require(tree && skill < 266 && points, "skill activations");
            if (points < 0 && j < 22 && row[j + 4] >= 128 && le16(row, j + 6) == skill) continue;
            if (points > 0 && j > 2 && row[j - 4] < 128 && le16(row, j - 2) == skill) continue;
            trees[tree].emplace(points, skill);
            used.insert(skill);
        }
    }
    json.begin_array("skillTrees");
    for (unsigned id = 1; id < kTreeCount; ++id) {
        const auto name = source.string(kLobby, "GUI\\font\\Skill_Type", id);
        if (name.empty()) continue;
        json.begin_object().value("id", id).text("name", name);
        skill_description(json, source, "GUI\\font\\Skill_Type_Exp", id);
        json.begin_array("skills");
        for (const auto &[points, skill] : trees[id])
            json.begin_object().value("points", points).value("skill", skill).end_object();
        json.end_array().end_object();
    }
    json.end_array().begin_array("skills");
    for (const auto id : used) {
        json.begin_object().value("id", id).text("name", source.string(kLobby, "GUI\\font\\Skill", id));
        skill_description(json, source, "GUI\\font\\Skill_Exp", id);
        json.end_object();
    }
    json.end_array();
}

void decorations(Json &json, Source &source, const Items &used) {
    using Recipe = std::span<const std::uint8_t>;
    std::map<unsigned, std::vector<Recipe>> recipes;
    for (unsigned i = 0; i < 236; ++i) {
        const auto row = source.code(0xbe885c + 24 * i, 24);
        const auto id = le16(row, 2);
        require(id < kItemCount, "decoration recipes");
        if (used[id]) recipes[id].push_back(row);
    }
    const auto materials = [&](std::string_view key, Recipe row) {
        json.begin_array(key);
        for (unsigned j = 4; j < 20; j += 4) {
            const auto item = le16(row, j);
            if (!item) continue;
            require(item < kItemCount && used[item] && le16(row, j + 2), "decoration materials");
            json.begin_object().value("item", item).value("quantity", le16(row, j + 2)).end_object();
        }
        json.end_array();
    };
    json.begin_array("decorations");
    for (unsigned i = 0; i < 202; ++i) {
        const auto row = source.code(0xb92100 + 12 * i, 12);
        const auto id = le16(row, 2);
        require(id < kItemCount, "decorations");
        if (!used[id]) continue;
        json.begin_object().value("item", id).value("slots", le16(row, 0)).begin_array("skills");
        for (unsigned j : {8u, 10u}) {
            if (!row[j]) continue;
            require(row[j] < kTreeCount, "decoration skills");
            json.begin_object().value("tree", row[j]).value("points", static_cast<std::int8_t>(row[j + 1])).end_object();
        }
        json.end_array();
        const auto &list = recipes[id];
        if (!list.empty()) materials("materials", list.front());
        if (list.size() > 1) {
            json.begin_array("create");
            for (const auto row_recipe : list) materials({}, row_recipe);
            json.end_array();
        }
        json.end_object();
    }
    json.end_array();
}

void combinations(Json &json, Source &source, const Items &used) {
    // The menu has its own order. Grouped records store the second ingredient,
    // result and indices into the success and quantity tables.
    constexpr unsigned count = 176;
    std::map<std::pair<unsigned, unsigned>, std::span<const std::uint8_t>> pairs;
    for (unsigned i = 0; i < 82; ++i) {
        const auto group = source.code(0xb91ce2 + 4 * i, 4);
        const auto a = le16(group, 0);
        const unsigned end = group[3] + group[2];
        require(end <= count && a < kItemCount, "combination groups");
        for (unsigned n = group[3]; n < end; ++n) {
            const auto row = source.code(0xb91762 + 8 * n, 8);
            const auto b = le16(row, 0), result = le16(row, 2);
            require(b < kItemCount && result < kItemCount && used[a] && used[b] && used[result], "combinations");
            require(row[4] < 6 && row[5] < 11, "combination rates");
            pairs.emplace(std::minmax(a, b), row);
        }
    }
    json.begin_array("combinations");
    for (unsigned i = 0; i < count; ++i) {
        const auto menu = source.code(0xb91e2e + 4 * i, 4);
        const auto a = le16(menu, 0), b = le16(menu, 2);
        if (!a && !b) continue;
        const auto found = pairs.find(std::minmax(a, b));
        require(found != pairs.end(), "combination menu");
        const auto row = found->second;
        const auto rate = source.code(0xb9170e + row[4], 1)[0];
        const auto maximum = source.code(0xb9174c + row[5], 1)[0];
        json.begin_object().value("number", i + 1).value("a", a).value("b", b).value("result", le16(row, 2)).value("rate", rate);
        if (maximum > 1) {
            const auto chances = le32(source.code(0xb91720 + 4u * row[5], 4), 0);
            json.value("min", source.code(chances, 1)[0]).value("max", maximum);
        }
        json.end_object();
    }
    json.end_array();
}

void shops(Json &json, Source &source, const Items &used) {
    struct Stock { unsigned item, condition; bool special; };
    const auto stock = [&](unsigned address, unsigned count) {
        std::vector<Stock> list;
        for (unsigned i = 0; i < count; ++i) {
            const auto row = source.code(address + 6 * i, 6);
            const auto item = le16(row, 0);
            if (!item) break;
            require(item < kItemCount && used[item], "shop stock");
            list.push_back({item, le16(row, 2), row[4] != 0});
        }
        return list;
    };
    // Story steps accumulate. Independently flagged stock is not a step.
    const auto growing = [&](const char *id, const std::vector<Stock> &list) {
        std::set<unsigned> steps;
        std::vector<unsigned> special;
        for (const auto &s : list) {
            if (s.special) special.push_back(s.item);
            else steps.insert(s.condition);
        }
        json.begin_object().value("id", id).begin_array("stock");
        for (const auto step : steps) {
            json.begin_array();
            for (const auto &s : list)
                if (!s.special && s.condition <= step) json.item(s.item);
            json.end_array();
        }
        json.end_array();
        if (!special.empty()) {
            json.begin_array("special");
            for (const auto item : special) json.item(item);
            json.end_array();
        }
        json.end_object();
    };
    json.begin_array("shops");
    growing("village", stock(0xba22b8, 91));
    growing("guild", stock(0xba24e0, 103));
    json.begin_object().value("id", "merchant").begin_array("stock");
    for (const auto &[address, count] : std::array<std::pair<unsigned, unsigned>, 5>{{
             {0xba2750, 60}, {0xba28be, 32}, {0xba2984, 25}, {0xba2a20, 27}, {0xba2ac8, 29}}}) {
        json.begin_array();
        for (const auto &s : stock(address, count)) json.item(s.item);
        json.end_array();
    }
    json.end_array().end_object().end_array();
}

} // namespace

void write_items(Json &json, Source &source) {
    const auto used = items(json, source);
    skills(json, source);
    decorations(json, source, used);
    combinations(json, source, used);
    shops(json, source, used);
}

} // namespace mhf::mh3u::wiki
