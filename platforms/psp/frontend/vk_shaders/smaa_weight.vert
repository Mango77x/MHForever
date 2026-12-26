#version 450
#extension GL_GOOGLE_include_directive : require
// SMAA pass 2: how much each pixel takes of its neighbours, from the edges.
#define SMAA_INCLUDE_VS 1
#define SMAA_INCLUDE_PS 0
#include "smaa.glsl"
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_pixcoord;
layout(location = 2) out vec4 v_offset[3];
void main() {
    vec2 corner = smaa_corner();
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    v_uv = corner;
    SMAABlendingWeightCalculationVS(v_uv, v_pixcoord, v_offset);
}
