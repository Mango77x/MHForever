#version 450
#extension GL_GOOGLE_include_directive : require
// SMAA pass 3: each pixel blended with its neighbours by the weights, into the render target.
#define SMAA_INCLUDE_VS 1
#define SMAA_INCLUDE_PS 0
#include "smaa.glsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_offset;
void main() {
    vec2 corner = smaa_corner();
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    v_uv = corner;
    SMAANeighborhoodBlendingVS(v_uv, v_offset);
}
