#include "texture_names.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <vector>

namespace mhf::ps2 {

namespace {

constexpr std::uint32_t kUnused = 1u << 14; // the alpha switch, in the names of older versions

template <typename T>
bool number(std::string_view text, T& out, int base) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out, base);
    return !text.empty() && error == std::errc() && end == text.data() + text.size();
}

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool has_palette(std::uint32_t format) { return format == 0x13 || format == 0x14 || format == 0x1B || format == 0x24 || format == 0x2C; }

} // namespace

std::string TextureName::text() const {
    char out[96];
    int n = std::snprintf(out, sizeof out, "%llx-", static_cast<unsigned long long>(texture));
    const auto more = [&](const char* format, auto... values) { n += std::snprintf(out + n, sizeof out - static_cast<std::size_t>(n), format, values...); };
    if (has_palette(format())) more("%llx-", static_cast<unsigned long long>(palette));
    if (region_width != 0 || region_height != 0) more("r%ux%u-", region_width, region_height);
    more("%08x", bits);
    return out;
}

std::optional<TextureName> TextureName::read(std::string_view file) {
    const std::size_t dot = file.find('.');
    if (dot == std::string_view::npos) return std::nullopt;
    std::vector<std::string_view> parts;
    for (std::string_view rest = file.substr(0, dot);;) {
        const std::size_t dash = rest.find('-');
        parts.push_back(rest.substr(0, dash));
        if (dash == std::string_view::npos) break;
        rest.remove_prefix(dash + 1);
    }
    TextureName out;
    if (parts.size() < 2 || parts.size() > 4 || !number(parts.front(), out.texture, 16) || !number(parts.back(), out.bits, 16)) return std::nullopt;
    out.bits &= ~kUnused;
    std::size_t at = 1;
    if (at + 1 < parts.size() && !parts[at].starts_with('r') && !number(parts[at++], out.palette, 16)) return std::nullopt;
    if (at + 1 < parts.size()) {
        std::string_view region = parts[at++];
        if (!region.starts_with('r')) return std::nullopt;
        region.remove_prefix(1);
        if (const std::size_t x = region.find('x'); x != std::string_view::npos) {
            if (!number(region.substr(0, x), out.region_width, 10) || !number(region.substr(x + 1), out.region_height, 10)) return std::nullopt;
        } else {
            // Older versions wrote the region's ends: 16 bits each of left, right, top and bottom.
            std::uint64_t ends = 0;
            if (!number(region, ends, 16)) return std::nullopt;
            out.region_width = static_cast<std::uint16_t>((ends >> 16) - ends);
            out.region_height = static_cast<std::uint16_t>((ends >> 48) - (ends >> 32));
        }
    }
    if (at + 1 != parts.size()) return std::nullopt;
    return out;
}

TextureFiles find_textures(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    TextureFiles out;
    std::error_code error;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error)) {
        const auto u8 = it->path().filename().u8string();
        const std::string name = lower(std::string(u8.begin(), u8.end()));
        std::error_code ignored;
        if (it->is_directory(ignored)) {
            if (name == "dumps") it.disable_recursion_pending();
            continue;
        }
        if (!name.ends_with(".png") && !name.ends_with(".dds")) continue;
        const std::optional<TextureName> read = TextureName::read(name);
        if (!read || !out.images.emplace(*read, it->path()).second) continue;
        if (const std::uintmax_t size = it->file_size(ignored); !ignored) out.bytes += size;
    }
    return out;
}

bool is_texture_file(std::string_view path) {
    const std::string whole = "/" + lower(std::string(path));
    const std::string name = whole.substr(whole.rfind('/') + 1);
    return whole.find("/dumps/") == std::string::npos && (name.ends_with(".png") || name.ends_with(".dds")) && TextureName::read(name).has_value();
}

} // namespace mhf::ps2
