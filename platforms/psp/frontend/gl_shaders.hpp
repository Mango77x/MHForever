#pragma once

// The GLSL of the PSP renderer (gl_backend.cpp), written for desktop OpenGL 3.3. On OpenGL ES 3.0 (Android) each stage
// is compiled through gles_shader() below. Kept apart so that tests can check every stage both ways
// (tests/test_gl_shaders.cpp).

#include <string>
#include <string_view>

namespace mhf::psp::gl_shaders {

// A stage written for GLSL 3.30 as OpenGL ES 3.0 takes it: its own first line and default precisions, the highest the
// language has, which every OpenGL ES 3.0 device must offer in both stages.
inline std::string gles_shader(std::string_view source) {
    constexpr std::string_view kDesktop = "#version 330 core";
    if (source.substr(0, kDesktop.size()) != kDesktop) return std::string(source);
    std::string es = "#version 300 es\n"
                     "precision highp float;\n"
                     "precision highp int;\n"
                     "precision highp sampler2D;\n"
                     "precision highp usampler2D;\n"
                     "precision highp isampler2D;";
    es.append(source.substr(kDesktop.size()));
    return es;
}

// ---------------------------------------------------------------- projected shadows (MHF_SHADOW=1)
//
// With the whole map on (LiveSettings::shadow_whole_map) everything solid casts, and the surfaces the camera sees that turn
// away from the sun are darkened from their real triangles. Without it only objects cast: what is skinned (the hunter, the
// monsters) and what the game places with its own matrix and is small enough. Everything happens in eye space, because the
// game keeps its camera in the world matrix: there is no world frame to recover, and the game's light is already there.
// Run once per picture, between the 3D scene and the 2D drawing over it.

inline constexpr const char *kShadowMapVertex = R"(#version 330 core
layout(location = 0) in vec3 a_eye;
layout(location = 1) in vec2 a_uv;
uniform vec3 u_center, u_right, u_up, u_dir; // the sun's box in eye space; u_dir points to the sun
uniform vec3 u_half;
out vec2 v_uv;
void main() {
    vec3 d = a_eye - u_center;
    gl_Position = vec4(dot(d, u_right) / u_half.x, dot(d, u_up) / u_half.y, -dot(d, u_dir) / u_half.z, 1.0);
    v_uv = a_uv;
}
)";

// Cut-outs keep the shape of their leaves: the texels the game's alpha test throws away are thrown away here too.
inline constexpr const char *kShadowMapFragment = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec4 u_uv_xform;
uniform int u_alpha_func, u_alpha_ref, u_alpha_mask; // u_alpha_func 1: nothing is thrown away
uniform int u_clamp_s, u_clamp_t;
uniform float u_scenery;                             // 1: scenery, whose shadows have soft edges even close to it
uniform float u_push_limit;                          // the most a surface is pushed away from the sun, in depth
out vec4 o_color;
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
    if (u_alpha_func != 1) {
        ivec2 size = textureSize(u_tex, 0);
        ivec2 t = ivec2(floor((v_uv * u_uv_xform.xy + u_uv_xform.zw) * vec2(size)));
        t.x = u_clamp_s != 0 ? clamp(t.x, 0, size.x - 1) : ((t.x % size.x) + size.x) % size.x;
        t.y = u_clamp_t != 0 ? clamp(t.y, 0, size.y - 1) : ((t.y % size.y) + size.y) % size.y;
        int a = int(clamp(texelFetch(u_tex, t, 0).a, 0.0, 1.0) * 255.0 + 0.5) & u_alpha_mask;
        if (!compare(u_alpha_func, a, u_alpha_ref & u_alpha_mask)) discard;
    }
    // Pushed away from the sun by its slope in the map, so that the scenery does not shadow itself. With a limit: a wall almost
    // along the rays would go so far back that sun leaks onto the ledges at its foot.
    float slope = max(abs(dFdx(gl_FragCoord.z)), abs(dFdy(gl_FragCoord.z)));
    gl_FragDepth = gl_FragCoord.z + min(3.0 * slope, u_push_limit);
    o_color = vec4(u_scenery);
}
)";

