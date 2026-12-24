#pragma once

// The launcher's fonts as the menu draws with them, by Face (painter.hpp). core/CMakeLists.txt writes them into the program
// from third_party/fonts, so that no platform has to find them on disk.

#include <span>

namespace mhf::overlay {

extern const std::span<const unsigned char> kLauncherFonts[4];

} // namespace mhf::overlay
