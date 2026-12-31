#pragma once

// The player's wishlist (docs/31-wishlist.md): what they want, chosen in the launcher's Wiki, and what the hunter has, read
// by the game program while it runs. Each side writes one small text file in the copy's saves folder
// (MHForever/wishlist), so the list is there without the game, with the last numbers known. Nothing here writes to a save.
//
// Console- and game-independent: items and pieces of equipment are the game's own numbers, as the wiki file has them. The
// names come from the player's own copy, and stay on their machine.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::host {

inline constexpr std::string_view kWishlistWantedFile = "wanted.txt"; // the launcher writes it
inline constexpr std::string_view kWishlistOwnedFile = "owned.txt";   // the game writes it
// The files above are the list every hunter shares; a folder in this one, by the hunter's key, has a hunter's own.
inline constexpr std::string_view kWishlistHunters = "hunters";

// A hunter's folder: the name's UTF-8 bytes in hex, so that any name is a file name. "" for a name that is empty or too long.
[[nodiscard]] std::string hunter_key(std::string_view name);
// The name back; std::nullopt for what hunter_key() does not give.
[[nodiscard]] std::optional<std::string> hunter_of_key(std::string_view key);

struct Wanted {
    struct Item {
        int id{}, quantity{};
        std::string name;
        bool operator==(const Item &) const = default;
    };
    struct Piece {
        std::string kind; // "blade", "gun", "head", "chest", "arms", "waist", "legs": the wiki's
        int id{};
        std::string name;
        bool operator==(const Piece &) const = default;
    };
    std::vector<Item> items; // each once, with the quantity the whole list asks for
    std::vector<Piece> pieces;
    bool operator==(const Wanted &) const = default;

    // Adds to the quantity of an item already there.
    void add_item(int id, int quantity, std::string_view name);
    void add_piece(std::string_view kind, int id, std::string_view name);
};

struct Owned {
    std::map<int, int> items;                          // by item: the pouch and the item box together
    std::map<std::pair<std::string, int>, int> pieces; // by kind and id: how many
    bool operator==(const Owned &) const = default;
};

// One line per entry, words separated by tabs, after a line that names the format; an "end" line closes it, so that a file cut
// short is not taken for a whole one. Reading gives nothing for another format or a file cut short, and leaves out lines it
// cannot read.
[[nodiscard]] std::string format_wanted(const Wanted &wanted);
[[nodiscard]] std::optional<Wanted> parse_wanted(std::string_view text);
[[nodiscard]] std::string format_owned(const Owned &owned);
[[nodiscard]] std::optional<Owned> parse_owned(std::string_view text);

// A line of the list as it is shown over the game.
struct WishRow {
    std::string name;
    int have{}, need{};
    bool piece{}; // of equipment: had or not
    bool operator==(const WishRow &) const = default;
    [[nodiscard]] bool done() const { return have >= need; }
};
// What is still missing first, in the list's order, then what the hunter has.
[[nodiscard]] std::vector<WishRow> wish_rows(const Wanted &wanted, const Owned &owned);

} // namespace mhf::host
