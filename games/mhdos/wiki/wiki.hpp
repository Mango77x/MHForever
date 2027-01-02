#pragma once

// Dos's wiki data (docs/30-wiki-mhdos.md): read from the player's own disc image when the launcher asks (mhdos
// --extract-wiki), written as the JSON file docs/17-wiki.md describes. Nothing from the game is in the repository.

#include "layout.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhf::mhdos::wiki {

// Bumped whenever the file's layout changes: the launcher extracts again when the file it has is older.
inline constexpr int kSchemaVersion = 3; // 2: the monsters' icons; 3: their weaknesses

struct Input {
    // A file of DATA.BIN's first archive (data) and of its second one (code modules); empty when it cannot be read.
    std::function<std::vector<std::uint8_t>(std::uint32_t file)> file, module;
    // The disc's /NTGUIDVD/BIN/JIS2UCS.BIN: a little-endian u16 character per JIS X 0208 code.
    std::vector<std::uint8_t> jis_table;
    // Encodes RGBA8 pixels (bytes R, G, B, A) as a PNG; without it the file has no icons.
    std::function<std::vector<std::uint8_t>(std::uint32_t width, std::uint32_t height, std::span<const std::uint32_t> rgba)>
        encode_png;
};
using EncodePng = decltype(Input::encode_png);

struct Result {
    std::string json;    // the whole file
    std::string summary; // "items 900, weapons 600, ..." for the log
};

// Throws std::runtime_error when the data does not look as expected (another release, a damaged file).
Result extract(const Input &input, const Layout &layout = {});

// The same from a disc image, written to `out` all or nothing. Returns the process's exit code: 3 when the image is not the
// release the tables are mapped for.
int extract_file(const std::filesystem::path &iso, const std::filesystem::path &out, EncodePng encode_png);

// Exposed for tests.
// The game's compression: 16-bit flags from the top bit; a 0 is a 16-bit literal, a 1 a copy (5 bits of length, 11 of distance).
std::vector<std::uint8_t> unpack(std::span<const std::uint8_t> packed);
// Shift-JIS to UTF-8 through a JIS table, without the game's marks (~Cnn a colour, ~Bnn a button) and carriage returns.
std::string to_utf8(std::span<const std::uint8_t> shift_jis, std::span<const std::uint8_t> jis_table);
// A file of an AFS archive ("AFS", then a u32 count and u32 offset and size pairs); throws when it is not there.
std::span<const std::uint8_t> archive_file(std::span<const std::uint8_t> archive, std::uint32_t file);
std::string base64(std::span<const std::uint8_t> bytes);

} // namespace mhf::mhdos::wiki
