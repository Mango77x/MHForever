#pragma once

// The game wiki's data (docs/17-wiki.md): read from the player's own executable and DATA.BIN when the launcher asks
// (mhfu --extract-wiki), written as one JSON file in MHForever's data folder. Nothing from the game is ever stored in
// the repository or shipped: this module only knows where the tables are and how they are laid out.
//
// Region-independent: the addresses and DATA.BIN file ids come from the region map ([data] mh_wiki_*), filled in by the
// game program (host/main.cpp). A table the map does not name is left out of the file.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace mhf::mhfu::wiki {

// Bumped whenever the file's layout changes: the launcher extracts again when the file it has is older.
inline constexpr int kSchemaVersion = 10; // 2: item icons; 3: weapon icons and rarity colours; 4: shops and the farm;
                                          // 5: quest gathering, the rest of the farm; 6: monster drops, quest rewards;
                                          // 7: monster notes, quest monsters, monster icons; 8: item types; 9: item icons from the game's sprite table; 10: skill activations

struct Layout {
    // Executable tables (guest addresses).
    std::optional<std::uint32_t> items;               // 24 bytes per item id
    std::optional<std::uint32_t> blade_weapons;       // 24 bytes per blademaster weapon id
    std::optional<std::uint32_t> gun_weapons;         // 28 bytes per gunner weapon id
    std::optional<std::uint32_t> weapon_model_classes; // u8 per weapon model id
    std::optional<std::uint32_t> attack_multipliers;  // u32[11] per weapon class
    std::optional<std::uint32_t> sharpness_bars;      // u32[11] pointers, 7 s16 per bar
    std::optional<std::uint32_t> blade_descriptions;  // u16 per blademaster weapon: its description's index
    std::optional<std::uint32_t> gun_descriptions;    // u16 per gunner weapon
    std::optional<std::uint32_t> armor;               // the five armor tables back to back, 40 bytes per piece
    std::optional<std::uint32_t> armor_descriptions;  // five u16 tables back to back (each starts 4-byte aligned)
    std::optional<std::uint32_t> decorations;         // 16 bytes per decoration index
    std::optional<std::uint32_t> skill_activations;   // 7 bytes per skill tree: the tree, the skills at -20 to +20 points
    // The smithy's create tables, 26 bytes per recipe: head, chest, arms, waist, legs, blademaster, gunner.
    std::array<std::optional<std::uint32_t>, 7> create_recipes;
    std::optional<std::uint32_t> decoration_recipes;  // 26 bytes per recipe
    std::optional<std::uint32_t> weapon_upgrades;     // 28 bytes per weapon: blademaster ids, then gunner ids
    std::optional<std::uint32_t> combo_list;          // (u16, u16) per entry of the Combo List
    std::optional<std::uint32_t> combo_index;         // (u8 count, u8 first) per item id
    std::optional<std::uint32_t> combo_records;       // 10 bytes per combination
    std::optional<std::uint32_t> combo_rates;         // u8[7]: percent per rate class
    std::optional<std::uint32_t> item_icon_colors;    // u8[4] per icon colour (an item's iconColor): R, G, B, unused
    std::optional<std::uint32_t> sprites;             // 12 bytes per menu sprite: u16 u, v, width, height, texture
    std::optional<std::uint32_t> weapon_class_sprites; // u16 per weapon class: the sprite of its icon
    std::optional<std::uint32_t> item_icon_sprites;    // u16 per item icon (an item's icon, 0-55): its sprite
    std::optional<std::uint32_t> rarity_colors;       // u8 per rarity byte (0-9): its colour in rarity_palette
    std::optional<std::uint32_t> rarity_palette;      // u8[4] per rarity colour: R, G, B, unused
    // u8[4]: a capture's and a part break's reward slots, each its chance out of 32 (the draws stop at the first miss).
    std::optional<std::uint32_t> capture_draws, break_draws;
    // Overlay tables: a DATA.BIN file loaded at `address` (the file's first byte), as overlays.toml lists it.
    struct Overlay {
        std::uint32_t file, address;
    };
    std::optional<Overlay> lobby_overlay; // lobby_task.ovl: the shops
    std::optional<Overlay> farm_overlay;  // game_sub.ovl: the Pokke Farm
    // A shop's stock: `count` u32 pointers at `lists` (in lobby_overlay), each to u16 item ids ending in 0xFFFF; the
    // shop sells the list of its stage (the player's progress), or of the day for a rotating stock.
    struct Shop {
        std::string id;      // the launcher names it ("village", "guild", "granny", "pokke_points")
        std::uint32_t lists; // the pointer table
        std::uint32_t count; // its stages
    };
    std::vector<Shop> shops;
    // The Pokke Farm's gathering tables (in farm_overlay), one per stage of the player's progress: records of u16 item,
    // u8 quantity and u8 weights, up to an item 0. Mining Point: 6 bytes (3 weights); Insect Thicket: 10 bytes (6).
    std::vector<std::uint32_t> farm_mining, farm_bugs;
    // The fishing pier and the fields (in farm_overlay): records of u16 item, u8 weight and u8 quantity, up to an
    // item 0. Every harvest draws from farm_field; a planted seed adds its own table.
    std::optional<std::uint32_t> farm_fishing, farm_field;
    struct Seed {
        std::uint16_t item;  // the seed
        std::uint32_t table; // what it grows
    };
    std::vector<Seed> farm_seeds;
    // Trenya's boat (in farm_overlay): u32 pointers, kTrenyaTiers per destination, each to records of u16 item, u8
    // quantity and u8 weight up to an item 0. A trip of kind k draws from tiers 4k to 4k + 3.
    std::optional<std::uint32_t> farm_trenya;
    // Monster drops (in farm_overlay too). Per monster id from 1, kDropRowSize bytes: u16[7] body carve, u16[7] tail
    // carve, u16[7] shiny drop, one per quest column (0xFFFF: none), each an index in carve_lists: u32 pointers to
    // records of u16 percent, u16 item up to a percent 0xFFFF.
    std::optional<std::uint32_t> drop_rows, carve_lists;
    std::uint32_t carve_list_count = 0;
    // The capture and break rewards: kRewardDescriptorSize-byte records, u8 monster (0xFF ends the table), u8 kind
    // (0x80 the capture, else the bit of a broken part), u16[6] per quest column an index in reward_lists (0xFFFF:
    // none): u32 pointers to records of u16 percent, u16 item, u16 quantity up to a percent 0xFFFF.
    std::optional<std::uint32_t> reward_descriptors, reward_lists;
    std::uint32_t reward_list_count = 0;
    // The quests' own data (DATA.BIN, one encrypted file per quest): its gathering tables, read with the key in the
    // executable at quest_key (u32 multipliers[4], u32 moduli[4], then a 16-byte salt for the SHA-1 check).
    std::optional<std::uint32_t> quest_data_first, quest_data_last, quest_key;
    // DATA.BIN.
    struct Text {
        std::string language; // "en", "fr"...
        std::uint32_t file;   // the menu text in that language
    };
    std::vector<Text> texts; // the first one is the reference (names that say "dummy" there are left out)
    std::optional<std::uint32_t> quest_files_first, quest_files_last;
    std::optional<std::uint32_t> item_icon_file; // a TMH container whose first image is the item icon atlas
    // A sprite's texture 0x8000 + n is image n of item_icon_file (the weapon icons are in images 0 and 1).
    // The language of each of a quest's text blocks, in order ("" for a block to leave out).
    std::vector<std::string> quest_languages;
};