inline constexpr const char *kShadowQuadVertex = R"(#version 330 core
void main() {
    vec2 p = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// For every pixel of the scene, how much light is left. The depth is the GE's screen depth (0..1 for z 0..65535): the scene's
// projection and viewport turn it back into the eye space position, as the Ge computed it.
inline constexpr const char *kShadowFactorFragment = R"(#version 330 core
uniform sampler2D u_depth, u_map, u_kind, u_player_map;
uniform vec3 u_player_center;                        // the player's own small map, with the sun's box of the same axes
uniform float u_player_half;                         // half its side: 0 when there is none
uniform vec2 u_size;                                 // the target in pixels
uniform vec4 u_proj;                                 // projection elements 0, 5, 10, 11
uniform vec2 u_proj_z;                               // elements 14, 15
uniform vec2 u_vz;                                   // viewport depth scale and centre
uniform vec4 u_vp;                                   // viewport: x and y scale, x and y centre minus the screen offset
uniform float u_pixel;                               // pixels of the target per PSP pixel
uniform vec3 u_center, u_right, u_up, u_dir, u_half; // the sun's box, as in kShadowMapVertex
uniform vec3 u_rc0, u_rc1, u_rc2, u_t;               // this picture's eye space to the map's (in-between pictures)
uniform float u_darkness, u_bias, u_drop, u_soft;    // u_drop: how far below a caster its shadow still reaches
uniform vec3 u_fog;                                  // the game's fog: end, scale, and how hard the shadows fade in it (0: not)
uniform int u_down;                                  // pixels of the picture per pixel of the factor, each way
uniform ivec3 u_taps;                                // looks at the map for what is in the way, for the shade, and at the player's
out vec4 o_color;
// The next of a spiral of points around a pixel: the golden angle on. Turned from the last, as a sine and a cosine for each
// cost a phone more than the looks themselves.
vec2 onward(vec2 p) { return vec2(p.x * -0.7373688 - p.y * 0.6754904, p.x * 0.6754904 + p.y * -0.7373688); }
float eye_z(float d) {
    float zn = (d * 65535.0 - u_vz.y) / u_vz.x;
    return (u_proj_z.x - zn * u_proj_z.y) / (zn * u_proj.w - u_proj.z);
}
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
// The player's own shadow here (0..1), from its small map.
float player_shadow(vec3 v, float bias_world, vec2 start) {
    if (u_player_half <= 0.0) return 0.0;
    vec3 from = v + u_center - u_player_center;
    vec3 l = vec3(dot(from, u_right), dot(from, u_up), -dot(from, u_dir) / 3.0) / u_player_half;
    if (max(abs(l.x), abs(l.y)) >= 1.0) return 0.0;
    float span = 6.0 * u_player_half, texel = 1.0 / float(textureSize(u_player_map, 0).x);
    vec2 uv = l.xy * 0.5 + 0.5;
    float here = min(l.z * 0.5 + 0.5, 1.0), bias = bias_world / span, shade = 0.0;
    vec2 way = start;
    for (int i = 0; i < u_taps.z; ++i) {
        float r = 2.5 * sqrt((float(i) + 0.5) / float(u_taps.z));
        if (here - texture(u_player_map, uv + way * r * texel).r > bias) shade += 1.0;
        way = onward(way);
    }
    return shade / float(u_taps.z);
}
void main() {
    o_color = vec4(1.0, 1.0, 1.0, 0.0); // alpha: how much of the shadow here is the scenery's (only that is blurred afterwards)
    ivec2 ip = ivec2(gl_FragCoord.xy) * u_down;
    float d = texelFetch(u_depth, ip, 0).r;
    if (d >= 0.99995) return; // the sky
    float ze = eye_z(d);
    // In a misty zone the fog hides what is far: its shadows fade with it, as the game fades the colours.
    float dark = u_darkness * (u_fog.z > 0.0 ? pow(clamp((ze + u_fog.x) * u_fog.y, 0.0, 1.0), u_fog.z) : 1.0);
    float w = u_proj.w * ze + u_proj_z.y;
    vec2 ndc = ((vec2(ip) + 0.5) / u_pixel - u_vp.zw) / u_vp.xy;
    vec3 x = vec3(ndc.x * w / u_proj.x, ndc.y * w / u_proj.y, ze) - u_t;
    vec3 v = vec3(dot(u_rc0, x), dot(u_rc1, x), dot(u_rc2, x)) - u_center;
    vec3 l = vec3(dot(v, u_right) / u_half.x, dot(v, u_up) / u_half.y, -dot(v, u_dir) / u_half.z);
    float edge = max(abs(l.x), abs(l.y));
    float step_size = abs(eye_z(d + 1.0 / 65535.0) - ze); // one step of the GE's depth, as a distance
    float turn = ign(gl_FragCoord.xy) * 6.2831853;
    vec2 start = vec2(cos(turn), sin(turn));
    float player = player_shadow(v, u_bias + 1.5 * step_size, start);
    o_color = vec4(vec3(1.0 - dark * player), 0.0);
    if (edge >= 1.0 || abs(l.z) >= 1.0) return;
    vec2 uv = l.xy * 0.5 + 0.5;
    float here = l.z * 0.5 + 0.5, span = 2.0 * u_half.z;
    float bias = (u_bias + 1.5 * step_size) / span;
    float texel = 1.0 / float(textureSize(u_map, 0).x);
    // The radii below are in texels of the biggest map: a smaller one keeps the same softness, with its own coarser texels.
    float fine = float(textureSize(u_map, 0).x) / 8192.0;
    bias = (u_bias / sqrt(fine) + 1.5 * step_size) / span;
    float shade = 0.0;
    // The farther the caster, the softer the edge: sharp at the feet, blurred for a ledge high up, as under the real sun. Low
    // polygons cast straight edges, which this hides.
    float blockers = 0.0, found = 0.0, scenery = 0.0;
    vec2 way = start;
    for (int i = 0; i < u_taps.x; ++i) {
        // Most of the looks stay near the middle: spread evenly, they would step over what is thin, a trunk or a cat, and it would
        // cast nothing on most pixels.
        float q = (float(i) + 0.5) / float(u_taps.x), r = 24.0 * fine * q * q;
        vec2 at = uv + way * r * texel;
        way = onward(way);
        float gap = here - texture(u_map, at).r;
        if (gap > bias) { blockers += gap * span; found += 1.0; scenery += texture(u_kind, at).r; }
    }
    if (found == 0.0) return;
    // The low polygons of the scenery cast straight edges, also on themselves, right next to what casts them.
    float share = scenery / found; // characters and objects keep their shadows sharper
    float radius = min(u_soft + blockers / found * mix(0.005, 0.03, share) / (2.0 * u_half.x * texel), 32.0 * fine);
    radius = max(radius, 16.0 * fine * share);
    way = start;
    for (int i = 0; i < u_taps.y; ++i) {
        float r = radius * sqrt((float(i) + 0.5) / float(u_taps.y));
        float gap = here - texture(u_map, uv + way * r * texel).r;
        way = onward(way);
        if (gap > bias) shade += 1.0 - smoothstep(0.6 * u_drop, u_drop, gap * span);
    }
    shade *= (1.0 - smoothstep(0.9, 1.0, edge)) / float(u_taps.y);
    o_color = vec4(vec3(1.0 - dark * max(shade, player)), share);
}
)";


