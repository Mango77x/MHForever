#version 450
#extension GL_GOOGLE_include_directive : require
#define SMAA_INCLUDE_VS 0
#define SMAA_INCLUDE_PS 1
#include "smaa.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_offset;
layout(set = 0, binding = 0) uniform sampler2D u_color;
layout(set = 1, binding = 0) uniform sampler2D u_blend;
layout(location = 0) out vec4 o_color;
void main() {
    o_color = SMAANeighborhoodBlendingPS(v_uv, v_offset, u_color, u_blend);
}
