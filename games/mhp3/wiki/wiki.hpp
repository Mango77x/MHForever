#pragma once

// Portable 3rd's wiki data (docs/27-wiki-mhp3.md): read from the player's own executable and DATA.BIN when the launcher
// asks (mhp3 --extract-wiki), written as the JSON file docs/17-wiki.md describes. This module knows how the tables are laid
// out; where they are comes from the region map ([data] mh_wiki_*). Nothing from the game is in the repository.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace mhf::mhp3::wiki {

// Bumped whenever the file's layout changes: the launcher extracts again when the file it has is older.
inline constexpr int kSchemaVersion = 4; // 2: the monsters' icons; 3: their weaknesses; 4: the key quests

struct Layout {
    // Executable tables (guest addresses).
    std::uint32_t items = 0;            // 20 bytes per item id
    std::uint32_t armor = 0;            // 40 bytes per piece: arms, chest, head, waist, legs, back to back
    std::uint32_t ranged_weapons = 0;   // 80 bytes per weapon: bow, heavy bowgun, light bowgun, back to back
    std::uint32_t blade_weapons = 0;    // 28 bytes per weapon, nine classes back to back (kBlades in wiki.cpp)
    std::uint32_t descriptions = 0;     // u16 per piece of equipment: its description's index; a table per kind
    std::uint32_t weapon_upgrades = 0;  // u32 per kind of weapon: a pointer to its upgrades, 36 bytes per weapon
    std::uint32_t weapon_recipes = 0;   // 36 bytes per recipe, up to a kind 0xFF
    std::uint32_t armor_recipes = 0;    // the same
    std::uint32_t decoration_recipes = 0; // the same
    std::uint32_t decorations = 0;      // 9 bytes per decoration index
    std::uint32_t skill_activations = 0; // 7 bytes per skill tree, up to a tree 0xFF
    std::uint32_t sharpness_bars = 0;   // s16[6] per bar
    std::uint32_t combo_list = 0;       // (u16, u16) per entry of the Combo List
    std::uint32_t combo_index = 0;      // (u8 count, u8 first) per item id
    std::uint32_t combo_records = 0;    // 10 bytes per combination
    std::uint32_t combo_rates = 0;      // u8[7]: percent per rate class
    std::uint32_t combo_most = 0;       // u8[8]: the most a quantity class makes
    std::uint32_t combo_least = 0;      // u32[8]: pointers, the first byte is the least it makes
    std::uint32_t item_icon_sprites = 0; // u32 per item icon: its sprite
    std::uint32_t weapon_icon_sprites = 0; // u32 per weapon class: its sprite
    std::uint32_t sprites = 0;          // 8 bytes per sprite: u16 u, v, width, height
    std::uint32_t rarity_colors = 0;    // u32 per rarity byte: a colour
    std::uint32_t color_palettes = 0;   // u32 per colour: a palette of the icon image
    std::uint32_t quest_moduli = 0, quest_multipliers = 0, quest_salt = 0; // u32[4], u32[4], 16 bytes
    // Overlays: a DATA.BIN file loaded at `address` (its first byte).
    struct Overlay {
        std::uint32_t file = 0, address = 0;
    };
    Overlay lobby, quest; // lobby_task.ovl, game_task.ovl
    std::uint32_t shop_village = 0, shop_guild = 0; // in lobby: u32[8] pointers to u16 item ids up to a 0xFFFF
    // In quest. The first of a monster's reward lists (u32 per monster, 0xFFFFFFFF none) and the lists' pointers, four
    // per reward slot; the carve lists' pointer tables (u32 per column), the carves of a monster (u32 pointers to
    // 16-byte records) and the list of its shiny drop (u16 per monster), which comes right after those records.
    std::uint32_t reward_first = 0, reward_lists = 0, carve_columns = 0, monster_carves = 0, shiny_drops = 0;
    // DATA.BIN files.
    std::uint32_t text = 0, icons = 0, quest_data_first = 0, quest_data_last = 0;
    std::uint32_t quest_files_first = 0, quest_files_last = 0;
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
    std::string summary; // "items 978, weapons 987, ..." for the log
};

// Throws std::runtime_error when the data does not look as expected (another release, a damaged file).
Result extract(const Input &input, const Layout &layout);

// The same from a disc image and its prepared executable, written to `out` all or nothing. Returns the process's exit code.
int extract_file(const std::filesystem::path &iso, const std::filesystem::path &executable, const std::filesystem::path &out,
                 const Layout &layout, const std::string &disc_id, decltype(Input::encode_png) encode_png);

// An icon image (exposed for tests): image `number` of a TMH container, 4 bits a pixel with several palettes of 16 colours.
struct IconImage {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels;     // unswizzled palette indices
    std::vector<std::uint32_t> palettes;  // 16 colours each, bytes R, G, B, A
};
IconImage decode_icons(std::span<const std::uint8_t> tmh, std::uint32_t number = 0); // empty when it is something else

} // namespace mhf::mhp3::wiki
