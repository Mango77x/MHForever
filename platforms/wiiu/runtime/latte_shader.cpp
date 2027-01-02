// The chip's shaders (AMD's R700 instruction set, which AMD documents) written as GLSL.
//
// Registers are kept as their bits (uvec4), so whole numbers and floats share them as on the chip. A pixel or vertex that
// a branch leaves out goes on with `on` false, like the chip's own mask.
#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cstdio>
#include <iterator>
#include <set>

#include "latte.hpp"

namespace mhf::wiiu {
namespace {
// OpenGL ES (Android): the constants are uniform blocks and the vertices attributes, since many phones give a vertex shader
// no storage buffers; and what glClipControl does is done to the position here.
#if defined(MHF_GLES)
constexpr bool kES = true;
constexpr const char* kVersion = R"(#version 320 es
precision highp float; precision highp int;
precision highp sampler2D; precision highp sampler3D; precision highp samplerCube; precision highp sampler2DArray;
precision highp sampler2DShadow; precision highp samplerCubeShadow; precision highp sampler2DArrayShadow;
)";
#else
constexpr bool kES = false;
constexpr const char* kVersion = "#version 450 core\n";
#endif
constexpr const char* kPrelude = R"(#define F(v) uintBitsToFloat(v)
#define U(v) floatBitsToUint(v)
#define I(v) int(v)
int AR = 0;
bool on = true;
float mul0(float a, float b) { precise float r = a == 0.0 || b == 0.0 ? 0.0 : a * b; return r; }
uint rcp(float v) { return U(v == 0.0 ? (floatBitsToUint(v) >> 31 != 0u ? -3.4028235e38 : 3.4028235e38) : 1.0 / v); }
uint bits(bool v) { return v ? 0xffffffffu : 0u; }
uint one(bool v) { return v ? 0x3f800000u : 0u; }
)";

// The console's space has its first row at the top, and a depth from 0 or from -1.
constexpr const char* kToClip = "gl_Position = vec4(gl_Position.x, -gl_Position.y, gl_Position.z * clipDepth.x + gl_Position.w * clipDepth.y, gl_Position.w);\n";

enum class Stage { Vertex, Pixel, ToGeometry, Geometry, Copy };

struct Translator {
    const ShaderInput& in;
    const Stage stage;
    const bool pixel;
    ShaderText out;
    std::string body;
    int depth = 0, loops = 0, temporaries = 0;
    std::vector<int> open_loops;
    int deepest = 0;
    std::set<int> parameters;
    uint32_t cache_bank[2]{}, cache_address[2]{}, cache_mode[2]{};
    uint32_t literals[4]{};

    Translator(const ShaderInput& input, Stage which) : in(input), stage(which), pixel(which == Stage::Pixel), code(which == Stage::Copy ? input.copy : input.code), words(which == Stage::Copy ? input.copy_words : input.words) {}
    const uint32_t* code;
    const size_t words;
    int emits = 0;

    void add(const char* format, ...) {
        char line[1024];
        va_list arguments;
        va_start(arguments, format);
        std::vsnprintf(line, sizeof line, format, arguments);
        va_end(arguments);
        body += line, body += '\n';
    }
    void problem(const char* what, uint32_t value) {
        if (!out.problem.empty()) return;
        char line[96];
        std::snprintf(line, sizeof line, "%s %u", what, value);
        out.problem = line;
    }
    uint32_t word(size_t i) { return i < words ? code[i] : (problem("read past the end", static_cast<uint32_t>(i)), 0); }

    // The bits of an operand, as a uint expression.
    std::string source(uint32_t select, bool relative, uint32_t channel) {
        const char c = "xyzw"[channel];
        char s[96];
        if (select < 128) std::snprintf(s, sizeof s, relative ? "R[%u+AR].%c" : "R[%u].%c", select, c);
        else if (select < 192) {
            const int k = select >= 160;
            const uint32_t at = cache_address[k] * 16 + (select & 31);
            use_block(cache_bank[k], at, relative);
            std::snprintf(s, sizeof s, relative ? "B%u.v[%u+AR].%c" : "B%u.v[%u].%c", cache_bank[k], at, c);
        } else if (select == 248) return "0u";
        else if (select == 249) return "0x3f800000u";
        else if (select == 250) return "1u";
        else if (select == 251) return "0xffffffffu";
        else if (select == 252) return "0x3f000000u";
        else if (select == 253) std::snprintf(s, sizeof s, "0x%xu", literals[channel]);
        else if (select == 254) std::snprintf(s, sizeof s, "PV.%c", c);
        else if (select == 255) return "PS";
        else return problem("a constant of the register file", select), "0u";
        return s;
    }

    // Which vectors of a block are read: up to the highest of them, or, reached through a register, any.
    void use_block(uint32_t bank, uint32_t at, bool any) {
        out.blocks |= 1u << bank;
        if (any) out.looked_up |= 1u << bank;
        block_vectors[bank] = any ? kAll : std::max(block_vectors[bank], at + 1);
    }
    static constexpr uint32_t kAll = ~0u;
    uint32_t block_vectors[16]{};

    void loop_mask(std::string& condition) {
        for (const int k : open_loops) condition += " && !left" + std::to_string(k) + " && !skip" + std::to_string(k);
    }
    void push() { add("mask%d = on;", depth), deepest = std::max(deepest, ++depth); }
    void pop(int count) {
        if (count <= 0) return;
        depth = std::max(depth - count, 0);
        std::string c = "mask" + std::to_string(depth);
        loop_mask(c);
        add("on = %s;", c.c_str());
    }

