#pragma once

// The shaders of pica_gl.cpp. The fragment shader follows pica_raster.cpp, pica_lighting.cpp and pica_proctex.cpp line by
// line, so that the software picture stays a reference for this one. The block's layout is FragmentBlock's.
//
// They are written for desktop OpenGL 3.3; stage() makes them OpenGL ES 3.0's (Android), where MHF_ES is set. There the
// depth goes through the position instead of being written pixel by pixel, which would turn off a phone's early depth
// test and its hidden surface removal, the texture units' bias is added in the shader, and a shadow map's border is
// worked out here for the devices whose samplers have none.

#include <string>
#include <string_view>

namespace mhf::ctr::gl_shaders {

inline std::string stage_es(std::string_view source) {
    constexpr std::string_view kDesktop = "#version 330 core";
    if (source.substr(0, kDesktop.size()) != kDesktop) return std::string(source);
    std::string es = "#version 300 es\n"
                     "#define MHF_ES 1\n"
                     "precision highp float;\n"
                     "precision highp int;\n"
                     "precision highp sampler2D;\n"
                     "precision highp sampler2DShadow;";
    es.append(source.substr(kDesktop.size()));
    return es;
}

inline std::string stage(std::string_view source) {
#if defined(MHF_GLES)
    return stage_es(source);
#else
    return std::string(source);
#endif
}

inline constexpr const char* kVertex = R"(#version 330 core
layout(location = 0) in vec4 a_clip;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec4 a_uv01;
layout(location = 3) in vec3 a_uv2q;
layout(location = 4) in vec4 a_quaternion;
layout(location = 5) in vec3 a_view;
#ifdef MHF_ES
uniform vec4 u_flip; // the flip, and the title's depth scale and offset
invariant gl_Position;
#else
uniform float u_flip;
noperspective out float v_z;
#endif
out vec4 v_color;
out vec4 v_uv01;
out vec3 v_uv2q;
out vec4 v_quaternion;
out vec3 v_view;
void main() {
    v_color = a_color;
    v_uv01 = a_uv01;
    v_uv2q = a_uv2q;
    v_quaternion = a_quaternion;
    v_view = a_view;
    // The PICA's depth range runs from -w to 0.
#ifdef MHF_ES
    gl_Position = vec4(a_clip.x, a_clip.y * u_flip.x, (a_clip.z * u_flip.y + a_clip.w * u_flip.z) * 2.0 - a_clip.w, a_clip.w);
#else
    v_z = a_clip.z / a_clip.w;
    gl_Position = vec4(a_clip.x, a_clip.y * u_flip, a_clip.z * 2.0 + a_clip.w, a_clip.w);
#endif
}
)";

inline constexpr const char* kFragment = R"(#version 330 core
in vec4 v_color;
in vec4 v_uv01;
in vec3 v_uv2q;
in vec4 v_quaternion;
in vec3 v_view;
#ifndef MHF_ES
noperspective in float v_z;
#endif
out vec4 o_color;

uniform sampler2D u_texture0;
uniform sampler2D u_texture1;
uniform sampler2D u_texture2;
uniform sampler2D u_tables;  // rows of (value, step), each table's contents once
uniform sampler2D u_proctex; // the procedural colors, and their steps in the row above
uniform sampler2D u_zbuffer; // the depth buffer, for a draw that adds up gas
uniform sampler2DShadow u_shadow; // unit 0's shadow map, compared with the light's distance as it is read

struct Light {
    vec4 specular0, specular1, diffuse, ambient, position, direction, spot, distance;
    ivec4 flags; // directional, two sided, geometric factors, distance | spotlight << 1 | shadowed << 2
    ivec4 number;
};

