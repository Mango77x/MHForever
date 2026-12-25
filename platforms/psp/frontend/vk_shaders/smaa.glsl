// SMAA 1x (third_party/smaa/SMAA.hlsl, MIT) for the Vulkan renderer: the OpenGL renderer's preset (smaa_shaders.cpp).
// Each smaa_* shader sets SMAA_INCLUDE_VS and SMAA_INCLUDE_PS, then includes this. All three passes draw a rectangle over
// the whole viewport (a triangle strip of four) and sample their images at row 0 at the top.
layout(push_constant) uniform Smaa {
    vec4 metrics; // 1 / width, 1 / height, width, height of the picture
} p;
#define SMAA_RT_METRICS p.metrics
#define SMAA_GLSL_3 1
#define SMAA_PRESET_HIGH 1
#include "../../../../third_party/smaa/SMAA.hlsl"

#if SMAA_INCLUDE_VS
vec2 smaa_corner() {
    return vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));
}
#endif