    void alu_clause(uint32_t w0, uint32_t w1) {
        const uint32_t kind = w1 >> 26 & 15;
        cache_bank[0] = w0 >> 22 & 15, cache_bank[1] = w0 >> 26 & 15;
        cache_mode[0] = w0 >> 30, cache_mode[1] = w1 & 3;
        cache_address[0] = w1 >> 2 & 255, cache_address[1] = w1 >> 10 & 255;
        if (kind == 9) push();
        if (kind == 13 || kind == 14) add("was = on;");
        add("if (on) {");
        size_t at = (w0 & 0x3fffff) * 2;
        const size_t end = at + ((w1 >> 18 & 127) + 1) * 2;
        while (at < end) at = alu_group(at);
        add("}");
        if (kind == 14 && !open_loops.empty()) add("if (was && !on) left%d = true;", open_loops.back());
        if (kind == 13 && !open_loops.empty()) add("if (was && !on) skip%d = true;", open_loops.back());
        if (kind == 10) pop(1);
        if (kind == 11) pop(2);
        if (kind == 15) other_side();
    }
    void other_side() {
        std::string c = "mask" + std::to_string(std::max(depth - 1, 0)) + " && !on";
        loop_mask(c);
        add("on = %s;", c.c_str());
    }

    size_t alu_group(size_t at) {
        struct Slot {
            uint32_t w0, w1;
            bool scalar;
        };
        std::vector<Slot> slots;
        uint32_t most = 0;
        bool literal = false;
        uint32_t taken = 0;
        for (;;) {
            const uint32_t w0 = word(at), w1 = word(at + 1);
            at += 2;
            const uint32_t channel = w1 >> 29 & 3;
            const bool three = w1 >> 15 & 7;
            const uint32_t op = three ? w1 >> 13 & 31 : w1 >> 7 & 0x7ff;
            const bool only_scalar = three ? op >= 12 && op <= 15 : op >= 96 && op < 128 && (op < 112 || op > 114);  // the shifts go in any of the five
            const bool scalar = only_scalar || (taken >> channel & 1);
            if (!scalar) taken |= 1u << channel;
            slots.push_back({w0, w1, scalar});
            const uint32_t selects[3] = {w0 & 511, w0 >> 13 & 511, three ? w1 & 511 : 0};
            const uint32_t channels[3] = {w0 >> 10 & 3, w0 >> 23 & 3, w1 >> 10 & 3};
            for (int i = 0; i < 3; ++i)
                if (selects[i] == 253) literal = true, most = std::max(most, channels[i]);
            if (w0 >> 31 || slots.size() >= 5 || !out.problem.empty()) break;
        }
        if (literal) {
            for (uint32_t i = 0; i < 4; ++i) literals[i] = i <= (most | 1) ? word(at + i) : 0;
            at += most > 1 ? 4 : 2;
        }
        std::string after;
        const int base = temporaries;
        add("{");
        for (size_t n = 0; n < slots.size(); ++n) one_operation(slots[n].w0, slots[n].w1, slots[n].scalar, base + static_cast<int>(n), after);
        body += after;
        add("}");
        return at;
    }