layout(std140) uniform Fragment {
    ivec4 stage_sources[6];  // color sources, alpha sources, color operands, alpha operands: nibbles
    ivec4 stage_ops[6];      // color op, alpha op, passthrough
    vec4 stage_constant[6];
    vec4 stage_scale[6];
    ivec4 update_color;
    ivec4 update_alpha;
    vec4 buffer_color;
    ivec4 test;              // alpha test on, its function, its reference, lit
    ivec4 modes;             // fog, fog flip, gas (Pica::Gas: 1 not drawn, 2 adds density, 3 writes the mask), procedural coordinate set or -1
    ivec4 texturing;         // units on (| 8: drawn over a shadow map), unit 2 on set 1, unit 0's type (1 projected, 2 shadow map, 6 orthographic one), w buffer
    vec4 fog_color;
    vec4 depth;              // scale, offset
    ivec4 light_config;      // configuration, lights, bump mode, bump unit
    ivec4 light_config2;     // rebuild the bump's z, shadow bits, shadow unit, fresnel and clamp bits
    vec4 global_ambient;
    vec4 lookups[7];         // on, input, absolute, scale: distribution 0, 1, fresnel, red, green, blue, spotlight
    Light lights[8];
    ivec4 proc_config;       // config, lut, offset, the colors' row
    vec4 proc_noise;         // frequency u, v, phase u, v
    vec4 proc_amplitude;     // amplitude u, v
    ivec4 table_rows[7];     // where each table is: 0-23 lighting, 24 fog, 25-27 procedural noise, color and alpha maps
    vec4 shadow_map;         // a shadow map's lookup: bias, a map is there, the border's depth and intensity
    vec4 lod_bias;           // the three units', which only OpenGL ES's samplers do not add themselves
    vec4 gas;                // the scale to the table, the distance's slope and its function, 1 when the mask goes by the distance
    ivec4 gas_depth;         // the depth test a draw that adds up gas makes itself: on, its function
};
#ifdef MHF_ES
#define UNIT(sampler, uv, unit) texture(sampler, uv, lod_bias[unit])
#else
#define UNIT(sampler, uv, unit) texture(sampler, uv)
#endif

// A variant made for one configuration (pica_gl.cpp) puts the block's settings here as constants, under the same names,
// so that the compiler drops every branch the configuration does not take.
//VARIANT
#ifndef ALPHA_REFERENCE
#define ALPHA_REFERENCE test.z
#endif
#ifdef VARIANT
#define light_flags(i) k_light_flags[i]
#define light_number(i) k_light_number[i]
#else
#define light_flags(i) lights[i].flags
#define light_number(i) lights[i].number
#endif

float table(int row, int entry, float delta) {
    vec2 e = texelFetch(u_tables, ivec2(entry, table_rows[row >> 2][row & 3]), 0).xy;
    return e.x + e.y * delta;
}

// Procedural texture.
const int kRandomRows[16] = int[16](0, 4, 10, 8, 4, 9, 7, 12, 5, 15, 13, 14, 11, 15, 2, 11);
const int kRandomMix[16] = int[16](10, 2, 15, 8, 0, 7, 4, 5, 5, 13, 2, 6, 13, 9, 3, 14);

int random_one(int v) { return (((v % 9 + 2) * 3) & 15) ^ kRandomRows[(v / 9) & 15]; }

float random_at(int x, int y) {
    int u = random_one(x);
    int v = random_one(y);
    if ((u & 3) == 1) v += 4;
    v ^= (u & 1) * 6;
    v += 10 + u;
    v &= 15;
    v ^= kRandomMix[u];
    return -1.0 + float(v) * 2.0 / 15.0;
}

float proc_shift(float other, int mode, int clamp_mode) {
    float amount = clamp_mode == 3 ? 1.0 : 0.5;
    int value = int(other);
    if (mode == 1) return amount * float((value / 2) % 2);
    if (mode == 2) return amount * float(((value + 1) / 2) % 2);
    return 0.0;
}

float proc_clamp(float c, int mode) {
    if (mode == 0) return c > 1.0 ? 0.0 : c;
    if (mode == 1) return min(c, 1.0);
    if (mode == 2) return c - floor(c);
    if (mode == 3) {
        int whole = int(c);
        float part = c - float(whole);
        return whole % 2 == 0 ? part : 1.0 - part;
    }
    if (mode == 4) return c <= 0.5 ? 0.0 : 1.0;
    return clamp(c, 0.0, 1.0);
}

float proc_combine(float u, float v, int function) {
    float len = sqrt(u * u + v * v);
    if (function == 0) return u;
    if (function == 1) return u * u;
    if (function == 2) return v;
    if (function == 3) return v * v;
    if (function == 4) return (u + v) * 0.5;
    if (function == 5) return (u * u + v * v) * 0.5;
    if (function == 6) return min(len, 1.0);
    if (function == 7) return min(u, v);
    if (function == 8) return max(u, v);
    if (function == 9) return min(((u + v) * 0.5 + len) * 0.5, 1.0);
    return 0.0;
}

