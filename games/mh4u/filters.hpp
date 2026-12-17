#pragma once

// Monster Hunter 4 Ultimate's screen filters, each one switchable (docs/15-mh4u-plan.md, M9): every post-processing
// pass is a unit whose virtual render(this, cDraw*) records its draws, and a render that returns at once leaves the
// picture as the passes before it left it. CodeLibrary::replace puts such a render in place of the chosen ones.
// The classes carry their names in the executable (uBloomFilter, uDOFFilter...), and render is function 12 of each
// one's table of virtual functions; scripts/mh4u_addresses.py finds each release's (addresses.hpp).

#include "addresses.hpp"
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

    void install(ctr::CodeLibrary& code, const Addresses& at) const {
        if (!bloom) code.replace(at.bloom, &skip);
        if (!depth_of_field) code.replace(at.dof, &skip);
        if (!depth_of_field) code.replace(at.bokeh, &skip);
        if (!motion_blur) code.replace(at.multi_blur, &skip);
        if (!motion_blur) code.replace(at.motion_blur, &skip);
        if (!radial_blur) code.replace(at.radial_blur, &skip);
        if (!haze) code.replace(at.haze, &skip);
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