    void one_operation(uint32_t w0, uint32_t w1, bool scalar, int t, std::string& after) {
        const bool three = w1 >> 15 & 7;
        const uint32_t channel = w1 >> 29 & 3, target = w1 >> 21 & 127;
        std::string a = source(w0 & 511, w0 >> 9 & 1, w0 >> 10 & 3), b = source(w0 >> 13 & 511, w0 >> 22 & 1, w0 >> 23 & 3), third;
        std::string fa = "F(" + a + ")", fb = "F(" + b + ")", fc;
        if (three) third = source(w1 & 511, w1 >> 9 & 1, w1 >> 10 & 3), fc = "F(" + third + ")";
        else {
            if (w1 & 1) fa = "abs(" + fa + ")";
            if (w1 & 2) fb = "abs(" + fb + ")";
        }
        const auto negate = [](std::string& f, std::string& raw) { f = "(-" + f + ")", raw = "U(" + f + ")"; };
        if (w0 >> 12 & 1) negate(fa, a);
        else if (!three && w1 & 1) a = "U(" + fa + ")";
        if (w0 >> 25 & 1) negate(fb, b);
        else if (!three && w1 & 2) b = "U(" + fb + ")";
        if (three && w1 >> 12 & 1) negate(fc, third);
        const std::string ia = "int(" + a + ")", ib = "int(" + b + ")";
        std::string value;  // a float, or with `raw` its bits
        bool raw = false, writes = true;
        const auto bits_of = [&](const std::string& v) { value = v, raw = true; };
        const auto predicate = [&](const std::string& test, bool pushes) {
            (void)pushes;
            after += "PR = " + test + ";\n";
            if (w1 >> 2 & 1) after += "on = PR;\n";
            bits_of("one(" + test + ")");
        };
        const auto kill = [&](const std::string& test) {
            after += "if (" + test + ") " + (pixel ? "discard;\n" : "{}\n");
            bits_of("one(" + test + ")");
        };
        if (three) {
            const uint32_t op = w1 >> 13 & 31;
            static const char* scales[] = {"", " * 2.0", " * 4.0", " * 0.5"};
            if (op >= 12 && op <= 15) value = "(" + fb + " == -3.4028235e38 || isinf(" + fb + ") || isnan(" + fb + ") || " + fc + " <= 0.0 ? -3.4028235e38 : " + fa + " * " + fb + ")" + scales[op - 12];
            else if (op >= 16 && op <= 19) value = "(mul0(" + fa + ", " + fb + ") + " + fc + ")" + scales[op - 16];
            else if (op >= 20 && op <= 23) value = "(" + fa + " * " + fb + " + " + fc + ")" + scales[op - 20];
            else if (op >= 24 && op <= 26) bits_of("(" + fa + (op == 24 ? " == 0.0 ? " : op == 25 ? " > 0.0 ? " : " >= 0.0 ? ") + b + " : " + third + ")");
            else if (op >= 28 && op <= 30) bits_of("(" + ia + (op == 28 ? " == 0 ? " : op == 29 ? " > 0 ? " : " >= 0 ? ") + b + " : " + third + ")");
            else problem("operation of three", op);
        } else {
            const uint32_t op = w1 >> 7 & 0x7ff;
            writes = w1 >> 4 & 1;
            static const char* tests[] = {" == ", " > ", " >= ", " != "};
            switch (op) {
            case 0: value = fa + " + " + fb; break;
            case 1: value = "mul0(" + fa + ", " + fb + ")"; break;
            case 2: value = fa + " * " + fb; break;
            case 3: case 5: value = "max(" + fa + ", " + fb + ")"; break;
            case 4: case 6: value = "min(" + fa + ", " + fb + ")"; break;
            case 8: case 9: case 10: case 11: bits_of("one(" + fa + tests[op - 8] + fb + ")"); break;
            case 12: case 13: case 14: case 15: bits_of("bits(" + fa + tests[op - 12] + fb + ")"); break;
            case 16: value = "fract(" + fa + ")"; break;
            case 17: value = "trunc(" + fa + ")"; break;
            case 18: value = "ceil(" + fa + ")"; break;
            case 19: value = "roundEven(" + fa + ")"; break;
            case 20: value = "floor(" + fa + ")"; break;
            case 21: after += "AR = clamp(int(floor(" + fa + " + 0.5)), -256, 255);\n", bits_of(a), writes = false; break;
            case 22: after += "AR = clamp(int(floor(" + fa + ")), -256, 255);\n", bits_of(a), writes = false; break;
            case 24: after += "AR = clamp(" + ia + ", -256, 255);\n", bits_of(a), writes = false; break;
            case 25: bits_of(a); break;
            case 26: return;
            case 30: case 31: predicate(a + (op == 30 ? " > " : " >= ") + b, false); break;
            case 32: case 33: case 34: case 35: predicate("(" + fa + tests[op - 32] + fb + ")", false); break;
            case 44: case 45: case 46: case 47: kill(fa + tests[op - 44] + fb); break;
            case 48: bits_of(a + " & " + b); break;
            case 49: bits_of(a + " | " + b); break;
            case 50: bits_of(a + " ^ " + b); break;
            case 51: bits_of("~" + a); break;
            case 52: bits_of(a + " + " + b); break;
            case 53: bits_of(a + " - " + b); break;
            case 54: bits_of("uint(max(" + ia + ", " + ib + "))"); break;
            case 55: bits_of("uint(min(" + ia + ", " + ib + "))"); break;
            case 56: bits_of("max(" + a + ", " + b + ")"); break;
            case 57: bits_of("min(" + a + ", " + b + ")"); break;
            case 58: case 59: case 60: case 61: bits_of("bits(" + ia + tests[op - 58] + ib + ")"); break;
            case 62: case 63: bits_of("bits(" + a + (op == 62 ? " > " : " >= ") + b + ")"); break;
            case 66: case 67: case 68: case 69: predicate("(" + ia + tests[op - 66] + ib + ")", false); break;
            case 70: case 71: case 72: case 73: kill(ia + tests[op - 70] + ib); break;
            case 80: case 81: {  // the four channels together; every one of them gets the sum
                if (channel == 0 || dot_.empty()) dot_name_ = "d" + std::to_string(t), body += "precise float " + dot_name_ + " = 0.0;\n", dot_ = dot_name_;
                body += dot_name_ + " += " + (op == 80 ? "mul0(" + fa + ", " + fb + ")" : fa + " * " + fb) + ";\n";
                value = dot_name_, late_ = true;
                break;
            }
            case 82: {  // cube: with the operands' usual order (z z x y, y x z z), the direction is what the second gives
                if (channel == 0 || cube_.empty()) cube_ = "q" + std::to_string(t), body += "vec3 " + cube_ + ";\n";
                if (channel == 0) body += cube_ + ".y = " + fb + ";\n";
                if (channel == 1) body += cube_ + ".x = " + fb + ";\n";
                if (channel == 2) body += cube_ + ".z = " + fb + ";\n";
                cube_used = true;
                value = "cube(" + cube_ + ")." + "xyzw"[channel], late_ = true;
                break;
            }
            case 83: {
                if (channel == 0 || dot_.empty()) dot_name_ = "d" + std::to_string(t), body += "precise float " + dot_name_ + " = " + fa + ";\n", dot_ = dot_name_;
                body += dot_name_ + " = max(" + dot_name_ + ", " + fa + ");\n";
                value = dot_name_, late_ = true;
                break;
            }
            case 97: value = "exp2(" + fa + ")"; break;
            case 98: value = "max(log2(" + fa + "), -3.4028235e38)"; break;
            case 99: value = "log2(" + fa + ")"; break;
            case 100: case 101: case 102: bits_of("rcp(" + fa + ")"); break;
            case 103: case 104: case 105: value = "inversesqrt(max(" + fa + ", 1e-37))"; break;
            case 106: value = "sqrt(max(" + fa + ", 0.0))"; break;
            case 107: bits_of("uint(int(" + fa + "))"); break;
            case 108: value = "float(" + ia + ")"; break;
            case 109: value = "float(" + a + ")"; break;
            case 110: value = "sin(" + fa + " * 6.283185307)"; break;
            case 111: value = "cos(" + fa + " * 6.283185307)"; break;
            case 112: bits_of("uint(" + ia + " >> int(" + b + " & 31u))"); break;
            case 113: bits_of(a + " >> (" + b + " & 31u)"); break;
            case 114: bits_of(a + " << (" + b + " & 31u)"); break;
            case 115: case 117: bits_of(a + " * " + b); break;
            case 121: bits_of("uint(" + fa + ")"); break;
            default: problem("operation", op); return;
            }
            // A copy and a reciprocal are kept as bits, but they are floats: they are scaled too.
            if ((w1 >> 5 & 3) && (op == 25 || (op >= 100 && op <= 102))) value = "F(" + value + ")", raw = false;
            if (!raw && (w1 >> 5 & 3)) value = "(" + value + ")" + (const char*[]){"", " * 2.0", " * 4.0", " * 0.5"}[w1 >> 5 & 3];
        }
        if (w1 >> 31) value = "clamp(" + (raw ? "F(" + value + ")" : value) + ", 0.0, 1.0)", raw = false;
        const std::string name = "t" + std::to_string(t);
        const std::string assignment = "uint " + name + " = " + (raw ? value : "U(" + value + ")") + ";\n";
        // What needs all four channels is worked out once they were read.
        if (late_) after = assignment + after, late_ = false;
        else body += assignment;
        char line[96];
        if (writes) std::snprintf(line, sizeof line, w1 >> 28 & 1 ? "R[%u+AR].%c = %s;\n" : "R[%u].%c = %s;\n", target, "xyzw"[channel], name.c_str()), after += line;
        after += scalar ? "PS = " + name + ";\n" : std::string("PV.") + "xyzw"[channel] + " = " + name + ";\n";
        if (channel == 3 || scalar) dot_.clear(), cube_.clear();
    }
    std::string dot_, dot_name_, cube_;
    bool late_ = false, cube_used = false;