float proc_lookup(int row, float coordinate) {
    float at = coordinate * 128.0;
    int entry = clamp(int(max(at, 0.0)), 0, 127);
    return table(row, entry, at - float(entry));
}

vec4 procedural(float u, float v) {
    int config = proc_config.x;
    int clamp_u = config & 7;
    int clamp_v = (config >> 3) & 7;
    u = abs(u);
    v = abs(v);
    float shift_u = proc_shift(v, (config >> 16) & 3, clamp_u);
    float shift_v = proc_shift(u, (config >> 18) & 3, clamp_v);
    if ((config & (1 << 15)) != 0) {
        float x = 9.0 * proc_noise.x * abs(u + proc_noise.z);
        float y = 9.0 * proc_noise.y * abs(v + proc_noise.w);
        int xi = int(x);
        int yi = int(y);
        float xf = x - float(xi);
        float yf = y - float(yi);
        float g0 = random_at(xi, yi) * (xf + yf);
        float g1 = random_at(xi + 1, yi) * (xf + yf - 1.0);
        float g2 = random_at(xi, yi + 1) * (xf + yf - 1.0);
        float g3 = random_at(xi + 1, yi + 1) * (xf + yf - 2.0);
        float s = proc_lookup(25, xf);
        float t = proc_lookup(25, yf);
        float bottom = g0 * (1.0 - s) + g1 * s;
        float top = g2 * (1.0 - s) + g3 * s;
        float noise = bottom * (1.0 - t) + top * t;
        u = abs(u + noise * proc_amplitude.x);
        v = abs(v + noise * proc_amplitude.y);
    }
    u = proc_clamp(u + shift_u, clamp_u);
    v = proc_clamp(v + shift_v, clamp_v);

    float coordinate = proc_lookup(26, proc_combine(u, v, (config >> 6) & 15));
    float width = float((proc_config.y >> 11) & 255);
    float at = float(proc_config.z & 255) + coordinate * max(width - 1.0, 0.0);
    vec4 color;
    int filter_mode = proc_config.y & 7;
    if (filter_mode == 1 || filter_mode == 3 || filter_mode == 5) {
        int entry = clamp(int(max(at, 0.0)), 0, 255);
        color = texelFetch(u_proctex, ivec2(entry, proc_config.w), 0) + (at - float(entry)) * texelFetch(u_proctex, ivec2(entry, proc_config.w + 1), 0);
    } else {
        color = texelFetch(u_proctex, ivec2(clamp(int(round(max(at, 0.0))), 0, 255), proc_config.w), 0);
    }
    color = clamp(color / 255.0, 0.0, 1.0);
    if ((config & (1 << 14)) != 0) {
        color.a = clamp(proc_lookup(27, proc_combine(u, v, (config >> 10) & 15)), 0.0, 1.0);
    }
    return color;
}

)" R"(// Fragment lighting.
vec3 rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + v * q.w); }

vec3 g_normal, g_tangent, g_view, g_light, g_half;

float light_value(int lookup, int row, int number) {
    vec4 l = lookups[lookup];
    int input_kind = int(l.y);
    float result = 0.0;
    if (input_kind == 0) result = dot(g_normal, g_half);
    else if (input_kind == 1) result = dot(g_view, g_half);
    else if (input_kind == 2) result = dot(g_normal, g_view);
    else if (input_kind == 3) result = dot(g_light, g_normal);
    else if (input_kind == 4) result = dot(g_light, lights[number].spot.xyz);
    else if (input_kind == 5 && light_config.x == 8) {
        float along = dot(g_normal, g_half);
        result = dot(g_half - g_normal * along, g_tangent);
    }
    if (l.z != 0.0) {
        result = light_flags(number).y != 0 ? abs(result) : max(result, 0.0);
        float entry = clamp(floor(result * 256.0), 0.0, 255.0);
        return l.w * table(row, int(entry), result * 256.0 - entry);
    }
    float entry = clamp(floor(result * 128.0), -128.0, 127.0);
    return l.w * table(row, int(entry) & 255, result * 128.0 - entry);
}