struct Input {
    // Reads `out.size()` bytes of the executable's loaded image at `address`; false if any byte is outside it.
    std::function<bool(std::uint32_t address, std::span<std::uint8_t> out)> read;
    // An unscrambled DATA.BIN file (empty when it cannot be read).
    std::function<std::vector<std::uint8_t>(std::uint32_t file)> file;
    std::string disc_id;
    // Encodes RGBA8 pixels (bytes R, G, B, A) as a PNG; without it the file has no item icons.
    std::function<std::vector<std::uint8_t>(std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba)>
        encode_png;
};

struct Result {
    std::string json;     // the whole file
    std::string summary;  // "items 1260, weapons 1481, ..." for the log
};

// Throws std::runtime_error when the data does not look as expected (another release, a damaged file).
Result extract(const Input &input, const Layout &layout);

// The menu text resource: tables of NUL-terminated UTF-8 strings (exposed for tests).
std::vector<std::vector<std::string>> parse_text(std::span<const std::uint8_t> file);
// Removes the game's markup: ~Cnn (colour) and ~Bnn (button icon).
std::string clean_text(std::string_view text);

// The item icons (exposed for tests). The game draws an item's icon from a grey atlas, multiplied by its colour.
struct IconAtlas {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> rgba; // unswizzled, bytes R, G, B, A
};
// Image `image` of a TMH container (".TMH0.14"), when it is 8-bit indexed with a 256-colour RGBA8888 palette as the
// icon atlases are; std::nullopt otherwise.
std::optional<IconAtlas> decode_icon_atlas(std::span<const std::uint8_t> tmh, std::uint32_t image = 0);
inline constexpr std::uint32_t kIconSize = 24, kIconColumns = 8; // the atlas's grid
// Where icon `icon` is in the atlas: its first cell is empty, icon n is in cell n + 1 (row by row).
inline constexpr std::uint32_t icon_cell(std::uint32_t icon) { return icon + 1; }
// Icon `icon` from `atlas`, multiplied by `colour` (bytes R, G, B): kIconSize * kIconSize pixels, empty when the
// icon is outside the atlas.
std::vector<std::uint32_t> tinted_icon(const IconAtlas &atlas, std::uint32_t icon, std::array<std::uint8_t, 3> colour);
// The kIconSize square at (x0, y0) of `atlas`, multiplied by `colour`; empty when it is outside the atlas.
std::vector<std::uint32_t> tinted_square(const IconAtlas &atlas, std::uint32_t x0, std::uint32_t y0,
                                         std::array<std::uint8_t, 3> colour);