    static std::string swizzled(const char* from, uint32_t select, const char* zero, const char* unit) {
        return select < 4 ? std::string(from) + "." + "xyzw"[select] : select == 4 ? zero : unit;
    }

    void fetch_clause(uint32_t w0, uint32_t w1) {
        const uint32_t count = ((w1 >> 10 & 7) | (w1 >> 19 & 1) << 3) + 1;
        for (uint32_t n = 0; n < count; ++n) {
            const size_t at = ((w0 & 0x3fffff) + 2 * n) * 2;
            const uint32_t a = word(at), b = word(at + 1), c = word(at + 2), op = a & 31;
            if (op < 3) buffer_fetch(a, b, c);
            else texture_fetch(a, b, c);
        }
    }
    void store(uint32_t b, const char* from) {
        for (uint32_t i = 0; i < 4; ++i) {
            const uint32_t s = b >> (9 + 3 * i) & 7;
            if (s != 7) add("R[%u].%c = %s;", b & 127, "xyzw"[i], swizzled(from, s, "0u", "0x3f800000u").c_str());
        }
    }
    void buffer_fetch(uint32_t a, uint32_t b, uint32_t c) {
        const uint32_t id = a >> 8 & 255, format = b >> 22 & 63;
        if (id >= 144 && (stage == Stage::Geometry || stage == Stage::Copy)) {
            const uint32_t at = (c & 0xffff) / 16;
            if (stage == Stage::Copy) add("{ uvec4 v = ring[%u];", at);
            else add("if (on) { uvec4 v = handed%u[R[%u].%c];", at, a >> 16 & 127, "xyzw"[a >> 24 & 3]);
            store(b, "v");
            return add("}");
        }
        // Whole vectors, or one to three words of them (14, 30, 48); with bit 21 the block's own form, which is vectors.
        const bool whole = b >> 21 & 1 || format == 35;
        if (id < 128 || id >= 144 || (!whole && format != 13 && format != 14 && format != 29 && format != 30 && format != 47 && format != 48)) return problem("a fetch of the buffer, format", id << 8 | format);
        use_block(id - 128, 0, true);
        add("if (on) { uvec4 v = B%u.v[int(R[%u].%c) + %u];", id - 128, a >> 16 & 127, "xyzw"[a >> 24 & 3], (c & 0xffff) / 16);
        for (uint32_t k = (c & 15) / 4, i = 0; k && i < 4; ++i) add("v.%c = %s;", "xyzw"[i], i + k < 4 ? (std::string("v.") + "xyzw"[i + k]).c_str() : "0u");
        if (!whole && format < 47) add("v.z = 0u;"), format < 29 ? add("v.y = 0u;") : void();
        if (!whole) add("v.w = 0x3f800000u;");
        store(b, "v");
        add("}");
    }
    void texture_fetch(uint32_t a, uint32_t b, uint32_t c) {
        const uint32_t op = a & 31, unit = a >> 8 & 255, from = a >> 16 & 127;
        std::string at[4];
        char name[32];
        std::snprintf(name, sizeof name, "R[%u]", from);
        for (uint32_t i = 0; i < 4; ++i) at[i] = "F(" + swizzled(name, c >> (20 + 3 * i) & 7, "0u", "0x3f800000u") + ")";
        if (op == 11 || op == 12) return add("if (on) grad%c = vec3(%s, %s, %s);", op == 11 ? 'H' : 'V', at[0].c_str(), at[1].c_str(), at[2].c_str());
        if (unit >= 18) return problem("the texture unit", unit);
        const Dimension d = in.dimensions[unit];
        const bool compares = op >= 24;
        if (compares) out.shadows |= 1u << unit;
        out.textures |= 1u << unit;
        std::string place = d == Dimension::Flat ? "vec2(" + at[0] + ", " + at[1] + ")"
                            : d == Dimension::Line ? at[0]
                            : d == Dimension::Cube ? "direction(vec3(" + at[0] + ", " + at[1] + ", " + at[2] + "))"
                                                   : "vec3(" + at[0] + ", " + at[1] + ", " + at[2] + ")";
        if (d == Dimension::Cube) cube_used = true;
        char s[32];
        std::snprintf(s, sizeof s, "T%u", unit);
        const auto offset = [&](int shift) { return static_cast<int>(c >> shift & 31) - (c >> (shift + 4) & 1 ? 32 : 0); };  // half pixels
        if (d == Dimension::Flat && (c & 0x3ff) && op != 3) {
            char o[96];
            std::snprintf(o, sizeof o, " + vec2(%d, %d) * 0.5 / vec2(textureSize(%s, 0))", offset(0), offset(5), s);
            place += o;
        }
        const float bias = static_cast<float>(static_cast<int32_t>(b << 4) >> 25) / 16.0f;
        std::string value;
        if (compares) {
            std::string with = d == Dimension::Flat ? "vec3(" + place + ", " + at[3] + ")" : "vec4(" + place + ", " + at[3] + ")";
            if (op == 27 || !pixel) value = d == Dimension::Flat ? std::string("vec4(textureLod(") + s + ", " + with + ", 0.0))" : std::string("vec4(textureGrad(") + s + ", " + with + ", vec2(0.0), vec2(0.0)))";
            else value = std::string("vec4(texture(") + s + ", " + with + "))";
        } else if (op == 16 || op == 18) {
            std::string more = op == 18 ? std::to_string(bias) : "";
            if (kES) more += (more.empty() ? "lodBias[" : " + lodBias[") + std::to_string(unit) + "]";
            if (!pixel) value = std::string("textureLod(") + s + ", " + place + ", 0.0)";
            else value = std::string("texture(") + s + ", " + place + (more.empty() ? "" : ", " + more) + ")";
        } else if (op == 17) value = std::string("textureLod(") + s + ", " + place + ", " + at[3] + ")";
        else if (op == 19) value = std::string("textureLod(") + s + ", " + place + ", 0.0)";
        else if (op == 20) value = std::string("textureGrad(") + s + ", " + place + (d == Dimension::Flat ? ", gradH.xy, gradV.xy)" : ", gradH, gradV)");
        else if (op == 15 && d == Dimension::Flat) value = std::string("textureGather(") + s + ", " + place + ")";
        else if (op == 3 && d == Dimension::Flat) {
            add("if (on) { uvec4 v = U(texelFetch(%s, ivec2(R[%u].%c, R[%u].%c), 0));", s, from, "xyzw"[c >> 20 & 3], from, "xyzw"[c >> 23 & 3]);
            store(b, "v");
            return add("}");
        } else if (op == 4) value = d == Dimension::Flat ? std::string("vec4(intBitsToFloat(ivec4(textureSize(") + s + ", 0), 1, 1)))" : std::string("vec4(intBitsToFloat(ivec4(textureSize(") + s + ", 0).xy, 1, 1)))";
        else return problem("texture operation", op);
        add("if (on) { uvec4 v = U(%s);", value.c_str());
        store(b, "v");
        add("}");
    }

