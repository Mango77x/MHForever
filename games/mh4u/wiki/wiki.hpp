#pragma once

// The 4 Ultimate wiki (docs/17-wiki.md): reads the game's tables from the player's cartridge into one JSON file for the
// launcher (mhf_3ds_play --extract-wiki). Each section writes its keys into the object that is open.

#include "json.hpp"
#include "source.hpp"

namespace mhf::mh4u::wiki {

inline constexpr int kSchemaVersion = 2; // 2: monster weaknesses; Launcher::wiki_schema has the same: up whenever the layout changes

// Where the tables are in one release's executable. Each section has its own part, in its own header.
struct ItemTables;      // items.hpp: items, item icons, combinations, decorations, skill trees and skills, shops
struct EquipmentTables; // equipment.hpp: weapons, armor, their recipes, weapon icons and rarity colours
struct QuestTables;     // quests.hpp: monsters and their icons, drops, quests, rewards, gathering

void write_items(Json &json, Source &source, const ItemTables &tables);
void write_equipment(Json &json, Source &source, const EquipmentTables &tables);
void write_quests(Json &json, Source &source, const QuestTables &tables);

struct Result {
    std::string json;
    std::string summary; // for the log
};
// std::nullopt when this release's tables are not mapped (told by the executable's text size, as addresses.hpp).
std::optional<Result> extract(const Input &input, std::uint32_t text_size);

} // namespace mhf::mh4u::wiki
