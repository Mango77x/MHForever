#include "wiki.hpp"

#include "../addresses.hpp"

namespace mhf::mh3u::wiki {

std::optional<Result> extract(const Input &input, std::uint32_t text_size) {
    // The North American cartridge has the same text size but its tables are not verified.
    if (input.disc_id != "CTR-P-AMHP" || text_size != kCartridge.text_size) return std::nullopt;
    Source source(input);
    Json json;
    // The launcher checks the schema in the first bytes of the file.
    json.begin_object().value("schema", kSchemaVersion).value("game", "mh3u").value("disc", std::string_view(input.disc_id));
    json.begin_array("languages");
    for (const auto &language : source.languages()) json.item(std::string_view(language.code));
    json.end_array();
    std::string summary = std::to_string(source.languages().size()) + " languages";
    const auto section = [&](const char *name, auto write) {
        const auto before = json.str().size();
        write(json, source);
        summary += std::string(", ") + name + " " + std::to_string((json.str().size() - before) / 1024) + " KiB";
    };
    section("items", write_items);
    section("equipment", write_equipment);
    section("quests", write_quests);
    json.end_object();
    return Result{json.str(), std::move(summary)};
}

} // namespace mhf::mh3u::wiki
