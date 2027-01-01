#pragma once

// Where the code and data games/mh4u uses sit in each release it knows (4 Ultimate's 1.0 of each, the same with the
// game's update, 1.1, and the Japanese Monster Hunter 4G's cartridge, Rev 1).
// scripts/mh4u_addresses.py finds all of them in a release's executable alone, and gives each set below exactly. The
// engine registers its classes by name, which leads to each class's table of virtual functions, and from there to the
// function in a known place of the table or to the global where a single object stores its address as it is constructed.
// The quest HUD and its panels are static data, found by the functions that run their states and draw their kinds.
// docs/15-mh4u-plan.md tells how each fact was read in the game.

#include <array>
#include <cstdint>
#include <initializer_list>

namespace mhf::mh4u {

struct Addresses {
    std::uint32_t text_size;    // the size in bytes of the executable's code (its ExHeader): which executable this is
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
    std::uint32_t player;       // sPlayer's (action_state.hpp)
    std::uint32_t village;      // sVillage's (action_state.hpp)
    std::uint32_t save;         // sUserData's (circle_pad_pro.hpp)
    std::uint32_t hud;          // the quest HUD
    std::uint32_t panels;       // its panel block
    // Where the engine's objects keep what games/mh4u reads of them, which its versions differ in (games/mh3u has an older one).
    std::uint32_t viewports = 0x18;        // sCamera's eight viewports,
    std::uint32_t viewport_size = 0x1a8;   // the size of each,
    std::uint32_t viewport_display = 0x16; // and in it the screen it is for: 1 is the touch screen
    std::uint32_t render_flags = 0x6ba8;   // sLtRender's settings word
    // The interface's code, whose marks over people and things ask the camera where those stand on the screen (widescreen.hpp).
    std::uint32_t interface_begin = 0, interface_end = 0;
    bool more_layouts = false;             // layouts drawn by more shaders than one (widescreen.hpp)
};

inline constexpr std::uint64_t kEurope = 0x0004000000126100ull;       // CTR-P-BFGP
inline constexpr std::uint64_t kNorthAmerica = 0x0004000000126300ull; // CTR-P-BFGE
inline constexpr std::uint64_t kJapan = 0x000400000011D700ull;        // CTR-P-BFGJ, Monster Hunter 4G

inline constexpr Addresses kEurope10{
    0x00cec0ec,
    0x002bc128, 0x001b0794, 0x002bd42c, 0x002d3058, 0x003b06f4, 0x003b2828, 0x0025642c,
    {0x00c45d38, 0x002534c8, 0x0032e224},
    0x0105718c, 0x00fb6b7c, 0x01057294, 0x010572c4, 0x010572d8, 0x00fb83e8, 0x00edbe90, 0x00fcf7ec, 0x01082604, 0x01082ce4,
};

inline constexpr Addresses kNorthAmerica10{
    0x00cec0c4,
    0x002bc108, 0x001b0794, 0x002bd40c, 0x002d3038, 0x003b06dc, 0x003b2810, 0x0025642c,
    {0x00c45d10, 0x002534c8, 0x0032e20c},
    0x0105718c, 0x00fb6b7c, 0x01057294, 0x010572c4, 0x010572d8, 0x00fb83e8, 0x00edbe90, 0x00fcf7ec, 0x01082604, 0x01082ce4,
};

inline constexpr Addresses kEurope11{
    0x00cec784,
    0x002bc258, 0x001b0890, 0x002bd55c, 0x002d3188, 0x003b082c, 0x003b2960, 0x0025655c,
    {0x00c463d0, 0x002535f8, 0x0032e35c},
    0x01057194, 0x00fb6b7c, 0x0105729c, 0x010572cc, 0x010572e0, 0x00fb83e8, 0x00edbe90, 0x00fcf7ec, 0x0108260c, 0x01082cec,
};

inline constexpr Addresses kNorthAmerica11{
    0x00cec734,
    0x002bc238, 0x001b0890, 0x002bd53c, 0x002d3168, 0x003b0804, 0x003b2938, 0x0025655c,
    {0x00c46380, 0x002535f8, 0x0032e338},
    0x01057194, 0x00fb6b7c, 0x0105729c, 0x010572cc, 0x010572e0, 0x00fb83e8, 0x00edbe90, 0x00fcf7ec, 0x0108260c, 0x01082cec,
};

inline constexpr Addresses kJapanRev1{
    0x00cbf178,
    0x002af204, 0x001a9980, 0x002b0508, 0x002c6134, 0x0039c0c0, 0x0039e1f8, 0x0024b148,
    {0x00c1e438, 0x002481e4, 0x003203a0},
    0x01028b9c, 0x00f886a0, 0x01028bfc, 0x01028c18, 0x01028c2c, 0x00f89ef0, 0x00ead224, 0x00fa1290, 0x01053e98, 0x01054578,
};

// The addresses for a title's executable, whose code takes `text_size` bytes, or nullptr when games/mh4u does not know
// it (another game, or a release not mapped). A copy with the update has the game's own title id and the update's code.
inline const Addresses* addresses_for(std::uint64_t program_id, std::uint32_t text_size) {
    const auto pick = [&](std::initializer_list<const Addresses*> releases) -> const Addresses* {
        for (const Addresses* a : releases) {
            if (a->text_size == text_size) return a;
        }
        return nullptr;
    };
    if (program_id == kEurope) return pick({&kEurope10, &kEurope11});
    if (program_id == kNorthAmerica) return pick({&kNorthAmerica10, &kNorthAmerica11});
    if (program_id == kJapan) return pick({&kJapanRev1});
    return nullptr;
}

// The game's name, for its window and menu, or nullptr when it is another game.
inline const char* name_for(std::uint64_t program_id) {
    if (program_id == kEurope || program_id == kNorthAmerica) return "Monster Hunter 4 Ultimate";
    return program_id == kJapan ? "Monster Hunter 4G" : nullptr;
}

} // namespace mhf::mh4u