// With a small blur: the wide soft edges come from a few samples, which would show as grain.
inline constexpr const char *kShadowApplyFragment = R"(#version 330 core
uniform sampler2D u_factor, u_depth, u_mask;
uniform int u_mask_on; // u_mask: how much see-through effects that keep no depth (splashes, dust) cover each pixel
uniform vec4 u_proj;   // as in the factor's shader: for the depth back to eye space
uniform vec2 u_proj_z, u_vz;
float eye_z(float d) {
    float zn = (d * 65535.0 - u_vz.y) / u_vz.x;
    return (u_proj_z.x - zn * u_proj_z.y) / (zn * u_proj.w - u_proj.z);
}
uniform int u_step, u_down; // u_down: pixels of the picture per pixel of the factor, each way
out vec4 o_color;
void main() {
    ivec2 full = ivec2(gl_FragCoord.xy), ip = full / u_down, size = textureSize(u_factor, 0) - ivec2(1);
    vec4 sum = vec4(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) sum += texelFetch(u_factor, clamp(ip + ivec2(x, y) * u_step, ivec2(0), size), 0);
    }
    sum /= 9.0;
    vec3 sharp = texelFetch(u_factor, ip, 0).rgb;
    if (u_down > 1) {
        // Brought up by the nearest pixels of the factor at the same depth: a shadow must not spill over the edge of what stands
        // in front of it, as a plain blend would.
        float here = texelFetch(u_depth, full, 0).r;
        vec2 at = (vec2(full) + 0.5) / float(u_down) - 0.5;
        ivec2 corner = ivec2(floor(at));
        vec2 f = at - vec2(corner);
        vec3 total = vec3(0.0);
        float weight = 0.0, nearest = 1e9;
        vec3 closest = sharp;
        for (int y = 0; y <= 1; ++y) {
            for (int x = 0; x <= 1; ++x) {
                ivec2 k = clamp(corner + ivec2(x, y), ivec2(0), size);
                float gap = abs(texelFetch(u_depth, k * u_down, 0).r - here);
                float w = (x == 1 ? f.x : 1.0 - f.x) * (y == 1 ? f.y : 1.0 - f.y) * exp(-gap * 4000.0) + 1e-5;
                vec3 c = texelFetch(u_factor, k, 0).rgb;
                total += c * w;
                weight += w;
                if (gap < nearest) { nearest = gap; closest = c; }
            }
        }
        sharp = weight > 0.02 ? total / weight : closest;
    }
    // Only the scenery's wide edges have grain: the shadows of characters and objects stay as they are.
    vec3 shade = mix(sharp, sum.rgb, clamp(sum.a * 4.0, 0.0, 1.0));
    // What such an effect covers keeps its own colour: the shade belongs to the ground behind it.
    // Only where the effect stands well in front of what is left there: not under what was drawn later in front of it (the
    // sky's backdrop is drawn first, the ground over it), and not on what it lies on (the snow and mud painted on the ground
    // take the shade with it).
    if (u_mask_on != 0) {
        vec4 m = texelFetch(u_mask, full, 0);
        float behind = abs(eye_z(texelFetch(u_depth, full, 0).r)) - abs(eye_z(m.a));
        // r: what is blended over (it may be paint lying on the ground); g: light added, which never is, and counts down to it.
        float covered = m.r * clamp((behind - 20.0) / 30.0, 0.0, 1.0);
        if (behind > -2.0) covered = 1.0 - (1.0 - covered) * (1.0 - m.g);
        shade = mix(shade, vec3(1.0), covered);
    }
    o_color = vec4(shade, 1.0);
}
)";

