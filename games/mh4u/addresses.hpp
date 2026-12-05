#pragma once

// Where the code games/mh4u changes sits in each release it knows (version 1.0 of each, without the 1.1 update).
// The European 1.0's functions were found through each class's table of virtual functions; the North American 1.0's
// by the same code (its first sixteen instructions, with branch and literal offsets set aside) near the European
// address, each found once and referenced from as many tables as in the European one. Both releases keep their data
// at the same addresses (sMhMain, sMhPad, sLtRender, sCamera and the quest HUD: quest_hud.hpp, frame_rate.hpp,
// widescreen.hpp), so only functions differ here.

#include <array>
#include <cstdint>

namespace mhf::mh4u {

struct Addresses {
    // The screen filters' render functions (filters.hpp).
    std::uint32_t bloom;        // uBloomFilter::render
    std::uint32_t dof;          // uDOFFilter
    std::uint32_t bokeh;        // uBokehFilter
    std::uint32_t multi_blur;   // uMultiBlurFilter
    std::uint32_t motion_blur;  // uMotionBlurFilter, unused by MH4U
    std::uint32_t radial_blur;  // uRadialBlurFilter and uMhRadialBlurFilter
    std::uint32_t haze;         // uHazeFilter and uMhHazeFilter
    // getProjMatrix of uMhCamera (play), uFreeCamera and uMotionCamera (cutscenes) (widescreen.hpp).
    std::array<std::uint32_t, 3> cameras;
};

inline constexpr std::uint64_t kEurope = 0x0004000000126100ull;       // CTR-P-BFGP
inline constexpr std::uint64_t kNorthAmerica = 0x0004000000126300ull; // CTR-P-BFGE

// MH4UltimateDC's notes (GPL-3.0, research only) give the North American 1.3.0's addresses, which the comments in
// filters.hpp and widescreen.hpp keep.
inline constexpr Addresses kEurope10{
    0x002bc128, 0x001b0794, 0x002bd42c, 0x002d3058, 0x003b06f4, 0x003b2828, 0x0025642c,
    {0x00c45d38, 0x002534c8, 0x0032e224},
};

inline constexpr Addresses kNorthAmerica10{
    0x002bc108, 0x001b0794, 0x002bd40c, 0x002d3038, 0x003b06dc, 0x003b2810, 0x0025642c,
    {0x00c45d10, 0x002534c8, 0x0032e20c},
};

// The addresses for a title, or nullptr when games/mh4u does not know it (another game, or a release not mapped).
inline const Addresses* addresses_for(std::uint64_t program_id) {
    if (program_id == kEurope) return &kEurope10;
    if (program_id == kNorthAmerica) return &kNorthAmerica10;
    return nullptr;
}

} // namespace mhf::mh4u
