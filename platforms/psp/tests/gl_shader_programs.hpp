#pragma once

// Every program the PSP renderer links (gl_backend.cpp), with the same two stages, for the shader tests.

#include "gl_shaders.hpp"
#include "smaa_shaders.hpp"

#include <string>
#include <vector>

namespace mhf::psp::test {

struct ShaderProgram {
    const char *name;
    std::string vertex;
    std::string fragment;
};

inline std::vector<ShaderProgram> renderer_programs() {
    using namespace gl_shaders;
    using smaa::Pass;
    return {
        {"draw", kDrawVertex, kDrawFragment},
        {"draw_plain", kDrawVertex, plain_draw_fragment()},
        {"present", kPresentVertex, kPresentFragment},
        {"overlay", kPresentVertex, kOverlayFragment},
        {"blur", kBlurVertex, kBlurFragment},
        {"shadow_map", kShadowMapVertex, kShadowMapFragment},
        {"shadow_factor", kShadowQuadVertex, kShadowFactorFragment},
        {"shadow_apply", kShadowQuadVertex, kShadowApplyFragment},
        {"shadow_facing", kShadowFacingVertex, kShadowFacingFragment},
        {"smaa_edge", smaa::vertex_shader(Pass::EdgeDetection), smaa::fragment_shader(Pass::EdgeDetection)},
        {"smaa_weight", smaa::vertex_shader(Pass::BlendingWeight), smaa::fragment_shader(Pass::BlendingWeight)},
        {"smaa_blend", smaa::vertex_shader(Pass::NeighborhoodBlending), smaa::fragment_shader(Pass::NeighborhoodBlending)},
    };
}

} // namespace mhf::psp::test