    void ring_write(uint32_t w0, uint32_t w1) {
        const uint32_t from = w0 >> 15 & 127, count = (w1 >> 17 & 15) + 1, mask = w1 >> 12 & 15;
        uint32_t base = (w0 & 0x1fff) / 4;
        if (stage == Stage::Geometry && in.vertex_words >= 4) base %= static_cast<uint32_t>(in.vertex_words) / 4;
        for (uint32_t i = 0; i < count; ++i) {
            out.ring_size = std::max(out.ring_size, static_cast<int>(base + i) + 1);
            for (uint32_t k = 0; k < 4; ++k)
                if (mask >> k & 1) add(stage == Stage::Geometry ? "if (on) ring[%u].%c = R[%u].%c;" : "if (on) handed%u.%c = R[%u].%c;", base + i, "xyzw"[k], from + i, "xyzw"[k]);
        }
    }
    void export_values(uint32_t w0, uint32_t w1) {
        const uint32_t base = w0 & 0x1fff, type = w0 >> 13 & 3, from = w0 >> 15 & 127, count = (w1 >> 17 & 15) + 1;
        for (uint32_t i = 0; i < count; ++i) {
            char name[32];
            std::snprintf(name, sizeof name, "R[%u]", from + i);
            std::string v = "vec4(";
            bool all = true;
            for (uint32_t k = 0; k < 4; ++k) {
                const uint32_t s = w1 >> (3 * k) & 7;
                if (s == 7) all = false;
                v += (k ? ", F(" : "F(") + (s == 7 ? std::string("0u") : swizzled(name, s, "0u", "0x3f800000u")) + ")";
            }
            (void)all;
            v += ")";
            const uint32_t to = base + i;
            if (type == 0 && pixel) {
                if (to < 8) add("if (on) o%u = %s;", to, v.c_str()), colours |= 1u << to;
                else if (to == 61) add("if (on) gl_FragDepth = %s.x;", v.c_str()), out.writes_depth = true;
                else problem("a pixel's export", to);
            } else if (type == 1) {
                if (to == 60) add("gl_Position = %s;", v.c_str());
            } else if (type == 2) add("p%u = %s;", to, v.c_str()), parameters.insert(static_cast<int>(to));
        }
    }
    uint32_t colours = 0;

    void run() {
        bool ended = false;
        for (size_t at = 0; at + 1 < words && !ended && out.problem.empty(); at += 2) {
            const uint32_t w0 = word(at), w1 = word(at + 1);
            if (w1 >> 29 & 1) {
                alu_clause(w0, w1);
                continue;
            }
            const uint32_t op = w1 >> 23 & 127;
            const int pops = static_cast<int>(w1 & 7);
            ended = w1 >> 21 & 1;
            switch (op) {
            case 0: case 19: break;  // the fetch shader's part is written before
            case 1: case 2: case 3: fetch_clause(w0, w1); break;
            case 4: case 6: case 7: {
                const int k = loops++;
                add("bool before%d = on, left%d = false, skip%d = false;", k, k, k);
                add("for (int n%d = 0; n%d < 4096 && on; ++n%d) {", k, k, k);
                open_loops.push_back(k);
                break;
            }
            case 5: {
                if (open_loops.empty()) return problem("a loop's end", 0);
                const int k = open_loops.back();
                add("skip%d = false; on = before%d && !left%d; }", k, k, k);
                add("on = before%d;", k);
                open_loops.pop_back();
                break;
            }
            case 8: case 9:
                if (open_loops.empty()) return problem("a loop's way out", op);
                add("if (on) { %s%d = true; on = false; }", op == 9 ? "left" : "skip", open_loops.back());
                pop(pops);
                break;
            case 10: break;  // only skips what would do nothing
            case 11: push(); break;
            case 13: other_side(); break;
            case 14: pop(pops); break;
            case 20: ended = true; break;
            case 21: case 22: case 23:
                if (op != 23) add("if (on) { copyRing(); EmitVertex(); }"), ++emits;
                if (op != 21) add("if (on) EndPrimitive();");
                break;
            case 38: ring_write(w0, w1); break;
            case 39: case 40: export_values(w0, w1); break;
            default: return problem("control instruction", op);
            }
        }
    }

