#pragma once

// Freedom's wiki data (docs/29-wiki-mhf1.md): read from the player's own executable and DATA.BIN when the launcher asks
// (mhf1 --extract-wiki), written as the JSON file docs/17-wiki.md describes. This module knows how the tables are laid out;
// where they are comes from the region map ([data] mh_wiki_*). Nothing from the game is in the repository.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace mhf::mhf1::wiki {

// Bumped whenever the file's layout changes: the launcher extracts again when the file it has is older.
inline constexpr int kSchemaVersion = 4; // 2: the monsters' icons; 3: their weaknesses; 4: the key quests

struct Layout {
    // Executable tables (guest addresses).
    std::uint32_t items = 0;                // 20 bytes per item id
    std::uint32_t blade_weapons = 0;        // 20 bytes per blademaster weapon id
    std::uint32_t gun_weapons = 0;          // 20 bytes per gunner weapon id
    std::uint32_t armor = 0;                // 28 bytes per piece: head, chest, arms, waist, legs, back to back
    std::uint32_t weapon_model_classes = 0; // u8 per weapon model id: its weapon class
    std::uint32_t attack_multipliers = 0;   // u32[7]: percent per weapon class
    std::uint32_t sharpness_bars = 0;       // u32[7]: pointers, 6 s16 per bar
    std::uint32_t armor_recipes = 0;        // 24 bytes per recipe, up to a kind 0xFF
    std::uint32_t weapon_recipes = 0;       // the same
    std::uint32_t weapon_upgrades = 0;      // 24 bytes per blademaster weapon
    std::uint32_t skill_activations = 0;    // 16 bytes per skill tree, up to a tree 0xFFFF
    std::uint32_t combo_list = 0;           // (u16, u16) per entry of the Combo List
    std::uint32_t combo_index = 0;          // (u8 count, u8 first) per item id
    std::uint32_t combo_records = 0;        // 8 bytes per combination
    std::uint32_t combo_amounts = 0;        // u32[7]: pointers, per quantity class
    std::uint32_t combo_rates = 0;          // u8[5]: percent per rate class
    std::uint32_t sprites = 0;              // 12 bytes per menu sprite: u16 u, v, width, height
    std::uint32_t item_icon_colors = 0;     // u8[4] per icon colour: R, G, B, unused
    std::uint32_t weapon_class_sprites = 0; // u8 per weapon class: its sprite
    std::uint32_t rarity_colors = 0;        // u8 per rarity byte: its colour in rarity_palette
    std::uint32_t rarity_palette = 0;       // u8[4] per rarity colour: R, G, B, unused
    std::uint32_t monster_notes = 0;        // 8 bytes per monster note
    std::uint32_t key_quests_hall = 0;      // u32[5]: pointers, per level u16 quest ids up to a 0
    std::uint32_t key_quests_village = 0;   // the same for the village
    // Overlays: a DATA.BIN file loaded at `address` (its first byte).
    struct Overlay {
        std::uint32_t file = 0, address = 0;
    };
    Overlay lobby, quest, game; // lobby_task.ovl, game_sub.ovl, game_task.ovl
    // In game: 400 bytes per monster id, which start with a u32 pointer to u32 pointers, one per state of the monster (the
    // first is its usual one), each to 8 bytes per part: u8, then games/shared/monster_weakness.hpp's row, without ice.
    std::uint32_t monster_parts = 0;
    // In lobby: u32[5] pointers to u32 item ids up to a 0xFFFF, and one such list.
    std::uint32_t shop_store = 0, shop_store_87 = 0, shop_books = 0, shop_peddler = 0;
    // In quest. The carves: u32[6], per quest column a table of u32 pointers per monster, each to 12-byte records; the
    // lists they and the gathering points draw from (u32 pointers); the areas of each map.
    std::uint32_t carve_columns = 0, draw_lists = 0, map_areas = 0;
    // The farm: 3 lists of 50 bytes per stage for mining, a list per stage for the insects, then one list each.
    std::array<std::uint32_t, 3> farm_mining{}, farm_bugs{};
    std::uint32_t farm_fishing = 0, farm_field = 0, farm_seed_red = 0, farm_seed_green = 0;
    // DATA.BIN files.
    std::uint32_t text_first = 0; // the menu text: English, French, German, Italian, Spanish
    std::uint32_t icons = 0, quest_data_first = 0, quest_data_last = 0, quest_files_first = 0, quest_files_last = 0;
};

struct Input {
    // Reads `out.size()` bytes of the executable's loaded image at `address`; false if any byte is outside it.
    std::function<bool(std::uint32_t address, std::span<std::uint8_t> out)> read;
    // An unscrambled DATA.BIN file (empty when it cannot be read).
    std::function<std::vector<std::uint8_t>(std::uint32_t file)> file;
    std::string disc_id;
    // Encodes RGBA8 pixels (bytes R, G, B, A) as a PNG; without it the file has no icons.
    std::function<std::vector<std::uint8_t>(std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba)>
        encode_png;
};

struct Result {
    std::string json;    // the whole file
    std::string summary; // "items 667, weapons 488, ..." for the log
};

// Throws std::runtime_error when the data does not look as expected (another release, a damaged file).
Result extract(const Input &input, const Layout &layout);

// The same from a disc image and its prepared executable, written to `out` all or nothing. Returns the process's exit code.
int extract_file(const std::filesystem::path &iso, const std::filesystem::path &executable, const std::filesystem::path &out,
                 const Layout &layout, const std::string &disc_id, decltype(Input::encode_png) encode_png);

// The icon image (exposed for tests): image 0 of a TMH container, 4 bits a pixel with 16 colours.
struct IconImage {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> rgba; // unswizzled, bytes R, G, B, A
};
IconImage decode_icons(std::span<const std::uint8_t> tmh); // empty when it is something else

} // namespace mhf::mhf1::wiki
