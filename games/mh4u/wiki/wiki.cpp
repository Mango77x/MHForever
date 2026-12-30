#include "wiki.hpp"

#include "../addresses.hpp"
#include "equipment.hpp"
#include "items.hpp"
#include "quests.hpp"

#include <utility>
#include <vector>

namespace mhf::mh4u::wiki {
namespace {

// One release's languages, the first the reference, and its tables, one set per section.
struct Tables {
    std::vector<Source::Language> languages;
    const ItemTables &items;
    const EquipmentTables &equipment;
    const QuestTables &quests;
};

std::optional<Tables> tables_for(std::uint32_t text_size) {
    // The five languages of the European and North American releases; a cartridge that already has the update (1.1 inside)
    // is a release of its own.
    const auto west = [](const ItemTables &items) {
        return Tables{{{"en", "eng"}, {"fr", "fre"}, {"de", "ger"}, {"es", "spa"}, {"it", "ita"}}, items, kEquipmentWest, kQuestsWest};
    };
    if (text_size == kEurope10.text_size) return west(kItemsEurope10);
    if (text_size == kNorthAmerica10.text_size) return west(kItemsNorthAmerica10);
    if (text_size == kEurope11.text_size) return west(kItemsEurope11);
    if (text_size == kNorthAmerica11.text_size) return west(kItemsNorthAmerica11);
    if (text_size == kJapanRev1.text_size) return Tables{{{"ja", "jpn", true}}, kItemsJapanRev1, kEquipmentJapanRev1, kQuestsJapanRev1};
    return std::nullopt;
}

} // namespace

std::optional<Result> extract(const Input &input, std::uint32_t text_size) {
    const auto tables = tables_for(text_size);
    if (!tables) return std::nullopt;
    Source source(input, tables->languages);
    Json json;
    // "schema" comes first: the launcher reads it from the file's first bytes (Launcher::wiki_current).
    json.begin_object().value("schema", kSchemaVersion).value("game", "mh4u").value("disc", std::string_view(input.disc_id));
    json.begin_array("languages");
    for (const auto &language : source.languages()) json.item(std::string_view(language.code));
    json.end_array();
    std::string summary = std::to_string(source.languages().size()) + (source.languages().size() == 1 ? " language" : " languages");
    const auto section = [&](const char *name, const auto &write) {
        const std::size_t before = json.str().size();
        write();
        summary += std::string(", ") + name + " " + std::to_string((json.str().size() - before) / 1024) + " KiB";
    };
    section("items", [&] { write_items(json, source, tables->items); });
    section("equipment", [&] { write_equipment(json, source, tables->equipment); });
    section("quests", [&] { write_quests(json, source, tables->quests); });
    json.end_object();
    return Result{json.str(), std::move(summary)};
}

} // namespace mhf::mh4u::wiki