    std::string head() {
        std::string s = std::string(kVersion) + kPrelude;
        if (cube_used) s += R"(// The chip's cube operation: t, s, twice the major axis, the face. And back.
vec4 cube(vec3 d) {
    vec3 a = abs(d);
    if (a.z >= a.x && a.z >= a.y) return d.z < 0.0 ? vec4(-d.y, -d.x, 2.0 * d.z, 5.0) : vec4(-d.y, d.x, 2.0 * d.z, 4.0);
    if (a.y >= a.x) return d.y < 0.0 ? vec4(-d.z, d.x, 2.0 * d.y, 3.0) : vec4(d.z, d.x, 2.0 * d.y, 2.0);
    return d.x < 0.0 ? vec4(-d.y, d.z, 2.0 * d.x, 1.0) : vec4(-d.y, -d.z, 2.0 * d.x, 0.0);
}
vec3 direction(vec3 c) {
    float s = (c.x - 1.5) * 2.0, t = (c.y - 1.5) * 2.0;
    int f = int(c.z + 0.5);
    return f == 0 ? vec3(1.0, -t, -s) : f == 1 ? vec3(-1.0, -t, s) : f == 2 ? vec3(s, 1.0, t) : f == 3 ? vec3(s, -1.0, -t) : f == 4 ? vec3(s, -t, 1.0) : vec3(-s, -t, -1.0);
}
)";
        char line[160];
        for (int i = 0; i < 16; ++i)
            if (out.blocks >> i & 1) {
                const int binding = i + (pixel ? 16 : stage == Stage::Geometry ? 48 : 0);
                if (kES) std::snprintf(line, sizeof line, "layout(std140, binding = %d) uniform Block%d { uvec4 v[%u]; } B%d;\n", binding, binding, std::min(block_vectors[i], in.most_vectors), i);
                else std::snprintf(line, sizeof line, "layout(std430, binding = %d) readonly buffer Block%d { uvec4 v[]; } B%d;\n", binding, binding, i);
                s += line;
            }
        for (int i = 0; i < 18; ++i) {
            if (!(out.textures >> i & 1)) continue;
            static const char* kinds[] = {"2D", "3D", "Cube", "2DArray", "1D"};
            std::snprintf(line, sizeof line, "layout(binding = %d) uniform sampler%s%s T%d;\n", i + (pixel ? 0 : 18), kinds[static_cast<int>(in.dimensions[i])], out.shadows >> i & 1 ? "Shadow" : "", i);
            s += line;
        }
        if (kES && pixel && out.textures) s += "layout(location = 48) uniform float lodBias[18];\n";  // ES has none in a sampler
        s += "bool PR, was;\nvec3 gradH = vec3(0.0), gradV = vec3(0.0);\n";
        for (int i = 0; i < std::max(deepest, 1); ++i) s += "bool mask" + std::to_string(i) + " = true;\n";
        return s;
    }
};

// The registers as variables of `main`, one each when none is reached through an index: a driver is done with them in half
// the time it takes for a table of the whole program.
std::string registers(const std::string& text) {
    const std::string others = "precise uvec4 PV; precise uint PS;\n";
    std::set<int> used;
    std::string out;
    for (size_t at = 0;;) {
        const size_t found = text.find("R[", at);
        out.append(text, at, found == std::string::npos ? std::string::npos : found - at);
        if (found == std::string::npos) break;
        const size_t end = text.find(']', found);
        const std::string number = text.substr(found + 2, end - found - 2);
        if (number.find('+') != std::string::npos) return "precise uvec4 R[128]; " + others + text;
        used.insert(std::atoi(number.c_str())), out += "R" + number, at = end + 1;
    }
    std::string declared;
    for (const int i : used) declared += "precise uvec4 R" + std::to_string(i) + " = uvec4(0u);\n";
    return declared + others + out;
}

struct AttributeKind {
    uint8_t bits, count;
} constexpr attribute_kinds[] = {{8, 1}, {4, 2}, {16, 1}, {16, 1}, {8, 2}, {32, 1}, {32, 1}, {16, 2}, {16, 2}, {0, 3}, {8, 4}, {10, 4}, {32, 2}, {32, 2}, {16, 4}, {16, 4}, {32, 3}, {32, 3}, {32, 4}, {32, 4}};

