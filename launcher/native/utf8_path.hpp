#pragma once

// Paths to and from UTF-8, whatever the system's own encoding is.

#include <filesystem>
#include <string>

namespace mhf::launcher {

inline std::filesystem::path path_from_utf8(const std::string &text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
inline std::string path_to_utf8(const std::filesystem::path &path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

} // namespace mhf::launcher