// The surfaces turned away from the sun, drawn over the factor against the scene's depth. Vertices are in the eye space of
// the map's picture; an in-between picture moves them to its own.
inline constexpr const char *kShadowFacingVertex = R"(#version 330 core
layout(location = 0) in vec3 a_eye;
layout(location = 1) in float a_reach;
layout(location = 2) in float a_depth; // what to add to the depth worked out here to get the one the game drew it with
uniform vec4 u_proj, u_vp;
uniform vec2 u_proj_z, u_vz, u_target;
uniform vec3 u_rc0, u_rc1, u_rc2, u_t; // this picture's eye space to the map's, as in kShadowFactorFragment
uniform vec3 u_f0, u_f1, u_f2, u_ft;  // the eye space these triangles were worked out in to the map's: they last a few flips
uniform int u_clear;                  // 1: taking the shadows off pieces of the air, at their exact depth
uniform vec3 u_fog;                   // as in kShadowFactorFragment
out float v_reach, v_fog, v_ze; // v_ze: the eye depth of the piece itself, before any correction
void main() {
    vec3 m = u_f0 * a_eye.x + u_f1 * a_eye.y + u_f2 * a_eye.z + u_ft;
    vec3 e = vec3(dot(m, vec3(u_rc0.x, u_rc1.x, u_rc2.x)), dot(m, vec3(u_rc0.y, u_rc1.y, u_rc2.y)),
             dot(m, vec3(u_rc0.z, u_rc1.z, u_rc2.z))) + u_t;
    float w = u_proj.w * e.z + u_proj_z.y;
    vec2 pixel = e.xy * u_proj.xy / w * u_vp.xy + u_vp.zw;
    // Layers of ground lie a little over the surface shaded here, and would cut the shade along their edges: it is drawn a little
    // nearer to the camera, along the line of sight, which leaves it in the same place on the screen. Enough to cover what an
    // in-between picture's depth is off by: on walls almost along the sun, where the map's own shadow does not hold, the shade
    // came and went with it.
    float e_length = max(length(e), 1.0);
    // Cut-outs are pulled nearer too: their holes are told by v_ze below, the piece's own depth; unpulled they fought with
    // the surface itself in in-between pictures, where the correction to the game's depth does not hold.
    float ze = u_clear != 0 ? e.z : e.z * max(1.0 - 40.0 / e_length, 0.0);
    float z = ((u_proj.z * ze + u_proj_z.x) / (u_proj.w * ze + u_proj_z.y) * u_vz.x + u_vz.y) / 65535.0 + a_depth;
    gl_Position = vec4((pixel / u_target * 2.0 - 1.0) * w, (z * 2.0 - 1.0) * w, w);
    v_reach = a_reach;
    v_ze = e.z;
    v_fog = u_fog.z > 0.0 ? pow(clamp((e.z + u_fog.x) * u_fog.y, 0.0, 1.0), u_fog.z) : 1.0;
}
)";
inline constexpr const char *kShadowFacingFragment = R"(#version 330 core
in float v_reach, v_fog, v_ze;
uniform float u_darkness;
uniform int u_clear, u_down;
uniform sampler2D u_depth;
uniform vec4 u_proj;
uniform vec2 u_proj_z, u_vz;
out vec4 o_color;
float eye_z(float d) {
    float zn = (d * 65535.0 - u_vz.y) / u_vz.x;
    return (u_proj_z.x - zn * u_proj_z.y) / (zn * u_proj.w - u_proj.z);
}
void main() {
    float scene = texelFetch(u_depth, ivec2(gl_FragCoord.xy) * u_down, 0).r;
    // Only where the scene's depth is this very piece: not what stands before it, nor what shows through its gaps.
    if (u_clear != 0 && abs(scene - gl_FragCoord.z) > 0.0004) discard;
    // The rest against the scene's depth, with a little to spare on slopes.
    float spare = max(abs(dFdx(gl_FragCoord.z)), abs(dFdy(gl_FragCoord.z))) + 8.0 / 16777216.0;
    // A cut-out: only where the picture shows this very piece, not what lies behind its holes.
    bool exact = v_reach > 1.5;
    // Measured in the world, from the piece's own eye depth: the correction to the game's depth holds only for the game's own
    // pictures, and moved an in-between picture's piece by tens of units. What shows through a hole lies well behind it.
    if (u_clear == 0 && exact && abs(abs(eye_z(scene)) - abs(v_ze)) > 40.0) discard;
    if (u_clear == 0 && gl_FragCoord.z > scene + spare) discard;
    float reach = exact ? v_reach - 2.0 : v_reach;
    o_color = vec4(vec3(1.0 - u_darkness * v_fog * (1.0 - reach)), 1.0);
}
)";

