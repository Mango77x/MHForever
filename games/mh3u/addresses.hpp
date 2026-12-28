#pragma once

// Where the code and data games/mh3u uses sit in Monster Hunter 3 Ultimate's cartridges, Europe's and North America's: both
// executables have their functions and data in the same places and differ only in constants. The engine is the one
// Monster Hunter 4 Ultimate has, some versions older, so what games/mh4u does to its cameras, filters and frame rate is
// done here with the same code (games/mh4u/widescreen.hpp, filters.hpp, frame_rate.hpp), told where this version keeps
// things. The functions were found as scripts/mh4u_addresses.py finds 4 Ultimate's: by the names of their classes.

#include "../mh4u/addresses.hpp"

#include <cstdint>

namespace mhf::mh3u {

inline constexpr std::uint64_t kEurope = 0x00040000000B1D00ull;       // CTR-P-AMHP
inline constexpr std::uint64_t kNorthAmerica = 0x00040000000AE400ull; // CTR-P-AMHE

inline constexpr mh4u::Addresses kCartridge = [] {
    mh4u::Addresses a{};
    a.text_size = 0x009ff5d0;
    a.bloom = 0x002a8928;       // uBloomFilter's and uAppBloomFilter's
    a.dof = 0x0019dd34;
    a.bokeh = 0x002a9ca8;
    a.multi_blur = 0x002c106c;
    a.motion_blur = 0x003f8858;
    a.radial_blur = 0x003fa8a8;
    a.haze = 0x00272a90;        // uHazeFilter's and uAppHazeFilter's
    a.cameras = {0x003320fc, 0x00265c54, 0x00309d6c}; // uGameCamera, uFreeCamera, uMotionCamera
    a.main = 0x00ca87d8;        // sLtMH3GMain
    a.camera = 0x00ca8914;
    a.render = 0x00ca8944;
    a.pad = 0x00ca8960;
    a.player = 0x00c40738;
    a.viewports = 0x28;
    a.viewport_size = 0x198;
    a.viewport_display = 0x15;
    a.render_flags = 0x6bb4;
    a.more_layouts = true;
    a.interface_begin = 0x0033c000;
    a.interface_end = 0x0042d000;
    return a;
}();

// The addresses for a title's executable, whose code takes `text_size` bytes, or nullptr when it is another game.
inline const mh4u::Addresses* addresses_for(std::uint64_t program_id, std::uint32_t text_size) {
    return (program_id == kEurope || program_id == kNorthAmerica) && text_size == kCartridge.text_size ? &kCartridge : nullptr;
}

inline const char* name_for(std::uint64_t program_id) {
    return program_id == kEurope || program_id == kNorthAmerica ? "Monster Hunter 3 Ultimate" : nullptr;
}

} // namespace mhf::mh3u
