#pragma once

// Monster Hunter 4 Ultimate's screen filters, each one switchable (docs/15-mh4u-plan.md, M9): every post-processing
// pass is a unit whose virtual render(this, cDraw*) records its draws, and a render that returns at once leaves the
// picture as the passes before it left it. CodeLibrary::replace puts such a render in place of the chosen ones.
// Classes, what each pass looks like and where MH4U uses it: MH4UltimateDC's notes (GPL-3.0,
// docs/research/screen-filters.md, USA 1.3.0); the European 1.0's renders were found through each class's table of
// virtual functions (slot 12).

#include "code_library.hpp"
#include "recomp_abi.hpp"

#include <cstdint>
#include <string>

namespace mhf::mh4u {

struct ScreenFilters {
    bool bloom = true;          // bright parts glow (title, village, field)
    bool depth_of_field = true; // cutscenes: the distance blurred
    bool motion_blur = true;    // the game's motion blur (uMultiBlurFilter: several frames blended)
    bool radial_blur = true;    // zoom blur from a point (roars, cutscenes)
    bool haze = true;           // heat haze

    // A comma list of the filters to leave out: "bloom", "dof", "motion_blur", "radial_blur", "haze".
    static ScreenFilters without(const std::string& names) {
        ScreenFilters f;
        const auto has = [&](const char* name) { return ("," + names + ",").find(std::string(",") + name + ",") != std::string::npos; };
        f.bloom = !has("bloom");
        f.depth_of_field = !has("dof");
        f.motion_blur = !has("motion_blur");
        f.radial_blur = !has("radial_blur");
        f.haze = !has("haze");
        return f;
    }

    void install(ctr::CodeLibrary& code) const {
        if (!bloom) code.replace(0x002bc128, &skip);          // uBloomFilter::render (USA 1.3.0: 0x002bc238)
        if (!depth_of_field) code.replace(0x001b0794, &skip); // uDOFFilter (0x001b0890)
        if (!depth_of_field) code.replace(0x002bd42c, &skip); // uBokehFilter (0x002bd53c)
        if (!motion_blur) code.replace(0x002d3058, &skip);    // uMultiBlurFilter (0x002d3168)
        if (!motion_blur) code.replace(0x003b06f4, &skip);    // uMotionBlurFilter, unused by MH4U (0x003b0804)
        if (!radial_blur) code.replace(0x003b2828, &skip);    // uRadialBlurFilter and uMhRadialBlurFilter (0x003b2938)
        if (!haze) code.replace(0x0025642c, &skip);           // uHazeFilter and uMhHazeFilter (0x0025655c)
    }

private:
    // Returns to the caller at once, as `bx lr` would.
    static void skip(ctr::recomp::Context* ctx) {
        const std::uint32_t lr = ctx->r[14];
        ctx->thumb = static_cast<std::uint8_t>(lr & 1);
        ctx->r[15] = lr & (ctx->thumb != 0 ? ~1u : ~3u);
    }
};

} // namespace mhf::mh4u