// One light. Called once per slot with the slot written out, rather than from a loop: the compiler then knows every
// index, where a loop it may not unroll would leave them to be looked up for each pixel.
void light_slot(int slot, bool shadow, int shadow_bits, vec4 shadow_texel, int fresnel_bits, inout vec4 diffuse_sum, inout vec4 specular_sum) {
    if (slot >= light_config.y) return;
    g_light = light_flags(slot).x != 0 ? lights[slot].direction.xyz : normalize(lights[slot].position.xyz + v_view);
    vec3 half_vector = g_view + g_light;
    g_half = normalize(half_vector);
    int bits = light_flags(slot).w;
    int number = light_number(slot).x;
    float distance_factor = 1.0;
    if ((bits & 1) != 0) {
        vec3 offset = -v_view - lights[slot].position.xyz;
        float place = clamp(lights[slot].distance.y * length(offset) + lights[slot].distance.x, 0.0, 1.0);
        float entry = clamp(floor(place * 256.0), 0.0, 255.0);
        distance_factor = table(16 + number, int(entry), place * 256.0 - entry);
    }
    float spot = (bits & 2) != 0 ? light_value(6, 8 + number, slot) : 1.0;
    float d0 = lookups[0].x != 0.0 ? light_value(0, 0, slot) : 1.0;
    float d1 = lookups[1].x != 0.0 ? light_value(1, 1, slot) : 1.0;
    float red = lookups[3].x != 0.0 ? light_value(3, 6, slot) : 1.0;
    vec3 reflection = vec3(red, lookups[4].x != 0.0 ? light_value(4, 5, slot) : red, lookups[5].x != 0.0 ? light_value(5, 4, slot) : red);
    vec3 specular0 = lights[slot].specular0.rgb * d0;
    vec3 specular1 = d1 * reflection * lights[slot].specular1.rgb;
    if (slot == light_config.y - 1 && lookups[2].x != 0.0) {
        float f = light_value(2, 3, slot);
        if ((fresnel_bits & 1) != 0) diffuse_sum.a = f;
        if ((fresnel_bits & 2) != 0) specular_sum.a = f;
    }
    float facing = dot(g_light, g_normal);
    facing = light_flags(slot).y != 0 ? abs(facing) : max(facing, 0.0);
    float highlights = (fresnel_bits & 4) != 0 && facing == 0.0 ? 0.0 : 1.0;
    int geometric = light_flags(slot).z;
    if (geometric != 0) {
        float squared = dot(half_vector, half_vector);
        float factor = squared == 0.0 ? 0.0 : min(facing / squared, 1.0);
        if ((geometric & 1) != 0) specular0 *= factor;
        if ((geometric & 2) != 0) specular1 *= factor;
    }
    bool dark_primary = shadow && (shadow_bits & 4) != 0 && (bits & 4) != 0;
    bool dark_secondary = shadow && (shadow_bits & 8) != 0 && (bits & 4) != 0;
    vec3 d = (lights[slot].diffuse.rgb * facing + lights[slot].ambient.rgb) * distance_factor * spot;
    vec3 s = (specular0 + specular1) * highlights * distance_factor * spot;
    diffuse_sum.rgb += d * (dark_primary ? shadow_texel.rgb : vec3(1.0));
    specular_sum.rgb += s * (dark_secondary ? shadow_texel.rgb : vec3(1.0));
}

