#include "wiki.hpp"

#include "../addresses.hpp"
#include "equipment.hpp"
#include "items.hpp"
#include "quests.hpp"

#include <utility>

namespace mhf::mh4u::wiki {
namespace {

// One release's tables, one set per section.
struct Tables {
    const ItemTables &items;
    const EquipmentTables &equipment;
    const QuestTables &quests;
};

std::optional<Tables> tables_for(std::uint32_t text_size) {
    if (text_size == kEurope10.text_size) return Tables{kItemsEurope10, kEquipmentEurope10, kQuestsEurope10};
    return std::nullopt;
}

} // namespace

std::optional<Result> extract(const Input &input, std::uint32_t text_size) {
    const auto tables = tables_for(text_size);
    if (!tables) return std::nullopt;
    Source source(input, {{"en", "eng"}, {"fr", "fre"}, {"de", "ger"}, {"es", "spa"}, {"it", "ita"}});
    Json json;
    // "schema" comes first: the launcher reads it from the file's first bytes (Launcher::wiki_current).
    json.begin_object().value("schema", kSchemaVersion).value("game", "mh4u").value("disc", std::string_view(input.disc_id));
    json.begin_array("languages");
    for (const auto &language : source.languages()) json.item(std::string_view(language.code));
    json.end_array();
    std::string summary = std::to_string(source.languages().size()) + " languages";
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
