#version 450
#extension GL_GOOGLE_include_directive : require
#define SMAA_INCLUDE_VS 0
#define SMAA_INCLUDE_PS 1
#include "smaa.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_pixcoord;
layout(location = 2) in vec4 v_offset[3];
layout(set = 0, binding = 0) uniform sampler2D u_edges;
layout(set = 1, binding = 0) uniform sampler2D u_area;
layout(set = 2, binding = 0) uniform sampler2D u_search;
layout(location = 0) out vec4 o_weights;
void main() {
    o_weights = SMAABlendingWeightCalculationPS(v_uv, v_pixcoord, v_offset, u_edges, u_area, u_search, vec4(0.0));
}