void shade(vec4 samples[4], out vec4 diffuse_out, out vec4 specular_out) {
    float len = length(v_quaternion);
    vec4 q = len > 0.0 ? v_quaternion / len : vec4(0.0, 0.0, 0.0, 1.0);
    int shadow_bits = light_config2.y;
    bool shadow = (shadow_bits & 1) != 0;
    vec4 shadow_texel = vec4(1.0);
    if (shadow) {
        shadow_texel = samples[light_config2.z];
        if ((shadow_bits & 2) != 0) shadow_texel = 1.0 - shadow_texel;
    }
    vec3 surface_normal = vec3(0.0, 0.0, 1.0);
    vec3 surface_tangent = vec3(1.0, 0.0, 0.0);
    if (light_config.z == 1) {
        surface_normal = samples[light_config.w].rgb * 2.0 - 1.0;
        if (light_config2.x != 0) surface_normal.z = sqrt(max(1.0 - dot(surface_normal.xy, surface_normal.xy), 0.0));
    } else if (light_config.z == 2) {
        surface_tangent = samples[light_config.w].rgb * 2.0 - 1.0;
    }
    g_normal = rotate(q, surface_normal);
    g_tangent = light_config.x == 8 ? rotate(q, surface_tangent) : surface_tangent;
    g_view = normalize(v_view);

    vec4 diffuse_sum = vec4(0.0, 0.0, 0.0, 1.0);
    vec4 specular_sum = vec4(0.0, 0.0, 0.0, 1.0);
    int fresnel_bits = light_config2.w;
    light_slot(0, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(1, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(2, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(3, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(4, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(5, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(6, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    light_slot(7, shadow, shadow_bits, shadow_texel, fresnel_bits, diffuse_sum, specular_sum);
    if (shadow && (shadow_bits & 16) != 0) {
        if ((fresnel_bits & 1) != 0) diffuse_sum.a *= shadow_texel.a;
        if ((fresnel_bits & 2) != 0) specular_sum.a *= shadow_texel.a;
    }
    diffuse_sum.rgb += global_ambient.rgb;
    diffuse_out = floor(clamp(diffuse_sum, 0.0, 1.0) * 255.0) / 255.0;
    specular_out = floor(clamp(specular_sum, 0.0, 1.0) * 255.0) / 255.0;
}

)" R"(// The combiners.
vec3 color_operand(vec4 s, int operand) {
    if (operand == 1) return 1.0 - s.rgb;
    if (operand == 2) return s.aaa;
    if (operand == 3) return 1.0 - s.aaa;
    if (operand == 4) return s.rrr;
    if (operand == 5) return 1.0 - s.rrr;
    if (operand == 8) return s.ggg;
    if (operand == 9) return 1.0 - s.ggg;
    if (operand == 12) return s.bbb;
    if (operand == 13) return 1.0 - s.bbb;
    return s.rgb;
}

float alpha_operand(vec4 s, int operand) {
    if (operand == 1) return 1.0 - s.a;
    if (operand == 2) return s.r;
    if (operand == 3) return 1.0 - s.r;
    if (operand == 4) return s.g;
    if (operand == 5) return 1.0 - s.g;
    if (operand == 6) return s.b;
    if (operand == 7) return 1.0 - s.b;
    return s.a;
}

vec3 combine3(int op, vec3 a, vec3 b, vec3 c) {
    if (op == 1) return a * b;
    if (op == 2) return min(a + b, 1.0);
    if (op == 3) return clamp(a + b - 0.5, 0.0, 1.0);
    if (op == 4) return a * c + b * (1.0 - c);
    if (op == 5) return max(a - b, 0.0);
    if (op == 8) return min(a * b + c, 1.0);
    if (op == 9) return min(a + b, 1.0) * c;
    return a;
}

float combine1(int op, float a, float b, float c) {
    if (op == 1) return a * b;
    if (op == 2) return min(a + b, 1.0);
    if (op == 3) return clamp(a + b - 0.5, 0.0, 1.0);
    if (op == 4) return a * c + b * (1.0 - c);
    if (op == 5) return max(a - b, 0.0);
    if (op == 8) return min(a * b + c, 1.0);
    if (op == 9) return min(a + b, 1.0) * c;
    return a;
}

bool compare(int function, int value, int reference) {
    if (function == 0) return false;
    if (function == 1) return true;
    if (function == 2) return value == reference;
    if (function == 3) return value != reference;
    if (function == 4) return value < reference;
    if (function == 5) return value <= reference;
    if (function == 6) return value > reference;
    return value >= reference;
}

vec4 g_primary, g_diffuse, g_specular, g_previous, g_buffer, g_constant;
vec4 g_samples[4];

vec4 pick(int source) {
    if (source == 0) return g_primary;
    if (source == 1) return g_diffuse;
    if (source == 2) return g_specular;
    if (source >= 3 && source <= 6) return g_samples[source - 3];
    if (source == 13) return g_buffer;
    if (source == 14) return g_constant;
    return g_previous;
}

// One combiner stage, called once per stage with its index written out (see light_slot).
void tev_stage(int index, inout vec4 next_buffer) {
    if (stage_ops[index].z == 0) {
        g_constant = stage_constant[index];
        ivec4 s = stage_sources[index];
        int color_op = stage_ops[index].x;
        int alpha_op = stage_ops[index].y;
        vec3 rgb0 = color_operand(pick(s.x & 15), s.z & 15);
        vec3 rgb1 = color_operand(pick((s.x >> 4) & 15), (s.z >> 4) & 15);
        vec3 rgb2 = color_operand(pick((s.x >> 8) & 15), (s.z >> 8) & 15);
        float alpha0 = alpha_operand(pick(s.y & 15), s.w & 7);
        float alpha1 = alpha_operand(pick((s.y >> 4) & 15), (s.w >> 4) & 7);
        float alpha2 = alpha_operand(pick((s.y >> 8) & 15), (s.w >> 8) & 7);
        vec4 result;
        if (color_op == 6 || color_op == 7) {
            float d = clamp(dot(rgb0 * 2.0 - 1.0, rgb1 * 2.0 - 1.0), 0.0, 1.0);
            result.rgb = vec3(d);
        } else {
            result.rgb = combine3(color_op, rgb0, rgb1, rgb2);
        }
        result.a = color_op == 7 ? result.r : combine1(alpha_op, alpha0, alpha1, alpha2);
        g_previous.rgb = clamp(result.rgb * stage_scale[index].x, 0.0, 1.0);
        g_previous.a = clamp(result.a * stage_scale[index].y, 0.0, 1.0);
    }
    g_buffer = next_buffer;
    if (index < 4) {
        if (update_color[min(index, 3)] != 0) next_buffer.rgb = g_previous.rgb; // min: the index is checked even where it cannot be 4 or 5
        if (update_alpha[min(index, 3)] != 0) next_buffer.a = g_previous.a;
    }
}

// Unit 0 as a shadow map (the Shadow2D type): the light's distance is the coordinate's w, less the bias. Each of the
// four texels around the point is 0 where something nearer to the light was drawn there and lit otherwise (outside
// the map, against its border), and the results are mixed, as the hardware does: the sampler's comparison.
vec4 shadow_lookup(vec2 uv, float w) {
    if (shadow_map.y != 1.0) return vec4(1.0); // not drawn since the title cleared it: nothing casts a shadow
    if ((texturing.z & 4) == 0) uv /= w;
    float z = max(min(abs(w), 1.0) - shadow_map.x, 0.0);
#ifdef MHF_ES
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(z < shadow_map.z ? 1.0 : 0.0);
#endif
    return vec4(texture(u_shadow, vec3(uv, z)));
}

void main() {
    if (modes.z == 1) discard; // gas with colors leaves the buffer as it was
    g_primary = clamp(v_color, 0.0, 1.0);
    vec2 uv[3] = vec2[3](v_uv01.xy, v_uv01.zw, v_uv2q.xy);

    vec2 uv0 = texturing.z == 1 ? uv[0] / v_uv2q.z : uv[0];
    vec2 uv2 = texturing.y != 0 ? uv[1] : uv[2];
    vec4 t0 = (texturing.z & 2) != 0 ? shadow_lookup(uv[0], v_uv2q.z) : UNIT(u_texture0, uv0, 0);
    vec4 t1 = UNIT(u_texture1, uv[1], 1);
    vec4 t2 = UNIT(u_texture2, uv2, 2);
    g_samples[0] = (texturing.x & 1) != 0 ? t0 : vec4(0.0, 0.0, 0.0, 1.0);
    g_samples[1] = (texturing.x & 2) != 0 ? t1 : vec4(0.0, 0.0, 0.0, 1.0);
    g_samples[2] = (texturing.x & 4) != 0 ? t2 : vec4(0.0, 0.0, 0.0, 1.0);
    g_samples[3] = vec4(0.0, 0.0, 0.0, 1.0);
    if (modes.w >= 0) g_samples[3] = procedural(uv[max(modes.w, 0)].x, uv[max(modes.w, 0)].y); // max: a variant without it still compiles the index

    g_diffuse = g_primary;
    g_specular = vec4(0.0, 0.0, 0.0, 1.0);
    if (test.w != 0) shade(g_samples, g_diffuse, g_specular);

    g_previous = g_primary;
    g_buffer = vec4(0.0);
    vec4 next_buffer = buffer_color;
    tev_stage(0, next_buffer);
    tev_stage(1, next_buffer);
    tev_stage(2, next_buffer);
    tev_stage(3, next_buffer);
    tev_stage(4, next_buffer);
    tev_stage(5, next_buffer);

    vec4 result = floor(g_previous * 255.0);
    if (test.x != 0 && !compare(test.y, int(result.a), ALPHA_REFERENCE)) discard;

    float w = 1.0 / gl_FragCoord.w;
#ifdef MHF_ES
    // The position already has the title's scale and offset, but for a depth by w: there it is the PICA's own, plus one.
    float fragment_depth = gl_FragCoord.z;
    if (texturing.w != 0) fragment_depth = ((fragment_depth - 1.0) * depth.x + depth.y) * w;
    fragment_depth = clamp(fragment_depth, 0.0, 1.0);
#if !defined(VARIANT) || defined(WRITES_DEPTH)
    gl_FragDepth = fragment_depth;
#endif
#else
    float fragment_depth = v_z * depth.x + depth.y;
    if (texturing.w != 0) fragment_depth *= w;
    fragment_depth = clamp(fragment_depth, 0.0, 1.0);
    gl_FragDepth = fragment_depth;
#endif

    if (modes.x != 0) {
        float place = (modes.y != 0 ? 1.0 - fragment_depth : fragment_depth) * 128.0;
        float entry = clamp(floor(place), 0.0, 127.0);
        float factor = clamp(table(24, int(entry), place - entry), 0.0, 1.0);
        result.rgb = floor(factor * result.rgb + (1.0 - factor) * fog_color.rgb);
    }
    // Gas (Pica::Gas). The density goes in the red, and times its distance to what is drawn in 24 bits of the others:
    // one layer of it, which is all the titles make, as bytes that carry over cannot be added up by blending.
    if (modes.z == 2) {
        float drawn = texelFetch(u_zbuffer, ivec2(gl_FragCoord.xy), 0).r;
        if (gas_depth.x != 0 && !compare(gas_depth.y, int(fragment_depth * 16777215.0), int(drawn * 16777215.0))) discard;
        float behind = drawn - fragment_depth;
        bool counts = gas.z == 1.0 || (gas.z == 2.0 && behind < 0.0) || (gas.z == 3.0 && behind > 0.0);
        int total = counts ? int(min(abs(behind) * gas.y, 1.0) * (result.r / 255.0) * 16777215.0) : 0;
        result.gba = vec3(float(total >> 16), float((total >> 8) & 255), float(total & 255));
    }
    if (modes.z == 3) {
        ivec2 size = textureSize(u_texture0, 0);
        vec4 sum = texelFetch(u_texture0, clamp(ivec2(uv0 * vec2(size)), ivec2(0), size - 1), 0);
        float density = gas.w != 0.0 ? dot(sum.gba, vec3(65536.0, 256.0, 1.0)) * (255.0 / 16777215.0) : sum.r;
        float place = density * gas.x * 128.0;
        float entry = clamp(floor(place), 0.0, 127.0);
        result.a = floor(clamp(table(24, int(entry), min(place - entry, 1.0)), 0.0, 1.0) * 255.0);
    }
    o_color = result / 255.0;
    // Drawn over a shadow map: the depth it holds is the color's red, green and blue, as the hardware reads it. Only
    // in the variants made for such draws (and the shader for all).
#if !defined(VARIANT) || defined(WRITES_SHADOW_DEPTH)
    if ((texturing.x & 8) != 0) gl_FragDepth = (result.r * 65536.0 + result.g * 256.0 + result.b) / 16777215.0;
#endif
}
)";

inline constexpr const char* kPresentVertex = R"(#version 330 core
out vec2 v_uv;
uniform vec4 u_rect;   // where, in the window, from -1 to 1
uniform int u_turned;  // a framebuffer: a screen turned a quarter, its rows the screen's columns
uniform vec4 u_source; // the part of the screen shown, in fractions of it from its top left: x0, y0, x1, y1
void main() {
    vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)); // from the bottom left
    vec2 s = vec2(mix(u_source.x, u_source.z, corner.x), mix(u_source.w, u_source.y, corner.y)); // on the screen, from its top left
    v_uv = u_turned != 0 ? vec2(1.0 - s.y, s.x) : s;
    gl_Position = vec4(mix(u_rect.xy, u_rect.zw, corner), 0.0, 1.0);
}
)";

inline constexpr const char* kPresentFragment = R"(#version 330 core
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_picture;
void main() { o_color = vec4(texture(u_picture, v_uv).rgb, 1.0); }
)";

// An image over the screens (the in-game menu), premultiplied, blended as it is.
inline constexpr const char* kOverlayFragment = R"(#version 330 core
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_picture;
void main() { o_color = texture(u_picture, v_uv); }
)";

} // namespace mhf::ctr::gl_shaders
