#version 450
#extension GL_GOOGLE_include_directive : require
#define SMAA_INCLUDE_VS 0
#define SMAA_INCLUDE_PS 1
#include "smaa.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_offset[3];
layout(set = 0, binding = 0) uniform sampler2D u_color;
layout(location = 0) out vec4 o_edges;
void main() {
    o_edges = vec4(SMAAColorEdgeDetectionPS(v_uv, v_offset, u_color), 0.0, 1.0);
}