// The colour (R, G, B) the game gives an equipment's name and icon for its rarity byte (0-9): `indices` is the
// rarity_colors table, `palette` the rarity_palette; std::nullopt when either is too short.
std::optional<std::array<std::uint8_t, 3>> rarity_colour(std::span<const std::uint8_t> indices,
                                                         std::span<const std::uint8_t> palette, std::uint8_t rarity);
std::string base64(std::span<const std::uint8_t> bytes);

inline constexpr std::uint32_t kTrenyaDestinations = 7, kTrenyaTiers = 20, kTrenyaTrips = 5;
// A quest's column (byte 0x44 of its block): 0 the first Guild quests, 1 low rank, 2 high rank, 3 treasure, 4 training,
// 5 G rank; 6 is a seventh carve column the game uses for some quests.
inline constexpr std::uint32_t kDropMonsters = 90, kDropRowSize = 52, kCarveColumns = 7, kRewardColumns = 6;
inline constexpr std::uint32_t kRewardDescriptorSize = 14;
inline constexpr std::size_t kQuestKeySize = 48;
// A quest's data file, decrypted with `key` (kQuestKeySize bytes, see Layout::quest_key); std::nullopt when it does
// not decrypt to a block whose SHA-1 matches (exposed for tests). The cipher is its own inverse.
std::optional<std::vector<std::uint8_t>> decrypt_quest(std::span<const std::uint8_t> file, std::span<const std::uint8_t> key);
// XORs `data` from offset 8 on with the quest key stream (seeded from its first 8 bytes), in place.
void quest_cipher(std::span<std::uint8_t> data, std::span<const std::uint8_t> key);
std::array<std::uint8_t, 20> sha1(std::span<const std::uint8_t> bytes);
// The rank of a quest from its id: 0 low, 1 high, 2 G; std::nullopt for training, arena, treasure and event quests.
std::optional<int> quest_rank(std::uint32_t id);

// Reads the PT_LOAD segments of an ELF executable, for Input::read.
class ElfImage {
public:
    explicit ElfImage(std::vector<std::uint8_t> file); // throws std::runtime_error if it is not a 32-bit ELF
    bool read(std::uint32_t address, std::span<std::uint8_t> out) const;

private:
    struct Segment {
        std::uint32_t address, offset, size;
    };
    std::vector<std::uint8_t> file_;
    std::vector<Segment> segments_;
};

} // namespace mhf::mhfu::wiki