// The bytes of a vertex as GLSL. On desktop `word<b>(at, swap)` is the word at byte `at` of buffer b; with ES the attribute's
// numbers come one by one, `q`, in the console's order of bytes too.
std::string fetch_attribute(const Attribute& a, int target, [[maybe_unused]] size_t location) {
    const uint32_t kind = a.format & 31, flags = a.format >> 8 & 15;
    if (kind >= 20) return "";
    const auto [bits, count] = attribute_kinds[kind];
    const bool is_float = kind == 3 || kind == 6 || kind == 8 || kind == 9 || kind == 13 || kind == 15 || kind == 17 || kind == 19;
    const bool is_signed = flags & 2, whole = flags & 1;
    char s[256];
    std::string out = "{ uvec4 a = uvec4(0u); int at = ";
    if (kES) out = "{ uvec4 a = uvec4(0u), q = a" + std::to_string(location) + ";\n";
    else std::snprintf(s, sizeof s, "int(%s) * stride[%u] + %u;\n", a.per_instance ? "gl_InstanceID" : "gl_VertexID", a.buffer, a.offset), out += s;
    static const char* names = "xyzw";
    if (kES && bits == 10) out += a.swap == 0 ? "uint w = q.x;\n" : "uint w = swap4(q.x);\n";
    else if (bits == 10 || bits == 0) std::snprintf(s, sizeof s, "uint w = word%u(at, %d);\n", a.buffer, a.swap == 0 ? 0 : 2), out += s;
    for (uint32_t i = 0; i < count; ++i) {
        std::string raw;
        if (kES && (bits == 32 || bits == 16 || bits == 8)) raw = std::string(bits == 8 || a.swap == 0 ? "" : bits == 32 ? "swap4" : "swap2") + "(q." + names[i] + ")";
        else if (bits == 32) std::snprintf(s, sizeof s, "word%u(at + %u, %d)", a.buffer, 4 * i, a.swap == 0 ? 0 : 2), raw = s;
        else if (bits == 16) std::snprintf(s, sizeof s, "half%u(at + %u, %d)", a.buffer, 2 * i, a.swap == 0 ? 0 : 1), raw = s;
        else if (bits == 8) std::snprintf(s, sizeof s, "byte%u(at + %u)", a.buffer, i), raw = s;
        else if (bits == 10) std::snprintf(s, sizeof s, "(w >> %u & %uu)", 10 * i, i == 3 ? 3 : 1023), raw = s;
        else return "";
        const uint32_t width = bits == 10 && i == 3 ? 2 : bits;
        std::string value;
        if (is_float) value = bits == 16 ? "U(unpackHalf2x16(" + raw + ").x)" : raw;
        else {
            const std::string number = is_signed ? "bitfieldExtract(int(" + raw + "), 0, " + std::to_string(width) + ")" : raw;
            const bool scaled = flags & 8;
            if (whole && !scaled) value = "uint(" + number + ")";
            else if (whole || scaled || width == 32) value = "U(float(" + number + "))";
            else {
                const double most = is_signed ? static_cast<double>((1u << (width - 1)) - 1) : static_cast<double>((1u << width) - 1);
                std::snprintf(s, sizeof s, "U(max(float(%s) / %.1f, -1.0))", number.c_str(), most), value = s;
            }
        }
        std::snprintf(s, sizeof s, "a.%c = ", names[i]), out += s + value + ";\n";
    }
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t select = a.selector >> (24 - 8 * i) & 7;
        std::snprintf(s, sizeof s, "R[%d].%c = ", target, names[i]), out += s;
        out += select < 4 ? std::string("a.") + names[select] : select == 5 ? (whole ? "1u" : "0x3f800000u") : "0u";
        out += ";\n";
    }
    return out + "}\n";
}
}  // namespace

namespace {
ShaderText vertex_shader(const ShaderInput& in, Stage stage) {
    Translator t(in, stage);
    t.run();
    std::string s = t.head(), fetch;
    uint32_t buffers = 0, loose = 0;  // loose: its words may start anywhere
    for (size_t i = 0; i < in.inputs.size(); ++i)
        for (const Attribute& a : in.attributes)
            if (a.location == in.inputs[i] && in.inputs[i] < 32) {
                buffers |= 1u << a.buffer;
                if (in.loose || a.offset & 3) loose |= 1u << a.buffer;
                const size_t location = static_cast<size_t>(&a - in.attributes.data());
                const std::string one = fetch_attribute(a, static_cast<int>(i) + 1, location);
                if (kES && location < 16) s += "layout(location = " + std::to_string(location) + ") in uvec4 a" + std::to_string(location) + ";\n";
                if (kES && location >= 16) t.problem("attributes", static_cast<uint32_t>(location));
                if (one.empty()) t.problem("a vertex format", a.format);
                fetch += one;
            }
    char line[700];
    if (kES)
        s += "uint swap4(uint v) { return (v >> 24) | (v >> 8 & 0xff00u) | (v << 8 & 0xff0000u) | v << 24; }\nuint swap2(uint v) { return v >> 8 | (v << 8 & 0xff00u); }\n"
             "layout(location = 41) uniform vec2 clipDepth;\n";
    for (int i = 0; i < 16 && !kES; ++i)
        if (buffers >> i & 1) {
            std::snprintf(line, sizeof line,
                          "layout(std430, binding = %d) readonly buffer Vertices%d { uint d[]; } V%d;\n"
                          "uint byte%d(int at) { return V%d.d[at >> 2] >> ((at & 3) * 8) & 255u; }\n"
                          "uint half%d(int at, int swap) { uint a = byte%d(at), b = byte%d(at + 1); return swap == 0 ? a | b << 8 : a << 8 | b; }\n"
                          "uint word%d(int at, int swap) { uint a = half%d(at, 0), b = half%d(at + 2, 0), v = a | b << 16; return swap == 0 ? v : (v >> 24) | (v >> 8 & 0xff00u) | (v << 8 & 0xff0000u) | v << 24; }\n",
                          i + 32, i, i, i, i, i, i, i, i, i, i);
            s += line;
            if (loose >> i & 1) continue;
            const size_t bytewise = s.find("uint half" + std::to_string(i) + "(");
            std::snprintf(line, sizeof line,
                          "uint half%d(int at, int swap) { uint v = V%d.d[at >> 2] >> ((at & 2) * 8) & 0xffffu; return swap == 0 ? v : (v >> 8 | v << 8) & 0xffffu; }\n"
                          "uint word%d(int at, int swap) { uint v = V%d.d[at >> 2]; return swap == 0 ? v : (v >> 24) | (v >> 8 & 0xff00u) | (v << 8 & 0xff0000u) | v << 24; }\n",
                          i, i, i, i);
            s.replace(bytewise, std::string::npos, line);
        }
    if (!kES) s += "layout(location = 0) uniform int stride[16];\n";
    for (const int p : t.parameters) {
        const uint32_t semantic = static_cast<size_t>(p) < in.semantics.size() ? in.semantics[p] : 255;
        const bool flat = kES && std::ranges::find(in.flat, semantic) != in.flat.end();  // ES wants it said on both sides
        std::snprintf(line, sizeof line, "%sout vec4 s%u_%s;\nvec4 p%d = vec4(0.0);\n", flat ? "flat " : "", semantic, semantic == 255 ? std::to_string(p).c_str() : "v", p), s += line;
    }
    // Each by itself: with a block of them, the ANGLE of Android 15 fails on "precise" (a null pointer in its compiler).
    if (stage == Stage::ToGeometry)
        for (int i = 0; i < std::max(t.out.ring_size, 1); ++i) s += "flat out uvec4 handed" + std::to_string(i) + ";\n";
    // The same shape is drawn twice, for its depth and for its colours: both must land on the same depth.
    s += "invariant gl_Position;\nvoid main() {\n" + registers("R[0] = uvec4(gl_VertexID, 0, 0, gl_InstanceID);\ngl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n" + fetch + t.body);
    for (const int p : t.parameters) {
        const uint32_t semantic = static_cast<size_t>(p) < in.semantics.size() ? in.semantics[p] : 255;
        std::snprintf(line, sizeof line, "s%u_%s = p%d;\n", semantic, semantic == 255 ? std::to_string(p).c_str() : "v", p), s += line;
    }
    if (kES && stage == Stage::Vertex) s += kToClip;
    t.out.text = s + "}\n";
    return t.out;
}
}  // namespace
bool attribute_shape(uint32_t format, int& bits, int& count) {
    const uint32_t kind = format & 31;
    if (kind >= std::size(attribute_kinds)) return false;
    bits = attribute_kinds[kind].bits, count = attribute_kinds[kind].count;
    return bits >= 8;
}
ShaderText translate_vertex_shader(const ShaderInput& in) { return vertex_shader(in, Stage::Vertex); }
ShaderText translate_vertex_shader_for_geometry(const ShaderInput& in) { return vertex_shader(in, Stage::ToGeometry); }