inline constexpr const char *kDrawVertex = R"(#version 330 core
layout(location = 0) in vec4 a_pos;   // x, y in PSP pixels, z 0..65535, 1/w
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_spec;
layout(location = 4) in float a_fog;
uniform vec2 u_target;                // render target size in PSP pixels
uniform vec4 u_uv_xform;              // scale.xy, offset.zw
out vec2 v_uv;
out vec4 v_color;
out vec3 v_spec;
out float v_fog;
void main() {
    float w = 1.0 / a_pos.w;
    vec2 ndc = a_pos.xy / u_target * 2.0 - 1.0;
    float z = clamp(a_pos.z / 65535.0, 0.0, 1.0) * 2.0 - 1.0;
    gl_Position = vec4(ndc * w, z * w, w);
    v_uv = a_uv * u_uv_xform.xy + u_uv_xform.zw;
    v_color = a_color;
    v_spec = a_spec.rgb;
    v_fog = a_fog;
}
)";

// A draw that throws no pixel away has a program of its own (plain_draw_fragment): a program that might, even when it does
// not, keeps the GPU from settling what is hidden before it works on it.
inline constexpr const char *kDrawFragment = R"(#version 330 core
in vec2 v_uv;
in vec4 v_color;
in vec3 v_spec;
in float v_fog;
uniform sampler2D u_tex;
uniform int u_tex_enable;
uniform int u_tex_func;
uniform int u_tex_rgba;
uniform int u_tex_double;
uniform vec3 u_env;
uniform int u_clear;
uniform int u_fog_enable;
uniform vec3 u_fog_color;
uniform int u_alpha_func;
uniform int u_alpha_ref;
uniform int u_alpha_mask;
uniform int u_zrange_enable;
uniform vec2 u_zrange;
uniform int u_mask_out; // how much this covers, for the shadows' mask of see-through effects: 1 by its alpha, 2 by the light it adds
out vec4 o_color;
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
    if (u_clear == 0) {
        if (u_tex_enable != 0) {
            vec4 t = texture(u_tex, v_uv);
            if (u_tex_func == 0) { c.rgb *= t.rgb; if (u_tex_rgba != 0) c.a *= t.a; }
            else if (u_tex_func == 1) { c.rgb = u_tex_rgba != 0 ? mix(c.rgb, t.rgb, t.a) : t.rgb; }
            else if (u_tex_func == 2) { c.rgb = mix(c.rgb, u_env, t.rgb); if (u_tex_rgba != 0) c.a *= t.a; }
            else if (u_tex_func == 3) { c.rgb = t.rgb; if (u_tex_rgba != 0) c.a = t.a; }
            else { c.rgb += t.rgb; if (u_tex_rgba != 0) c.a *= t.a; }
            if (u_tex_double != 0) c.rgb *= 2.0;
        }
        c.rgb = min(c.rgb + v_spec, vec3(1.0));
        if (u_fog_enable != 0) c.rgb = mix(u_fog_color, c.rgb, clamp(v_fog, 0.0, 1.0));
#ifndef MHF_PLAIN
        if (u_alpha_func != 1) {
            int a = int(clamp(c.a, 0.0, 1.0) * 255.0 + 0.5) & u_alpha_mask;
            if (!compare(u_alpha_func, a, u_alpha_ref & u_alpha_mask)) discard;
        }
        if (u_zrange_enable != 0) {
            float z = gl_FragCoord.z * 65535.0;
            if (z < u_zrange.x || z > u_zrange.y + 0.5) discard;
        }
#endif
    }
    o_color = clamp(c, 0.0, 1.0);
