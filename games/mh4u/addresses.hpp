#pragma once

// Where the code and data games/mh4u uses sit in each release it knows (4 Ultimate's 1.0 of each, without the 1.1
// update, and the Japanese Monster Hunter 4G's cartridge, Rev 1).
// The European 1.0's functions were found through each class's table of virtual functions; the North American 1.0's
// by the same code (its first sixteen instructions, with branch and literal offsets set aside) near the European
// address, each found once and referenced from as many tables as in the European one. Both keep their data at the same
// addresses. 4G's functions were found by class and slot in its own tables (each class's record holds its name, and
// its getDTI is slot 5), and their first sixteen instructions match the European ones. Its data was found through the
// virtual functions of both releases that load it, compared literal by literal (the same comparison gives back the
// North American data exactly), and checked in memory at run time: each instance's table of virtual functions has the
// same code as the European instance's, and sMhMain's cap, sLtRender's settings word and the HUD's neighbourhood read
// alike. 4G has fewer singletons than 4 Ultimate, so its pointers sit closer together.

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
    // The instances' pointers and the quest HUD (frame_rate.hpp, quest_hud.hpp, widescreen.hpp).
    std::uint32_t main;         // sMhMain's instance
    std::uint32_t game_control; // sGameControl's
    std::uint32_t camera;       // sMhCamera's (sCamera)
    std::uint32_t render;       // sLtRender's
    std::uint32_t pad;          // sMhPad's
    std::uint32_t hud;          // the quest HUD
    std::uint32_t panels;       // its panel block
};

inline constexpr std::uint64_t kEurope = 0x0004000000126100ull;       // CTR-P-BFGP
inline constexpr std::uint64_t kNorthAmerica = 0x0004000000126300ull; // CTR-P-BFGE
inline constexpr std::uint64_t kJapan = 0x000400000011D700ull;        // CTR-P-BFGJ, Monster Hunter 4G

// MH4UltimateDC's notes (GPL-3.0, research only) give the North American 1.3.0's addresses, which the comments in
// filters.hpp and widescreen.hpp keep.
inline constexpr Addresses kEurope10{
    0x002bc128, 0x001b0794, 0x002bd42c, 0x002d3058, 0x003b06f4, 0x003b2828, 0x0025642c,
    {0x00c45d38, 0x002534c8, 0x0032e224},
    0x0105718c, 0x00fb6b7c, 0x01057294, 0x010572c4, 0x010572d8, 0x01082604, 0x01082ce4,
};

inline constexpr Addresses kNorthAmerica10{
    0x002bc108, 0x001b0794, 0x002bd40c, 0x002d3038, 0x003b06dc, 0x003b2810, 0x0025642c,
    {0x00c45d10, 0x002534c8, 0x0032e20c},
    0x0105718c, 0x00fb6b7c, 0x01057294, 0x010572c4, 0x010572d8, 0x01082604, 0x01082ce4,
};

inline constexpr Addresses kJapanRev1{
    0x002af204, 0x001a9980, 0x002b0508, 0x002c6134, 0x0039c0c0, 0x0039e1f8, 0x0024b148,
    {0x00c1e438, 0x002481e4, 0x003203a0},
    0x01028b9c, 0x00f886a0, 0x01028bfc, 0x01028c18, 0x01028c2c, 0x01053e98, 0x01054578,
};

// The addresses for a title, or nullptr when games/mh4u does not know it (another game, or a release not mapped).
inline const Addresses* addresses_for(std::uint64_t program_id) {
    if (program_id == kEurope) return &kEurope10;
    if (program_id == kNorthAmerica) return &kNorthAmerica10;
    if (program_id == kJapan) return &kJapanRev1;
    return nullptr;
}

} // namespace mhf::mh4u
