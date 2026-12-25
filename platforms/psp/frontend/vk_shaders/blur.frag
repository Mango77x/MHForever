#version 450
// Five taps that stand for nine of a Gaussian (the two outer ones sample between texels), darkened by `dim`: the OpenGL
// renderer's kBlurFragment.
layout(location = 0) in vec2 v_uv;
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(push_constant) uniform Blur {
    vec2 uv_off;
    vec2 uv_scale;
    vec2 dir;
    float dim;
} p;
layout(location = 0) out vec4 o_color;
void main() {
    vec3 c = texture(u_tex, v_uv).rgb * 0.2270270270;
    c += texture(u_tex, v_uv + p.dir * 1.3846153846).rgb * 0.3162162162;
    c += texture(u_tex, v_uv - p.dir * 1.3846153846).rgb * 0.3162162162;
    c += texture(u_tex, v_uv + p.dir * 3.2307692308).rgb * 0.0702702703;
    c += texture(u_tex, v_uv - p.dir * 3.2307692308).rgb * 0.0702702703;
    o_color = vec4(c * p.dim, 1.0);
}