#ifndef MHF_PLAIN
    if (u_mask_out != 0) { // how much it covers, and how near it is; its clear parts cover nothing
        float covers = u_mask_out == 2 ? max(max(o_color.r, o_color.g), o_color.b) * o_color.a : o_color.a;
        if (covers < 0.004) discard;
        o_color = vec4(covers, covers, 0.0, gl_FragCoord.z); // r or g, by the colour mask: see shadow_mask_effect
    }
#endif
}
)";

inline std::string plain_draw_fragment() {
    std::string source = kDrawFragment;
    source.insert(source.find('\n') + 1, "#define MHF_PLAIN 1\n");
    return source;
}

// Draws a texture over the whole viewport; row 0 of the texture (PSP line 0) at the top.
inline constexpr const char *kPresentVertex = R"(#version 330 core
uniform vec2 u_uv_max;
out vec2 v_uv;
void main() {
    vec2 p = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    v_uv = vec2(p.x, 1.0 - p.y) * u_uv_max;
}
)";

inline constexpr const char *kPresentFragment = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
out vec4 o_color;
void main() { o_color = vec4(texture(u_tex, v_uv).rgb, 1.0); }
)";

// The dialog overlay: premultiplied colour, faded in by u_alpha.
inline constexpr const char *kOverlayFragment = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_alpha;
out vec4 o_color;
void main() { o_color = texture(u_tex, v_uv) * u_alpha; }
)";

// The blurred background of the in-game menu: a picture drawn into a small target and blurred there. The vertex shader
// does not flip (the targets are read back the way they were written) and maps the quad onto a part of the texture.
inline constexpr const char *kBlurVertex = R"(#version 330 core
uniform vec2 u_uv_off;
uniform vec2 u_uv_scale;
out vec2 v_uv;
void main() {
    vec2 p = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    v_uv = u_uv_off + p * u_uv_scale;
}
)";

// Five taps that stand for nine of a Gaussian (the two outer ones sample between texels), darkened by u_dim.
inline constexpr const char *kBlurFragment = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_dir;
uniform float u_dim;
out vec4 o_color;
void main() {
    vec3 c = texture(u_tex, v_uv).rgb * 0.2270270270;
    c += texture(u_tex, v_uv + u_dir * 1.3846153846).rgb * 0.3162162162;
    c += texture(u_tex, v_uv - u_dir * 1.3846153846).rgb * 0.3162162162;
    c += texture(u_tex, v_uv + u_dir * 3.2307692308).rgb * 0.0702702703;
    c += texture(u_tex, v_uv - u_dir * 3.2307692308).rgb * 0.0702702703;
    o_color = vec4(c * u_dim, 1.0);
}
)";

} // namespace mhf::psp::gl_shaders