ShaderText translate_geometry_shader(const ShaderInput& in) {
    Translator t(in, Stage::Geometry), copy(in, Stage::Copy);
    t.run(), copy.run();
    if (t.out.problem.empty()) t.out.problem = copy.out.problem;
    std::string s = t.head();
    char line[400];
    static const char* shapes_in[] = {"", "points", "lines", "triangles"};
    static const char* shapes_out[] = {"points", "line_strip", "triangle_strip", "triangle_strip"};
    const int most = t.loops ? 32 : std::max(t.emits, 1);
    std::snprintf(line, sizeof line, "layout(%s) in;\nlayout(%s, max_vertices = %d) out;\nuvec4 ring[%d];\n", shapes_in[in.vertices_in], shapes_out[in.shape_out & 3], most, std::max({t.out.ring_size, in.vertex_words / 4, 1}));
    s += line;
    for (int i = 0; i < std::max(in.ring_size, 1); ++i) s += "flat in uvec4 handed" + std::to_string(i) + "[];\n";
    std::string given;
    for (const int p : copy.parameters) {
        const uint32_t semantic = static_cast<size_t>(p) < in.semantics.size() ? in.semantics[p] : 255;
        const std::string name = "s" + std::to_string(semantic) + "_" + (semantic == 255 ? std::to_string(p) : "v");
        s += std::string(kES && std::ranges::find(in.flat, semantic) != in.flat.end() ? "flat " : "") + "out vec4 " + name + ";\nvec4 p" + std::to_string(p) + " = vec4(0.0);\n", given += name + " = p" + std::to_string(p) + ";\n";
    }
    if (kES) s += "layout(location = 41) uniform vec2 clipDepth;\n", given += kToClip;
    s += "void copyRing() {\nprecise uvec4 R[128]; precise uvec4 PV; precise uint PS; bool on = true;\n" + copy.body + given + "}\n";
    s += "void main() {\n" + registers("R[0] = uvec4(0, 1, gl_PrimitiveIDIn, 2);\nR[1] = uvec4(3, 4, 5, 0);\n" + t.body) + "}\n";
    t.out.text = s;
    return t.out;
}

ShaderText translate_pixel_shader(const ShaderInput& in) {
    Translator t(in, Stage::Pixel);
    t.run();
    std::string s = t.head(), load;
    char line[200];
    std::set<uint32_t> declared;
    for (size_t i = 0; i < in.interpolated.size(); ++i) {
        const uint32_t control = in.interpolated[i], semantic = control & 255;
        bool given = false;
        for (const uint32_t v : in.semantics) given |= v == semantic;  // those the vertex shader gives
        if (given) {
            if (declared.insert(semantic).second) std::snprintf(line, sizeof line, "%sin vec4 s%u_v;\n", control >> 10 & 1 ? "flat " : "", semantic), s += line;
            std::snprintf(line, sizeof line, "R[%zu] = U(s%u_v);\n", i, semantic), load += line;
        } else {
            static const char* defaults[] = {"0.0, 0.0, 0.0, 0.0", "0.0, 0.0, 0.0, 1.0", "1.0, 1.0, 1.0, 0.0", "1.0, 1.0, 1.0, 1.0"};
            std::snprintf(line, sizeof line, "R[%zu] = U(vec4(%s));\n", i, defaults[control >> 8 & 3]), load += line;
        }
    }
    if (in.position_register >= 0) std::snprintf(line, sizeof line, "R[%d] = U(vec4(gl_FragCoord.xyz, 1.0 / gl_FragCoord.w));\n", in.position_register), load += line;
    for (int i = 0; i < 8; ++i)
        if (t.colours >> i & 1) std::snprintf(line, sizeof line, "layout(location = %d) out vec4 o%d;\n", i, i), s += line;
    s += "layout(location = 40) uniform vec2 alphaTest;\n";  // the comparison (7: always) and its value
    s += "void main() {\n" + registers(load + t.body);
    if (t.colours & 1)
        s += "int f = int(alphaTest.x); float a = o0.a, r = alphaTest.y;\n"
             "if (!(f == 7 || (f == 1 && a < r) || (f == 2 && a == r) || (f == 3 && a <= r) || (f == 4 && a > r) || (f == 5 && a != r) || (f == 6 && a >= r))) discard;\n";
    t.out.text = s + "}\n";
    return t.out;
}
}  // namespace mhf::wiiu
