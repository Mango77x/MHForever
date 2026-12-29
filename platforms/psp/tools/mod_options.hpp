#pragma once

// The options of a mod that changes a game's code (docs/23-mods.md, section 4): what its mod.ini says of each, the values
// the player chose, and how its code finds them. The launcher reads and keeps them; the game program puts them in memory.

#include "code_mod.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::mhfu {

struct ModOption {
    enum class Type : std::uint8_t { Switch, Number, Choice };
    std::string name; // letters, digits, "_" and "-"
    std::string label, detail, unit;
    Type type{};
    bool real{};    // the mod reads a 32-bit float, not a whole number
    bool live{true}; // the mod follows a change while the game runs
    // A Number is kept without its point: 0.25 with two decimals is 25. A Choice is the place in `choices`.
    int decimals{};
    int value{}, min{}, max{1}, step{1};
    std::string shown_with; // the switch that must be on for this one to show, one of those before it
    std::vector<std::string> choices;
};

struct ModOptions {
    std::string mod, name; // the mod's id in the launcher, and its name
    std::vector<ModOption> options;
};

// Reads the [Settings] of a mod.ini, whose keys `get(section, key)` gives (empty: not there). Without options, or with a
// mistake in any, the list is empty; `problem` says which mistake.
using IniReader = std::function<std::string(std::string_view section, std::string_view key)>;
[[nodiscard]] std::vector<ModOption> read_mod_options(const IniReader &get, std::string &problem);

// The value as the player reads it and the settings keep it ("1", "0.25"), and back. std::nullopt: not a value it takes.
[[nodiscard]] std::string value_text(const ModOption &option, int value);
[[nodiscard]] std::optional<int> read_value(const ModOption &option, std::string_view text);
// The 32 bits the mod reads.
[[nodiscard]] std::uint32_t value_bits(const ModOption &option, int value);

// An option and its value in one line, for the list the launcher gives to the game program.
[[nodiscard]] std::string option_line(const ModOption &option);
[[nodiscard]] std::optional<ModOption> read_option_line(std::string_view line);

// A mod's code has this mark, on a multiple of 4, where it wants to be told of its values: the letters, then two words that
// become the address of the first value and how many there are.
inline constexpr std::string_view kOptionsMark = "MHFOPT01";
inline constexpr std::size_t kOptionsMarkSize = 16;
// How many the blocks have, and writes both words in the only one. False when there is not exactly one.
[[nodiscard]] std::size_t count_marks(const std::vector<CodeBlock> &blocks);
bool fill_mark(std::vector<CodeBlock> &blocks, std::uint32_t address, std::uint32_t count);

} // namespace mhf::mhfu
