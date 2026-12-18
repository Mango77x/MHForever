#version 450
// The GE's texture function, fog, alpha test and depth range (vk_backend.cpp). Matches kDrawFragment (gl_shaders.hpp).
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) in vec3 v_spec;
layout(location = 3) in float v_fog;
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(push_constant) uniform Draw {
    vec4 uv_xform;
    vec2 target;
    vec2 zrange;
    vec4 env;
    vec4 fog_color;
    ivec4 tex;
    ivec4 misc;
    ivec4 alpha;
} p;
layout(location = 0) out vec4 o_color;
bool compare(int f, int a, int b) {
    if (f == 0) return false;
    if (f == 1) return true;
    if (f == 2) return a == b;
    if (f == 3) return a != b;
    if (f == 4) return a < b;
    if (f == 5) return a <= b;
    if (f == 6) return a > b;
    return a >= b;
}
void main() {
    vec4 c = v_color;
    if (p.misc.x == 0) {
        if (p.tex.x != 0) {
            vec4 t = texture(u_tex, v_uv);
            int func = p.tex.y;
            bool rgba = p.tex.z != 0;
            if (func == 0) { c.rgb *= t.rgb; if (rgba) c.a *= t.a; }
            else if (func == 1) { c.rgb = rgba ? mix(c.rgb, t.rgb, t.a) : t.rgb; }
            else if (func == 2) { c.rgb = mix(c.rgb, p.env.rgb, t.rgb); if (rgba) c.a *= t.a; }
            else if (func == 3) { c.rgb = t.rgb; if (rgba) c.a = t.a; }
            else { c.rgb += t.rgb; if (rgba) c.a *= t.a; }
            if (p.tex.w != 0) c.rgb *= 2.0;
        }
        c.rgb = min(c.rgb + v_spec, vec3(1.0));
        if (p.misc.y != 0) c.rgb = mix(p.fog_color.rgb, c.rgb, clamp(v_fog, 0.0, 1.0));
        if (p.misc.w != 1) {
            int a = int(clamp(c.a, 0.0, 1.0) * 255.0 + 0.5) & p.alpha.y;
            if (!compare(p.misc.w, a, p.alpha.x & p.alpha.y)) discard;
        }
        if (p.misc.z != 0) {
            float z = gl_FragCoord.z * 65535.0;
            if (z < p.zrange.x || z > p.zrange.y + 0.5) discard;
        }
    }
    o_color = clamp(c, 0.0, 1.0);
}
