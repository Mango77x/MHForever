#version 450
// The GE's screen-space vertices into a render target (vk_backend.cpp). Matches kDrawVertex (gl_shaders.hpp); Vulkan's
// y points down and its depth runs 0..1, so PSP line 0 is the image's row 0 without a flip.
layout(location = 0) in vec4 a_pos;   // x, y in PSP pixels, z 0..65535, 1/w
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_spec;
layout(location = 4) in float a_fog;
layout(push_constant) uniform Draw {
    vec4 uv_xform; // scale.xy, offset.zw
    vec2 target;   // render target size in PSP pixels
    vec2 zrange;
    vec4 env;
    vec4 fog_color;
    ivec4 tex;     // enable, function, rgba, doubled
    ivec4 misc;    // clear, fog, zrange, alpha function
    ivec4 alpha;   // reference, mask
} p;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) out vec3 v_spec;
layout(location = 3) out float v_fog;
void main() {
    float w = 1.0 / a_pos.w;
    vec2 ndc = a_pos.xy / p.target * 2.0 - 1.0;
    float z = clamp(a_pos.z / 65535.0, 0.0, 1.0);
    gl_Position = vec4(ndc * w, z * w, w);
    v_uv = a_uv * p.uv_xform.xy + p.uv_xform.zw;
    v_color = a_color;
    v_spec = a_spec.rgb;
    v_fog = a_fog;
}
