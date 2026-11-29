// The PICA200's fill stage on OpenGL 3.3. See pica_gl.hpp and docs/15-mh4u-plan.md (G2).
//
// Every buffer the title draws to gets a texture, `scale` times its size. Rows go bottom first in these textures and in
// the ones decoded from guest memory, so a coordinate means the same in both and a target can be sampled as a texture.
// Targets that overlap in guest memory do not see each other: titles reuse the same memory for short-lived buffers, and
// what a target held only reaches memory when a read of that memory asks for it, the newest one last.

#include "pica_gl.hpp"

#include "guest_memory.hpp"
#include "pica_gl_shaders.hpp"

#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace mhf::ctr {

namespace {

#define MHF_GL_FUNCTIONS(X)                                                                                                 \
    X(ActiveTexture) X(AttachShader) X(BindBuffer) X(BindBufferRange) X(BindFramebuffer) X(BindSampler) X(BindTexture)      \
    X(BindVertexArray) X(BlendColor) X(BlendEquationSeparate) X(BlendFuncSeparate) X(BlitFramebuffer) X(BufferData)         \
    X(BufferSubData) X(CheckFramebufferStatus) X(Clear) X(ClearColor) X(ColorMask) X(CompileShader) X(CreateProgram)        \
    X(CreateShader) X(CullFace) X(DeleteFramebuffers) X(DeleteProgram) X(DeleteShader) X(DeleteTextures) X(DepthFunc)       \
    X(DepthMask) X(Disable) X(DrawArrays) X(DrawElementsBaseVertex) X(Enable) X(EnableVertexAttribArray)                    \
    X(FramebufferTexture2D) X(FrontFace) X(GenBuffers) X(GenFramebuffers) X(GenSamplers) X(GenTextures) X(GenVertexArrays)  \
    X(GetIntegerv) X(GetProgramInfoLog) X(GetProgramiv) X(GetShaderInfoLog) X(GetShaderiv) X(GetString)                     \
    X(GetUniformBlockIndex) X(GetUniformLocation) X(LinkProgram) X(LogicOp) X(PixelStorei) X(ReadBuffer) X(ReadPixels)      \
    X(SamplerParameterf) X(SamplerParameterfv) X(SamplerParameteri) X(ShaderSource) X(StencilFunc) X(StencilMask)           \
    X(StencilOp) X(TexImage2D) X(TexParameteri) X(TexSubImage2D) X(Uniform1f) X(Uniform1i) X(Uniform4f) X(UniformBlockBinding)           \
    X(UseProgram) X(VertexAttribPointer) X(Viewport) X(GenQueries) X(BeginQuery) X(EndQuery) X(GetQueryObjectui64v)       \
    X(GetQueryObjectiv)

struct Gl {
#define X(name) decltype(&::gl##name) name{};
    MHF_GL_FUNCTIONS(X)
#undef X
};

constexpr std::uint32_t kFaceCulling = 0x040;
constexpr std::uint32_t kViewportWidth = 0x041;
constexpr std::uint32_t kViewportHeight = 0x043;
constexpr std::uint32_t kDepthRange = 0x04D;
constexpr std::uint32_t kDepthNear = 0x04E;
constexpr std::uint32_t kViewportXy = 0x068;
constexpr std::uint32_t kDepthMapEnable = 0x06D;
constexpr std::uint32_t kTextureConfig = 0x080;
constexpr std::uint32_t kTextureUnits[3] = {0x081, 0x091, 0x099};
constexpr std::uint32_t kTevStages[6] = {0x0C0, 0x0C8, 0x0D0, 0x0D8, 0x0F0, 0x0F8};
constexpr std::uint32_t kTevUpdateBuffer = 0x0E0;
constexpr std::uint32_t kFogColor = 0x0E1;
constexpr std::uint32_t kTevBufferColor = 0x0FD;
constexpr std::uint32_t kColorOperation = 0x100;
constexpr std::uint32_t kBlendFunc = 0x101;
constexpr std::uint32_t kLogicOp = 0x102;
constexpr std::uint32_t kBlendColor = 0x103;
constexpr std::uint32_t kAlphaTest = 0x104;
constexpr std::uint32_t kStencilTest = 0x105;
constexpr std::uint32_t kStencilOp = 0x106;
constexpr std::uint32_t kDepthColorMask = 0x107;
constexpr std::uint32_t kColorWrite = 0x113;
constexpr std::uint32_t kDepthWrite = 0x115;
constexpr std::uint32_t kDepthFormat = 0x116;
constexpr std::uint32_t kColorFormat = 0x117;
constexpr std::uint32_t kDepthAddress = 0x11C;
constexpr std::uint32_t kColorAddress = 0x11D;
constexpr std::uint32_t kDimensions = 0x11E;
constexpr std::uint32_t kPrimitiveConfig = 0x25E;

// Titles load tables for each material, again and again. Writing a texture a draw in flight reads stalls the graphics
// card, so each table's contents get a row of their own once, and draws say which rows they read.
constexpr int kTables = 28;         // lighting 0-23, fog 24, procedural noise 25, color map 26, alpha map 27
constexpr int kTableRows = 4096;
constexpr int kColorRows = 512;     // two for each set of procedural colors

struct alignas(16) Float4 {
    float v[4]{};
};
struct alignas(16) Int4 {
    std::int32_t v[4]{};
};

struct LightBlock {
    Float4 specular0, specular1, diffuse, ambient, position, direction, spot, distance;
    Int4 flags, number;
};

// As the shader's Fragment block lays it out.
struct FragmentBlock {
    Int4 stage_sources[6];
    Int4 stage_ops[6];
    Float4 stage_constant[6];
    Float4 stage_scale[6];
    Int4 update_color;
    Int4 update_alpha;
    Float4 buffer_color;
    Int4 test;
    Int4 modes;
    Int4 texturing;
    Float4 fog_color;
    Float4 depth;
    Int4 light_config;
    Int4 light_config2;
    Float4 global_ambient;
    Float4 lookups[7];
    LightBlock lights[8];
    Int4 proc_config;
    Float4 proc_noise;
    Float4 proc_amplitude;
    Int4 table_rows[7];
};

Float4 unpack(std::uint32_t v) {
    return {{static_cast<float>(v & 0xFF) / 255.0f, static_cast<float>(v >> 8 & 0xFF) / 255.0f, static_cast<float>(v >> 16 & 0xFF) / 255.0f,
             static_cast<float>(v >> 24 & 0xFF) / 255.0f}};
}

Float4 vec3(const std::array<float, 3>& v) { return {{v[0], v[1], v[2], 0}}; }

Float4 lookup_block(const Pica::Lighting::Lookup& l) {
    return {{l.on ? 1.0f : 0.0f, static_cast<float>(l.input), l.absolute ? 1.0f : 0.0f, l.scale}};
}

GLenum blend_factor(std::uint32_t factor) {
    static constexpr GLenum factors[16] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                           GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_CONSTANT_COLOR,
                                           GL_ONE_MINUS_CONSTANT_COLOR, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_SRC_ALPHA_SATURATE, GL_ONE};
    return factors[factor & 15];
}

GLenum blend_equation(std::uint32_t equation) {
    static constexpr GLenum equations[8] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX, GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_ADD};
    return equations[equation & 7];
}

GLenum compare_function(std::uint32_t function) {
    static constexpr GLenum functions[8] = {GL_NEVER, GL_ALWAYS, GL_EQUAL, GL_NOTEQUAL, GL_LESS, GL_LEQUAL, GL_GREATER, GL_GEQUAL};
    return functions[function & 7];
}

GLenum stencil_op(std::uint32_t op) {
    static constexpr GLenum ops[8] = {GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
    return ops[op & 7];
}

GLenum logic_op(std::uint32_t op) {
    static constexpr GLenum ops[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_SET, GL_COPY_INVERTED, GL_NOOP, GL_INVERT,
                                       GL_NAND, GL_OR, GL_NOR, GL_XOR, GL_EQUIV, GL_AND_INVERTED, GL_OR_REVERSE, GL_OR_INVERTED};
    return ops[op & 15];
}

GLint wrap_mode(std::uint32_t mode) {
    switch (mode) {
    case 0: case 4: return GL_CLAMP_TO_EDGE;
    case 1: case 5: return GL_CLAMP_TO_BORDER;
    case 3: return GL_MIRRORED_REPEAT;
    default: return GL_REPEAT;
    }
}

} // namespace

struct PicaGl::Impl {
    // A buffer drawn to. `written` is when it was last drawn to, `ahead` that memory does not have that yet, and `behind`
    // that memory changed since it was read.
    struct Surface {
        std::uint32_t address{}, width{}, height{}, format{}, bytes{};
        bool depth{};
        GLuint texture{};
        std::uint64_t written{};
        bool ahead{};
        bool behind{true};
    };
    // A texture decoded from guest memory.
    struct Decoded {
        GLuint texture{};
        std::uint64_t hash{};
        std::uint64_t checked{};
        std::uint64_t used{};
    };
    // A picture a display transfer made, as rows of memory: row 0 of the framebuffer is row 0 here.
    struct Shown {
        std::uint32_t width{}, height{}, format{}, bytes{};
        GLuint texture{};
        bool ahead{true};
    };
    using SurfaceKey = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool>;
    using TextureKey = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>;

    Impl(void* window_in, GuestMemory& memory_in, std::function<std::uint32_t(std::uint32_t)> to_virtual_in, int scale_in)
        : window(static_cast<SDL_Window*>(window_in)), memory(memory_in), to_virtual(std::move(to_virtual_in)), scale(std::max(scale_in, 1)) {
        context = SDL_GL_CreateContext(window);
        if (context == nullptr) {
            throw std::runtime_error(std::string("no OpenGL 3.3 context: ") + SDL_GetError());
        }
        SDL_GL_MakeCurrent(window, context);
        SDL_GL_SetSwapInterval(0);
#define X(name)                                                                                                             \
    gl.name = reinterpret_cast<decltype(gl.name)>(SDL_GL_GetProcAddress("gl" #name));                                       \
    if (gl.name == nullptr) throw std::runtime_error("OpenGL lacks gl" #name);
        MHF_GL_FUNCTIONS(X)
#undef X
        std::printf("OpenGL: %s\n", reinterpret_cast<const char*>(gl.GetString(GL_RENDERER)));

        program = link(gl_shaders::kVertex, gl_shaders::kFragment);
        present_program = link(gl_shaders::kPresentVertex, gl_shaders::kPresentFragment);
        gl.UseProgram(program);
        const char* samplers[5] = {"u_texture0", "u_texture1", "u_texture2", "u_tables", "u_proctex"};
        for (int i = 0; i < 5; ++i) {
            gl.Uniform1i(gl.GetUniformLocation(program, samplers[i]), i);
        }
        flip_location = gl.GetUniformLocation(program, "u_flip");
        gl.UniformBlockBinding(program, gl.GetUniformBlockIndex(program, "Fragment"), 0);
        variants_off = std::getenv("MHF_UBERSHADER") != nullptr;
        rect_location = gl.GetUniformLocation(present_program, "u_rect");
        turned_location = gl.GetUniformLocation(present_program, "u_turned");

        gl.GenVertexArrays(1, &vao);
        gl.BindVertexArray(vao);
        gl.GenBuffers(1, &vertex_buffer);
        gl.GenBuffers(1, &index_buffer);
        gl.GenBuffers(1, &uniform_buffer);
        gl.BindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
        gl.BufferData(GL_ARRAY_BUFFER, kVertexRing, nullptr, GL_STREAM_DRAW);
        gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, index_buffer);
        gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, kIndexRing, nullptr, GL_STREAM_DRAW);
        gl.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
        gl.BufferData(GL_UNIFORM_BUFFER, kUniformRing, nullptr, GL_STREAM_DRAW);
        GLint alignment = 256;
        gl.GetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
        uniform_stride = (sizeof(FragmentBlock) + static_cast<std::size_t>(alignment) - 1) / static_cast<std::size_t>(alignment) * static_cast<std::size_t>(alignment);

        constexpr GLsizei stride = sizeof(Pica::Vertex);
        const auto attribute = [&](GLuint index, GLint count, std::size_t offset) {
            gl.EnableVertexAttribArray(index);
            gl.VertexAttribPointer(index, count, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offset));
        };
        attribute(0, 4, offsetof(Pica::Vertex, clip));
        attribute(1, 4, offsetof(Pica::Vertex, color));
        attribute(2, 4, offsetof(Pica::Vertex, uv));
        attribute(3, 3, offsetof(Pica::Vertex, uv) + 16);
        attribute(4, 4, offsetof(Pica::Vertex, quaternion));
        attribute(5, 3, offsetof(Pica::Vertex, view));

        gl.GenTextures(1, &tables);
        gl.ActiveTexture(GL_TEXTURE3);
        gl.BindTexture(GL_TEXTURE_2D, tables);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RG32F, 256, kTableRows, 0, GL_RG, GL_FLOAT, nullptr);
        plain_filter();
        gl.GenTextures(1, &proc_colors);
        gl.ActiveTexture(GL_TEXTURE4);
        gl.BindTexture(GL_TEXTURE_2D, proc_colors);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 256, kColorRows, 0, GL_RGBA, GL_FLOAT, nullptr);
        plain_filter();

        gl.GenSamplers(3, samplers_gl.data());
        gl.GenTextures(1, &blank);
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D, blank);
        const std::uint32_t black = 0xFF000000;
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &black);
        plain_filter();
        gl.GenFramebuffers(1, &copy_from);
        gl.GenFramebuffers(1, &copy_to);
        gl.GenTextures(1, &picture);
        gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    }

    ~Impl() {
        if (context != nullptr) {
            SDL_GL_DestroyContext(context);
        }
    }

    void plain_filter() {
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }

    GLuint compile(GLenum kind, const char* source) {
        const GLuint shader = gl.CreateShader(kind);
        gl.ShaderSource(shader, 1, &source, nullptr);
        gl.CompileShader(shader);
        GLint good = 0;
        gl.GetShaderiv(shader, GL_COMPILE_STATUS, &good);
        if (good == 0) {
            std::string log(4096, '\0');
            gl.GetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
            throw std::runtime_error("shader: " + log);
        }
        return shader;
    }

    // The fragment shader made for one configuration: the settings that choose what the shader does become constants,
    // and the driver's compiler keeps only the paths they take. The general shader, which reads them from the block, is
    // what a draw uses if a variant cannot be made.
    struct Variant {
        GLuint program{};
        GLint flip{};
    };

    static std::string glsl_float(float v) {
        char text[32];
        std::snprintf(text, sizeof text, "%.9g", static_cast<double>(v));
        std::string out = text;
        if (out.find_first_of(".einn") == std::string::npos) out += ".0";
        return out;
    }
    static std::string glsl_ivec4(const Int4& v) {
        return "ivec4(" + std::to_string(v.v[0]) + "," + std::to_string(v.v[1]) + "," + std::to_string(v.v[2]) + "," + std::to_string(v.v[3]) + ")";
    }
    static std::string glsl_vec4(const Float4& v) {
        return "vec4(" + glsl_float(v.v[0]) + "," + glsl_float(v.v[1]) + "," + glsl_float(v.v[2]) + "," + glsl_float(v.v[3]) + ")";
    }

    // The block's settings that steer the shader, with those the configuration does not use set to zero.
    struct VariantKey {
        Int4 stage_sources[6];
        Int4 stage_ops[6];
        Int4 update_color, update_alpha, test, modes, texturing, light_config, light_config2, proc_config;
        Float4 lookups[7];
        Int4 light_flags[8];
        Int4 light_number[8];
    };

    static VariantKey variant_key(const FragmentBlock& b) {
        VariantKey k{};
        std::memcpy(k.stage_sources, b.stage_sources, sizeof k.stage_sources);
        std::memcpy(k.stage_ops, b.stage_ops, sizeof k.stage_ops);
        k.update_color = b.update_color;
        k.update_alpha = b.update_alpha;
        k.test = b.test;
        if (k.test.v[0] == 0) {
            k.test.v[1] = k.test.v[2] = 0;
        }
        k.modes = b.modes;
        if (k.modes.v[0] == 0) {
            k.modes.v[1] = 0;
        }
        k.texturing = b.texturing;
        if (b.test.v[3] != 0) { // lit
            k.light_config = b.light_config;
            k.light_config2 = b.light_config2;
            std::memcpy(k.lookups, b.lookups, sizeof k.lookups);
            for (int i = 0; i < 8 && i < b.light_config.v[1]; ++i) {
                k.light_flags[i] = b.lights[i].flags;
                k.light_number[i] = b.lights[i].number;
            }
        }
        if (b.modes.v[3] >= 0) {
            k.proc_config = b.proc_config;
        }
        return k;
    }

    std::string variant_source(const VariantKey& k) {
        std::string s = gl_shaders::kFragment;
        const auto rename = [&s](const char* from, const char* to) {
            const auto at = s.find(from);
            if (at == std::string::npos) throw std::runtime_error(std::string("shader variant: no ") + from);
            s.replace(at, std::strlen(from), to);
        };
        rename("ivec4 stage_sources[6];", "ivec4 u_stage_sources[6];");
        rename("ivec4 stage_ops[6];", "ivec4 u_stage_ops[6];");
        rename("ivec4 update_color;", "ivec4 u_update_color;");
        rename("ivec4 update_alpha;", "ivec4 u_update_alpha;");
        rename("ivec4 test;", "ivec4 u_test;");
        rename("ivec4 modes;", "ivec4 u_modes;");
        rename("ivec4 texturing;", "ivec4 u_texturing;");
        rename("ivec4 light_config;", "ivec4 u_light_config;");
        rename("ivec4 light_config2;", "ivec4 u_light_config2;");
        rename("vec4 lookups[7];", "vec4 u_lookups[7];");
        rename("ivec4 proc_config;", "ivec4 u_proc_config;");
        std::string c = "#define VARIANT 1\n";
        const auto ivec4_array = [&c](const char* name, const Int4* v, int n) {
            c += std::string("const ivec4 ") + name + "[" + std::to_string(n) + "] = ivec4[" + std::to_string(n) + "](";
            for (int i = 0; i < n; ++i) c += (i != 0 ? "," : "") + glsl_ivec4(v[i]);
            c += ");\n";
        };
        ivec4_array("stage_sources", k.stage_sources, 6);
        ivec4_array("stage_ops", k.stage_ops, 6);
        ivec4_array("k_light_flags", k.light_flags, 8);
        ivec4_array("k_light_number", k.light_number, 8);
        c += "const ivec4 update_color = " + glsl_ivec4(k.update_color) + ";\n";
        c += "const ivec4 update_alpha = " + glsl_ivec4(k.update_alpha) + ";\n";
        c += "const ivec4 test = " + glsl_ivec4(k.test) + ";\n";
        c += "const ivec4 modes = " + glsl_ivec4(k.modes) + ";\n";
        c += "const ivec4 texturing = " + glsl_ivec4(k.texturing) + ";\n";
        c += "const ivec4 light_config = " + glsl_ivec4(k.light_config) + ";\n";
        c += "const ivec4 light_config2 = " + glsl_ivec4(k.light_config2) + ";\n";
        c += "const ivec4 proc_config = " + glsl_ivec4(k.proc_config) + ";\n";
        c += "const vec4 lookups[7] = vec4[7](";
        for (int i = 0; i < 7; ++i) c += (i != 0 ? "," : "") + glsl_vec4(k.lookups[i]);
        c += ");\n";
        rename("//VARIANT\n", c.c_str());
        return s;
    }

    GLint prepare_program(GLuint p) {
        gl.UseProgram(p);
        const char* samplers[5] = {"u_texture0", "u_texture1", "u_texture2", "u_tables", "u_proctex"};
        for (int i = 0; i < 5; ++i) {
            gl.Uniform1i(gl.GetUniformLocation(p, samplers[i]), i);
        }
        gl.UniformBlockBinding(p, gl.GetUniformBlockIndex(p, "Fragment"), 0);
        return gl.GetUniformLocation(p, "u_flip");
    }

    Variant variant_for(const FragmentBlock& b) {
        if (variants_off) {
            return {program, flip_location};
        }
        const VariantKey key = variant_key(b);
        if (last_variant.program != 0 && std::memcmp(&key, &last_key, sizeof key) == 0) { // most draws follow one like them
            return last_variant;
        }
        last_key = key;
        const std::uint64_t hash = XXH3_64bits(&key, sizeof key);
        if (const auto found = variants.find(hash); found != variants.end()) {
            last_variant = found->second;
            return found->second;
        }
        Variant v{program, flip_location};
        try {
            const std::string source = variant_source(key);
            v.program = link(gl_shaders::kVertex, source.c_str());
            v.flip = prepare_program(v.program);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "shader variant failed, the general shader draws it: %s\n", e.what());
            v = {program, flip_location};
        }
        variants.emplace(hash, v);
        last_variant = v;
        return v;
    }

    GLuint link(const char* vertex, const char* fragment) {
        const GLuint out = gl.CreateProgram();
        const GLuint a = compile(GL_VERTEX_SHADER, vertex);
        const GLuint b = compile(GL_FRAGMENT_SHADER, fragment);
        gl.AttachShader(out, a);
        gl.AttachShader(out, b);
        gl.LinkProgram(out);
        gl.DeleteShader(a);
        gl.DeleteShader(b);
        GLint good = 0;
        gl.GetProgramiv(out, GL_LINK_STATUS, &good);
        if (good == 0) {
            std::string log(4096, '\0');
            gl.GetProgramInfoLog(out, static_cast<GLsizei>(log.size()), nullptr, log.data());
            throw std::runtime_error("shader: " + log);
        }
        return out;
    }

    Surface& surface(std::uint32_t address, std::uint32_t width, std::uint32_t height, std::uint32_t format, bool depth) {
        auto [it, fresh] = surfaces.try_emplace(SurfaceKey{address, width, height, format, depth});
        Surface& s = it->second;
        if (fresh) {
            s.address = address;
            s.width = width;
            s.height = height;
            s.format = format;
            s.depth = depth;
            s.bytes = width * height * (depth ? Pica::depth_bytes(format) : Pica::color_bytes(format));
            gl.GenTextures(1, &s.texture);
            gl.ActiveTexture(GL_TEXTURE5);
            gl.BindTexture(GL_TEXTURE_2D, s.texture);
            const auto w = static_cast<GLsizei>(width) * scale;
            const auto h = static_cast<GLsizei>(height) * scale;
            if (depth) {
                gl.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            } else {
                gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
            plain_filter();
        }
        return s;
    }

    // A framebuffer object over a surface, for copies.
    void attach(GLuint framebuffer, GLenum target, const Surface& s) {
        gl.BindFramebuffer(target, framebuffer);
        gl.FramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.depth ? 0 : s.texture, 0);
        gl.FramebufferTexture2D(target, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, s.depth ? s.texture : 0, 0);
    }

    // The texture of a size made for moving a surface to and from memory, at one pixel a pixel.
    GLuint staging_texture(std::uint32_t width, std::uint32_t height, bool depth) {
        auto [it, fresh] = staging.try_emplace({width, height, depth});
        if (fresh) {
            gl.GenTextures(1, &it->second);
            gl.ActiveTexture(GL_TEXTURE5);
            gl.BindTexture(GL_TEXTURE_2D, it->second);
            if (depth) {
                gl.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            } else {
                gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
            plain_filter();
        }
        return it->second;
    }

    void bind_staging(GLuint framebuffer, GLenum target, GLuint texture, bool depth) {
        gl.BindFramebuffer(target, framebuffer);
        gl.FramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, depth ? 0 : texture, 0);
        gl.FramebufferTexture2D(target, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth ? texture : 0, 0);
    }

    // Memory changed under a surface: its pixels come from there again.
    void load(Surface& s) {
        s.behind = false;
        const std::uint8_t* data = memory.span(to_virtual(s.address), s.bytes);
        if (data == nullptr) {
            return;
        }
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(s.width) * s.height);
        if (s.depth) {
            Pica::decode_depth(data, s.format, s.width, s.height, pixels.data());
        } else {
            Pica::decode_color(data, s.format, s.width, s.height, reinterpret_cast<std::uint8_t*>(pixels.data()));
        }
        const auto w = static_cast<GLsizei>(s.width);
        const auto h = static_cast<GLsizei>(s.height);
        const GLuint target = scale == 1 ? s.texture : staging_texture(s.width, s.height, s.depth);
        gl.ActiveTexture(GL_TEXTURE5);
        gl.BindTexture(GL_TEXTURE_2D, target);
        gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, s.depth ? GL_DEPTH_STENCIL : GL_RGBA, s.depth ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_BYTE, pixels.data());
        ++stats.surface_uploads;
        if (scale != 1) {
            bind_staging(copy_from, GL_READ_FRAMEBUFFER, target, s.depth);
            attach(copy_to, GL_DRAW_FRAMEBUFFER, s);
            gl.Disable(GL_SCISSOR_TEST);
            gl.BlitFramebuffer(0, 0, w, h, 0, 0, w * scale, h * scale, s.depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        bound_key = {};
    }

    // What a surface holds goes to memory.
    void store(Surface& s) {
        s.ahead = false;
        std::uint8_t* data = memory.span(to_virtual(s.address), s.bytes);
        if (data == nullptr) {
            return;
        }
        const auto w = static_cast<GLsizei>(s.width);
        const auto h = static_cast<GLsizei>(s.height);
        if (scale == 1) {
            attach(copy_from, GL_READ_FRAMEBUFFER, s);
        } else {
            const GLuint target = staging_texture(s.width, s.height, s.depth);
            attach(copy_from, GL_READ_FRAMEBUFFER, s);
            bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, target, s.depth);
            gl.BlitFramebuffer(0, 0, w * scale, h * scale, 0, 0, w, h, s.depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : GL_COLOR_BUFFER_BIT, s.depth ? GL_NEAREST : GL_LINEAR);
            bind_staging(copy_from, GL_READ_FRAMEBUFFER, target, s.depth);
        }
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(s.width) * s.height);
        gl.ReadPixels(0, 0, w, h, s.depth ? GL_DEPTH_STENCIL : GL_RGBA, s.depth ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_BYTE, pixels.data());
        ++stats.readbacks;
        if (s.depth) {
            Pica::encode_depth(pixels.data(), s.format, s.width, s.height, data);
        } else {
            Pica::encode_color(reinterpret_cast<const std::uint8_t*>(pixels.data()), s.format, s.width, s.height, data);
        }
        bound_key = {};
    }

    void flush(std::uint32_t address, std::uint32_t size) {
        std::vector<Surface*> found;
        for (auto& [key, s] : surfaces) {
            if (s.ahead && s.address < address + size && address < s.address + s.bytes) {
                found.push_back(&s);
            }
        }
        std::sort(found.begin(), found.end(), [](const Surface* a, const Surface* b) { return a->written < b->written; });
        for (Surface* s : found) {
            store(*s);
        }
        for (auto& [to, s] : shown) {
            if (s.ahead && to < address + size && address < to + s.bytes) {
                store_shown(to, s);
            }
        }
    }

    std::vector<std::uint32_t> read_shown(const Shown& s, int& width, int& height) {
        width = static_cast<int>(s.width) * scale;
        height = static_cast<int>(s.height) * scale;
        bind_staging(copy_from, GL_READ_FRAMEBUFFER, s.texture, false);
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        gl.ReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        ++stats.screen_reads;
        bound_key = {};
        return pixels;
    }

    // Something asked for a transfer's picture in memory after all.
    void store_shown(std::uint32_t to, Shown& s) {
        s.ahead = false;
        std::uint8_t* data = memory.span(to_virtual(to), s.bytes);
        if (data == nullptr) {
            return;
        }
        int width = 0;
        int height = 0;
        const std::vector<std::uint32_t> pixels = read_shown(s, width, height);
        const std::uint32_t bpp = s.bytes / (s.width * s.height);
        for (std::uint32_t y = 0; y < s.height; ++y) {
            for (std::uint32_t x = 0; x < s.width; ++x) {
                const std::uint32_t c = pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(scale) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x) * static_cast<std::size_t>(scale)];
                const std::uint32_t r = c & 0xFF, g = c >> 8 & 0xFF, b = c >> 16 & 0xFF, a = c >> 24;
                std::uint8_t* p = data + (static_cast<std::size_t>(y) * s.width + x) * bpp;
                switch (s.format) {
                case 0: p[0] = static_cast<std::uint8_t>(a); p[1] = static_cast<std::uint8_t>(b); p[2] = static_cast<std::uint8_t>(g); p[3] = static_cast<std::uint8_t>(r); break;
                case 1: p[0] = static_cast<std::uint8_t>(b); p[1] = static_cast<std::uint8_t>(g); p[2] = static_cast<std::uint8_t>(r); break;
                default: {
                    const std::uint32_t v = s.format == 2   ? (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
                                            : s.format == 3 ? (r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | a >> 7
                                                            : (r >> 4) << 12 | (g >> 4) << 8 | (b >> 4) << 4 | a >> 4;
                    p[0] = static_cast<std::uint8_t>(v);
                    p[1] = static_cast<std::uint8_t>(v >> 8);
                    break;
                }
                }
            }
        }
    }

    bool transfer(const Pica::Transfer& t) {
        if ((t.flags & 2) != 0 || t.in_width == 0 || t.in_height == 0 || t.out_width == 0 || t.out_height == 0) {
            return false; // into tiles: a texture being made, in memory
        }
        // The picture read is what fits the output: the input's size can run past the end of the buffer.
        const std::uint32_t halving = t.flags >> 24 & 3;
        const std::uint32_t columns = t.out_width * (halving != 0 ? 2 : 1);
        const std::uint32_t rows = t.out_height * (halving == 2 ? 2 : 1);
        const Surface* source = nullptr;
        std::uint32_t skipped_rows = 0;
        for (auto& [key, s] : surfaces) {
            if (s.depth || s.behind || s.written == 0 || s.width != t.in_width || t.from < s.address || t.from >= s.address + s.bytes) {
                continue;
            }
            const std::uint32_t tile_row = s.width * 8 * Pica::color_bytes(s.format);
            const std::uint32_t offset = t.from - s.address;
            if (offset % tile_row == 0 && offset / tile_row * 8 + rows <= s.height && (source == nullptr || s.written > source->written)) {
                source = &s;
                skipped_rows = offset / tile_row * 8;
            }
        }
        const std::uint32_t format = t.flags >> 12 & 7;
        const std::uint32_t bytes = t.out_width * t.out_height * (format == 0 ? 4u : format == 1 ? 3u : 2u);
        for (auto& [key, s] : surfaces) {
            if (s.address < t.to + bytes && t.to < s.address + s.bytes) {
                return false; // into a buffer it draws to
            }
        }
        if (source == nullptr) {
            return false;
        }
        for (auto it = shown.begin(); it != shown.end();) {
            const bool same = it->first == t.to && it->second.width == t.out_width && it->second.height == t.out_height;
            if (!same && it->first < t.to + bytes && t.to < it->first + it->second.bytes) {
                gl.DeleteTextures(1, &it->second.texture);
                it = shown.erase(it);
            } else {
                ++it;
            }
        }
        auto [it, fresh] = shown.try_emplace(t.to);
        Shown& s = it->second;
        if (fresh) {
            s.width = t.out_width;
            s.height = t.out_height;
            gl.GenTextures(1, &s.texture);
            gl.ActiveTexture(GL_TEXTURE5);
            gl.BindTexture(GL_TEXTURE_2D, s.texture);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(t.out_width) * scale, static_cast<GLsizei>(t.out_height) * scale, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            plain_filter();
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        }
        s.format = format;
        s.bytes = bytes;
        s.ahead = true;

        // Row r of the source is at height - 1 - r in its texture.
        const bool flip = (t.flags & 1) != 0;
        const auto top = static_cast<GLint>(source->height - skipped_rows) * scale;
        const GLint bottom = top - static_cast<GLint>(rows) * scale;
        attach(copy_from, GL_READ_FRAMEBUFFER, *source);
        bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, s.texture, false);
        gl.Disable(GL_SCISSOR_TEST);
        gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl.BlitFramebuffer(0, flip ? bottom : top, static_cast<GLint>(columns) * scale, flip ? top : bottom, 0, 0, static_cast<GLint>(t.out_width) * scale,
                           static_cast<GLint>(t.out_height) * scale, GL_COLOR_BUFFER_BIT, halving != 0 ? GL_LINEAR : GL_NEAREST);
        bound_key = {};
        return true;
    }

    void invalidate(std::uint32_t address, std::uint32_t size) {
        for (auto& [key, s] : surfaces) {
            if (s.address < address + size && address < s.address + s.bytes) {
                if (s.ahead && !(address <= s.address && s.address + s.bytes <= address + size)) {
                    store(s); // only part of it changes: the rest has to be there to come back
                    // Whatever was written over it lands on top of it again by the caller's order of events: a partial
                    // write of a target is rare enough to read back the old pixels with it.
                }
                s.ahead = false;
                s.behind = true;
            }
        }
        for (auto it = shown.begin(); it != shown.end();) {
            if (it->first < address + size && address < it->first + it->second.bytes) {
                gl.DeleteTextures(1, &it->second.texture);
                it = shown.erase(it);
            } else {
                ++it;
            }
        }
    }

    // The row a table's contents are in, written the first time they come.
    std::int32_t table_row(const void* data, int entries) {
        const std::uint64_t hash = XXH3_64bits(data, static_cast<std::size_t>(entries) * 8);
        auto [it, fresh] = table_slots.try_emplace(hash, 0);
        if (fresh) {
            if (next_table_row == kTableRows) { // full: draws to come load what they need again
                table_slots.clear();
                table_slots[hash] = 0;
                it = table_slots.find(hash);
                next_table_row = 0;
                current_rows.fill(-1);
            }
            it->second = next_table_row++;
            gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, it->second, entries, 1, GL_RG, GL_FLOAT, data);
        }
        return it->second;
    }

    Pica::TableRows capture(Pica::ProcTex& proc, Pica::LightTables& lights, Pica::FogTable& fog) {
        const bool any = lights.dirty != 0 || fog.dirty || (proc.dirty & 7) != 0 ||
                         std::find(current_rows.begin(), current_rows.end(), -1) != current_rows.end();
        if (any) {
            gl.ActiveTexture(GL_TEXTURE3);
            gl.BindTexture(GL_TEXTURE_2D, tables);
            for (int row = 0; row < 24; ++row) {
                if ((lights.dirty >> row & 1) != 0 || current_rows[static_cast<std::size_t>(row)] < 0) {
                    current_rows[static_cast<std::size_t>(row)] = table_row(lights.entries[static_cast<std::size_t>(row)].data(), 256);
                }
            }
            lights.dirty = 0;
            if (fog.dirty || current_rows[24] < 0) {
                current_rows[24] = table_row(fog.entries.data(), 128);
                fog.dirty = false;
            }
            for (std::size_t map = 0; map < 3; ++map) {
                if ((proc.dirty >> map & 1) != 0 || current_rows[25 + map] < 0) {
                    current_rows[25 + map] = table_row(proc.maps[map].data(), 128);
                }
            }
        }
        if ((proc.dirty & 8) != 0) {
            const std::uint64_t hash = XXH3_64bits(proc.colors.data(), sizeof proc.colors) ^ XXH3_64bits(proc.steps.data(), sizeof proc.steps) * 31;
            auto [it, fresh] = color_slots.try_emplace(hash, 0);
            if (fresh) {
                if (next_color_row == kColorRows) {
                    color_slots.clear();
                    color_slots[hash] = 0;
                    it = color_slots.find(hash);
                    next_color_row = 0;
                }
                it->second = next_color_row;
                next_color_row += 2;
                gl.ActiveTexture(GL_TEXTURE4);
                gl.BindTexture(GL_TEXTURE_2D, proc_colors);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, it->second, 256, 1, GL_RGBA, GL_FLOAT, proc.colors.data());
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, it->second + 1, 256, 1, GL_RGBA, GL_FLOAT, proc.steps.data());
            }
            current_colors = it->second;
        }
        proc.dirty = 0;
        Pica::TableRows out;
        out.rows = current_rows;
        out.colors = current_colors;
        return out;
    }

    // Binds a texture unit's picture. Returns false when it has none. `target` is the surface being drawn to.
    bool bind_texture(const Pica::DrawInput& input, std::uint32_t unit, const Surface& target) {
        const auto& regs = *input.regs;
        const std::uint32_t base = kTextureUnits[unit];
        const std::uint32_t height = regs[base + 1] & 0x7FF;
        const std::uint32_t width = regs[base + 1] >> 16 & 0x7FF;
        const std::uint32_t format = regs[unit == 0 ? base + 13 : base + 5] & 0xF;
        const std::uint32_t address = (regs[base + 4] & 0x0FFFFFFF) << 3;
        const std::uint32_t config = regs[base + 2];
        if (width == 0 || height == 0 || address == 0 || format >= 14) {
            return false;
        }
        const std::uint32_t lod = regs[base + 3];
        std::uint32_t levels = 1;
        GLuint texture = 0;

        // A buffer drawn to is sampled where it is.
        const Surface* drawn = nullptr;
        for (auto& [key, s] : surfaces) {
            if (!s.depth && s.address == address && s.width == width && s.height == height && s.format == format && !s.behind &&
                (drawn == nullptr || s.written > drawn->written)) {
                drawn = &s;
            }
        }
        if (drawn != nullptr && drawn->written != 0) {
            texture = drawn->texture;
            if (drawn == &target) { // drawing over itself: from a copy, as a texture and its target cannot be the same
                texture = feedback_copy(target);
            }
        } else {
            const std::uint32_t smallest = static_cast<std::uint32_t>(std::min(std::countr_zero(width), std::countr_zero(height)));
            levels = 1 + std::min({lod >> 16 & 0xF, smallest > 3 ? smallest - 3 : 0u, 11u});
            std::size_t bytes = 0;
            for (std::uint32_t level = 0; level < levels; ++level) {
                bytes += static_cast<std::size_t>(width >> level) * (height >> level) * Pica::texture_bits(format) / 8;
            }
            flush(address, static_cast<std::uint32_t>(bytes));
            const std::uint8_t* data = memory.span(to_virtual(address), bytes);
            if (data == nullptr) {
                return false;
            }
            texture = decoded(address, width, height, format, levels, data, bytes);
        }
        gl.ActiveTexture(GL_TEXTURE0 + unit);
        gl.BindTexture(GL_TEXTURE_2D, texture);

        const GLuint sampler = samplers_gl[unit];
        const bool mag_linear = (config & 2) != 0;
        const bool min_linear = (config & 4) != 0;
        const bool between = (config >> 24 & 1) != 0;
        GLint min_filter = min_linear ? GL_LINEAR : GL_NEAREST;
        if (levels > 1) {
            min_filter = min_linear ? (between ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST)
                                    : (between ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
        }
        gl.SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, min_filter);
        gl.SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, mag_linear ? GL_LINEAR : GL_NEAREST);
        gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, wrap_mode(config >> 12 & 7));
        gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, wrap_mode(config >> 8 & 7));
        const Float4 border = unpack(regs[base]);
        gl.SamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR, border.v);
        const float top = static_cast<float>(std::min(lod >> 16 & 0xF, levels - 1));
        gl.SamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, std::min(static_cast<float>(lod >> 24 & 0xF), top));
        gl.SamplerParameterf(sampler, GL_TEXTURE_MAX_LOD, top);
        gl.SamplerParameterf(sampler, GL_TEXTURE_LOD_BIAS, static_cast<float>(static_cast<std::int32_t>((lod & 0x1FFF) << 19) >> 19) / 256.0f);
        gl.BindSampler(unit, sampler);
        return true;
    }

    GLuint feedback_copy(const Surface& target) {
        auto [it, fresh] = feedback.try_emplace({target.width, target.height});
        if (fresh) {
            gl.GenTextures(1, &it->second);
            gl.ActiveTexture(GL_TEXTURE5);
            gl.BindTexture(GL_TEXTURE_2D, it->second);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(target.width) * scale, static_cast<GLsizei>(target.height) * scale, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            plain_filter();
        }
        const auto w = static_cast<GLint>(target.width) * scale;
        const auto h = static_cast<GLint>(target.height) * scale;
        attach(copy_from, GL_READ_FRAMEBUFFER, target);
        bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, it->second, false);
        gl.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        bound_key = {};
        return it->second;
    }

    GLuint decoded(std::uint32_t address, std::uint32_t width, std::uint32_t height, std::uint32_t format, std::uint32_t levels,
                   const std::uint8_t* data, std::size_t bytes) {
        auto [it, fresh] = textures.try_emplace(TextureKey{address, width, height, format, levels});
        Decoded& t = it->second;
        t.used = list;
        if (!fresh && t.checked == list) {
            return t.texture;
        }
        t.checked = list;
        const std::uint64_t hash = XXH3_64bits(data, bytes);
        if (!fresh && hash == t.hash) {
            return t.texture;
        }
        t.hash = hash;
        if (fresh) {
            gl.GenTextures(1, &t.texture);
        }
        gl.ActiveTexture(GL_TEXTURE5);
        gl.BindTexture(GL_TEXTURE_2D, t.texture);
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
        std::size_t at = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const std::uint32_t w = width >> level;
            const std::uint32_t h = height >> level;
            Pica::decode_texture(data + at, format, w, h, pixels.data());
            gl.TexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            ++stats.texture_uploads;
            stats.texture_pixels += w * h;
            at += static_cast<std::size_t>(w) * h * Pica::texture_bits(format) / 8;
        }
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(levels - 1));
        return t.texture;
    }

    void evict() {
        if (textures.size() < 3000) {
            return;
        }
        for (auto it = textures.begin(); it != textures.end();) {
            if (it->second.used + 2000 < list) {
                gl.DeleteTextures(1, &it->second.texture);
                it = textures.erase(it);
            } else {
                ++it;
            }
        }
    }

    void fill_block(const Pica::DrawInput& input, FragmentBlock& b, bool lit, const Pica::Lighting& lighting, std::uint32_t units_on) {
        const auto& regs = *input.regs;
        for (std::size_t i = 0; i < 6; ++i) {
            const std::uint32_t* r = &regs[kTevStages[i]];
            const std::uint32_t color_sources = r[0] & 0xFFF;
            const std::uint32_t alpha_sources = r[0] >> 16 & 0xFFF;
            std::int32_t alpha_operands = 0;
            for (std::uint32_t k = 0; k < 3; ++k) {
                alpha_operands |= static_cast<std::int32_t>(r[1] >> (12 + k * 4) & 7) << (k * 4);
            }
            const std::uint32_t color_operands = r[1] & 0xFFF;
            b.stage_sources[i] = {{static_cast<std::int32_t>(color_sources), static_cast<std::int32_t>(alpha_sources), static_cast<std::int32_t>(color_operands), alpha_operands}};
            const std::uint32_t color_op = r[2] & 15;
            const std::uint32_t alpha_op = r[2] >> 16 & 15;
            const auto scale_of = [](std::uint32_t raw) { return (raw & 3) == 1 ? 2.0f : (raw & 3) == 2 ? 4.0f : 1.0f; };
            const float color_scale = scale_of(r[4]);
            const float alpha_scale = scale_of(r[4] >> 16);
            const bool passthrough = color_op == 0 && alpha_op == 0 && (color_sources & 15) == 15 && (alpha_sources & 15) == 15 &&
                                     (color_operands & 15) == 0 && (alpha_operands & 15) == 0 && color_scale == 1 && alpha_scale == 1;
            b.stage_ops[i] = {{static_cast<std::int32_t>(color_op), static_cast<std::int32_t>(alpha_op), passthrough ? 1 : 0, 0}};
            b.stage_constant[i] = unpack(r[3]);
            b.stage_scale[i] = {{color_scale, alpha_scale, 0, 0}};
        }
        const std::uint32_t update = regs[kTevUpdateBuffer];
        for (std::uint32_t i = 0; i < 4; ++i) {
            b.update_color.v[i] = (update & (0x100u << i)) != 0;
            b.update_alpha.v[i] = (update & (0x1000u << i)) != 0;
        }
        b.buffer_color = unpack(regs[kTevBufferColor]);
        const std::uint32_t alpha = regs[kAlphaTest];
        b.test = {{static_cast<std::int32_t>(alpha & 1), static_cast<std::int32_t>(alpha >> 4 & 7), static_cast<std::int32_t>(alpha >> 8 & 0xFF), lit ? 1 : 0}};
        const bool proc = (regs[kTextureConfig] >> 10 & 1) != 0;
        b.modes = {{(update & 7) == 5, (update >> 16 & 1) != 0, (update & 7) == 7, proc ? static_cast<std::int32_t>(std::min<std::uint32_t>(regs[kTextureConfig] >> 8 & 3, 2)) : -1}};
        b.texturing = {{static_cast<std::int32_t>(units_on), (regs[kTextureConfig] >> 13 & 1) != 0, (regs[kTextureUnits[0] + 2] >> 28 & 7) == 3, (regs[kDepthMapEnable] & 1) == 0}};
        b.fog_color = {{static_cast<float>(regs[kFogColor] & 0xFF), static_cast<float>(regs[kFogColor] >> 8 & 0xFF), static_cast<float>(regs[kFogColor] >> 16 & 0xFF), 0}};
        b.depth = {{Pica::float24(regs[kDepthRange]), Pica::float24(regs[kDepthNear]), 0, 0}};
        if (lit) {
            const auto& l = lighting;
            b.light_config = {{static_cast<std::int32_t>(l.config), static_cast<std::int32_t>(l.light_count), static_cast<std::int32_t>(l.bump), static_cast<std::int32_t>(l.bump_unit)}};
            b.light_config2 = {{l.bump_rebuild ? 1 : 0,
                                (l.shadow ? 1 : 0) | (l.shadow_invert ? 2 : 0) | (l.shadow_primary ? 4 : 0) | (l.shadow_secondary ? 8 : 0) | (l.shadow_alpha ? 16 : 0),
                                static_cast<std::int32_t>(l.shadow_unit),
                                (l.fresnel_primary ? 1 : 0) | (l.fresnel_secondary ? 2 : 0) | (l.clamp_highlights ? 4 : 0)}};
            b.global_ambient = vec3(l.global_ambient);
            b.lookups[0] = lookup_block(l.distribution0);
            b.lookups[1] = lookup_block(l.distribution1);
            b.lookups[2] = lookup_block(l.fresnel);
            for (std::size_t i = 0; i < 3; ++i) {
                b.lookups[3 + i] = lookup_block(l.reflect[i]);
            }
            b.lookups[6] = lookup_block(l.spotlight);
            for (std::uint32_t i = 0; i < l.light_count; ++i) {
                const auto& s = l.lights[i];
                LightBlock& d = b.lights[i];
                d.specular0 = vec3(s.specular0);
                d.specular1 = vec3(s.specular1);
                d.diffuse = vec3(s.diffuse);
                d.ambient = vec3(s.ambient);
                d.position = vec3(s.position);
                d.direction = vec3(s.direction);
                d.spot = vec3(s.spot);
                d.distance = {{s.distance_bias, s.distance_scale, 0, 0}};
                d.flags = {{s.directional, s.two_sided, (s.geometric0 ? 1 : 0) | (s.geometric1 ? 2 : 0), (s.distance ? 1 : 0) | (s.spotlight ? 2 : 0) | (s.shadowed ? 4 : 0)}};
                d.number = {{static_cast<std::int32_t>(s.number), 0, 0, 0}};
            }
        }
        if (proc) {
            const std::uint32_t config = regs[0x0A8];
            const std::uint32_t noise_u = regs[0x0A9];
            const std::uint32_t noise_v = regs[0x0AA];
            const std::uint32_t frequency = regs[0x0AB];
            b.proc_config = {{static_cast<std::int32_t>(config), static_cast<std::int32_t>(regs[0x0AC]), static_cast<std::int32_t>(regs[0x0AD]), input.tables->colors}};
            b.proc_noise = {{Pica::ProcTex::half(static_cast<std::uint16_t>(frequency)), Pica::ProcTex::half(static_cast<std::uint16_t>(frequency >> 16)),
                             static_cast<float>(noise_u >> 16) / 4096.0f, static_cast<float>(noise_v >> 16) / 4096.0f}};
            const auto amplitude = [](std::uint32_t word) { return static_cast<float>(static_cast<std::int16_t>(word)) / 4095.0f; };
            b.proc_amplitude = {{amplitude(noise_u), amplitude(noise_v), 0, 0}};
        }
        for (std::size_t i = 0; i < kTables; ++i) {
            b.table_rows[i / 4].v[i % 4] = input.tables->rows[i];
        }
    }

    void draw(const Pica::DrawInput& input) {
        const auto& regs = *input.regs;
        const auto signed10 = [](std::uint32_t v) { return static_cast<float>(static_cast<std::int32_t>((v & 0x3FF) << 22) >> 22); };
        const float vx = signed10(regs[kViewportXy]);
        const float vy = signed10(regs[kViewportXy] >> 16);
        const float vw = Pica::float24(regs[kViewportWidth]) * 2;
        const float vh = Pica::float24(regs[kViewportHeight]) * 2;
        if (!(vw > 0) || !(vh > 0)) {
            return;
        }

        // The triangles, as a list: strips and fans do not survive the quaternions below.
        const std::uint32_t topology = input.list ? 0 : regs[kPrimitiveConfig] >> 8 & 3;
        const auto& order = *input.order;
        indices.clear();
        const auto count = order.size();
        if (topology == 1 || topology == 2) {
            indices.resize(count >= 3 ? (count - 2) * 3 : 0);
            std::uint32_t* out = indices.data();
            for (std::size_t i = 2; i < count; ++i, out += 3) {
                if (topology == 2) { // a fan
                    out[0] = order[0];
                    out[1] = order[i - 1];
                } else { // a strip, every other triangle turned so that all face the same way
                    out[0] = order[i % 2 == 0 ? i - 2 : i - 1];
                    out[1] = order[i % 2 == 0 ? i - 1 : i - 2];
                }
                out[2] = order[i];
            }
        } else {
            indices.assign(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(count / 3 * 3));
        }
        if (indices.empty()) {
            return;
        }

        const std::uint32_t dimensions = regs[kDimensions];
        const int right = static_cast<int>(std::lround(vx + vw));
        const int top = static_cast<int>(std::lround(vy + vh));
        const std::uint32_t buffer_width = std::max<std::uint32_t>(dimensions & 0x7FF, static_cast<std::uint32_t>(std::max(right, 1)));
        const std::uint32_t buffer_height = std::max<std::uint32_t>((dimensions >> 12 & 0x3FF) + 1, static_cast<std::uint32_t>(std::max(top, 1)));
        const bool flip = (dimensions >> 24 & 1) == 0;

        Surface& color = surface((regs[kColorAddress] & 0x0FFFFFFF) << 3, buffer_width, buffer_height, regs[kColorFormat] >> 16 & 7, false);

        const std::uint32_t mask = regs[kDepthColorMask];
        const bool writable = regs[kDepthWrite] != 0;
        const std::uint32_t depth_format = regs[kDepthFormat] & 3;
        const bool depth_test = (mask & 1) != 0;
        const bool depth_writes = writable && (mask >> 12 & 1) != 0;
        const std::uint32_t test = regs[kStencilTest];
        const std::uint32_t ops = regs[kStencilOp];
        const bool stencil_test = depth_format == 3 && (test & 1) != 0;
        const bool stencil = depth_format == 3 && (stencil_test || (writable && (test >> 8 & 0xFF) != 0 && (ops & 0x777) != 0));
        Surface* depth = nullptr;
        if (depth_test || depth_writes || stencil) {
            depth = &surface((regs[kDepthAddress] & 0x0FFFFFFF) << 3, buffer_width, buffer_height, depth_format, true);
        }
        if (color.behind) {
            load(color);
        }
        if (depth != nullptr && depth->behind) {
            load(*depth);
        }

        // Textures first: a copy of the target goes through framebuffers of its own.
        std::uint32_t units_on = 0;
        for (std::uint32_t unit = 0; unit < 3; ++unit) {
            if ((regs[kTextureConfig] >> unit & 1) != 0 && bind_texture(input, unit, color)) {
                units_on |= 1u << unit;
            } else {
                gl.ActiveTexture(GL_TEXTURE0 + unit);
                gl.BindTexture(GL_TEXTURE_2D, blank);
                gl.BindSampler(unit, 0);
            }
        }

        bool reads_lighting = false;
        for (std::size_t i = 0; i < 6; ++i) {
            const std::uint32_t sources = regs[kTevStages[i]];
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::uint32_t c = sources >> (k * 4) & 15;
                const std::uint32_t a = sources >> (16 + k * 4) & 15;
                reads_lighting = reads_lighting || c == 1 || c == 2 || a == 1 || a == 2;
            }
        }
        const bool lit = reads_lighting && lighting.read(regs);

        // A surface's quaternions have to be on one side within a triangle, or they interpolate the long way round.
        const std::vector<Pica::Vertex>* vertices = input.vertices;
        if (lit) {
            bool opposed = false;
            const auto along = [&](std::uint32_t a, std::uint32_t b) {
                const auto& p = (*vertices)[a].quaternion;
                const auto& q = (*vertices)[b].quaternion;
                return p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3];
            };
            for (std::size_t i = 0; i + 2 < indices.size() && !opposed; i += 3) {
                opposed = along(indices[i], indices[i + 1]) < 0 || along(indices[i], indices[i + 2]) < 0;
            }
            if (opposed) {
                turned = *input.vertices;
                const std::size_t triangles = indices.size();
                for (std::size_t i = 0; i + 2 < triangles; i += 3) {
                    for (std::size_t k = 1; k < 3; ++k) {
                        if (along(indices[i], indices[i + k]) < 0) {
                            Pica::Vertex v = (*input.vertices)[indices[i + k]];
                            for (float& c : v.quaternion) {
                                c = -c;
                            }
                            indices[i + k] = static_cast<std::uint32_t>(turned.size());
                            turned.push_back(v);
                        }
                    }
                }
                vertices = &turned;
            }
        }

        // Where it is drawn.
        const std::tuple<GLuint, GLuint> key{color.texture, depth != nullptr ? depth->texture : 0};
        if (bound_key != key) {
            auto [it, fresh] = framebuffers.try_emplace(key);
            if (fresh) {
                gl.GenFramebuffers(1, &it->second);
                gl.BindFramebuffer(GL_FRAMEBUFFER, it->second);
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color.texture, 0);
                if (depth != nullptr) {
                    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth->texture, 0);
                }
            }
            gl.BindFramebuffer(GL_FRAMEBUFFER, it->second);
            bound_key = key;
            ++stats.framebuffer_switches;
        }
        const int y0 = flip ? static_cast<int>(buffer_height) - static_cast<int>(std::lround(vy + vh)) : static_cast<int>(std::lround(vy));
        gl.Viewport(static_cast<GLint>(std::lround(vx)) * scale, y0 * scale, static_cast<GLsizei>(std::lround(vw)) * scale, static_cast<GLsizei>(std::lround(vh)) * scale);
        // What happens around the shader.
        const std::uint32_t cull = regs[kFaceCulling] & 3;
        if (cull == 1 || cull == 2) {
            gl.Enable(GL_CULL_FACE);
            gl.FrontFace(GL_CCW);
            gl.CullFace((cull == 1) != flip ? GL_FRONT : GL_BACK);
        } else {
            gl.Disable(GL_CULL_FACE);
        }
        const bool color_on = regs[kColorWrite] != 0;
        const std::uint32_t color_mask = mask >> 8;
        gl.ColorMask(color_on && (color_mask & 1) != 0, color_on && (color_mask & 2) != 0, color_on && (color_mask & 4) != 0, color_on && (color_mask & 8) != 0);
        if (depth != nullptr) {
            gl.Enable(GL_DEPTH_TEST);
            gl.DepthFunc(depth_test ? compare_function(mask >> 4 & 7) : GL_ALWAYS);
            gl.DepthMask(depth_writes);
        } else {
            gl.Disable(GL_DEPTH_TEST);
        }
        if (depth != nullptr && stencil) {
            gl.Enable(GL_STENCIL_TEST);
            gl.StencilFunc(stencil_test ? compare_function(test >> 4 & 7) : GL_ALWAYS, static_cast<GLint>(test >> 16 & 0xFF), test >> 24 & 0xFF);
            gl.StencilOp(stencil_op(ops), stencil_op(ops >> 4), stencil_op(ops >> 8));
            gl.StencilMask(writable ? test >> 8 & 0xFF : 0);
        } else {
            gl.Disable(GL_STENCIL_TEST);
        }
        const std::uint32_t logic = regs[kLogicOp] & 15;
        if ((regs[kColorOperation] & 0x100) != 0) {
            const std::uint32_t blend = regs[kBlendFunc];
            gl.Disable(GL_COLOR_LOGIC_OP);
            gl.Enable(GL_BLEND);
            gl.BlendEquationSeparate(blend_equation(blend), blend_equation(blend >> 8));
            gl.BlendFuncSeparate(blend_factor(blend >> 16), blend_factor(blend >> 20), blend_factor(blend >> 24), blend_factor(blend >> 28));
            const Float4 constant = unpack(regs[kBlendColor]);
            gl.BlendColor(constant.v[0], constant.v[1], constant.v[2], constant.v[3]);
        } else {
            gl.Disable(GL_BLEND);
            if (logic != 3) {
                gl.Enable(GL_COLOR_LOGIC_OP);
                gl.LogicOp(logic_op(logic));
            } else {
                gl.Disable(GL_COLOR_LOGIC_OP);
            }
        }

        // The shader's values.
        std::memset(&block, 0, sizeof block);
        fill_block(input, block, lit, lighting, units_on);
        const Variant variant = variant_for(block);
        if (variant.program != used_program) {
            gl.UseProgram(variant.program);
            used_program = variant.program;
        }
        gl.Uniform1f(variant.flip, flip ? -1.0f : 1.0f);
        if (uniform_at + uniform_stride > kUniformRing) {
            gl.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
            gl.BufferData(GL_UNIFORM_BUFFER, kUniformRing, nullptr, GL_STREAM_DRAW);
            uniform_at = 0;
        }
        gl.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
        gl.BufferSubData(GL_UNIFORM_BUFFER, static_cast<GLintptr>(uniform_at), sizeof block, &block);
        gl.BindBufferRange(GL_UNIFORM_BUFFER, 0, uniform_buffer, static_cast<GLintptr>(uniform_at), sizeof block);
        uniform_at += uniform_stride;

        // The vertices.
        const std::size_t vertex_bytes = vertices->size() * sizeof(Pica::Vertex);
        const std::size_t index_bytes = indices.size() * sizeof(std::uint32_t);
        if (vertex_bytes > kVertexRing || index_bytes > kIndexRing) {
            return;
        }
        if (vertex_at + vertex_bytes > kVertexRing) {
            gl.BufferData(GL_ARRAY_BUFFER, kVertexRing, nullptr, GL_STREAM_DRAW);
            vertex_at = 0;
        }
        if (index_at + index_bytes > kIndexRing) {
            gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, kIndexRing, nullptr, GL_STREAM_DRAW);
            index_at = 0;
        }
        gl.BufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(vertex_at), static_cast<GLsizeiptr>(vertex_bytes), vertices->data());
        gl.BufferSubData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLintptr>(index_at), static_cast<GLsizeiptr>(index_bytes), indices.data());
        ++stats.draws;
        gl.DrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(indices.size()), GL_UNSIGNED_INT, reinterpret_cast<const void*>(index_at),
                                  static_cast<GLint>(vertex_at / sizeof(Pica::Vertex)));
        vertex_at += (vertex_bytes + sizeof(Pica::Vertex) - 1) / sizeof(Pica::Vertex) * sizeof(Pica::Vertex);
        index_at += index_bytes;

        ++clock;
        if (color_on && color_mask != 0) {
            color.written = clock;
            color.ahead = true;
        }
        if (depth != nullptr && (depth_writes || stencil)) {
            depth->written = clock;
            depth->ahead = true;
        }
    }

    void draw_screen(const PicaGl::Screen& screen, float left, float bottom, float right, float top) {
        const auto found = shown.find(screen.physical);
        const bool turned = found != shown.end();
        if (turned) {
            gl.BindTexture(GL_TEXTURE_2D, found->second.texture);
        } else if (screen.rgb != nullptr) {
            gl.BindTexture(GL_TEXTURE_2D, picture);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, screen.width, screen.height, 0, GL_RGB, GL_UNSIGNED_BYTE, screen.rgb);
            plain_filter();
        } else {
            return;
        }
        gl.Uniform1i(turned_location, turned ? 1 : 0);
        gl.Uniform4f(rect_location, left, bottom, right, top);
        gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // How long the graphics card took for each frame's work, measured by queries read a few frames later (developers).
    std::array<GLuint, 8> timers{};
    unsigned timer_at = 0;
    bool timing = false;
    void time_frame(bool presenting) {
        if (timers[0] == 0) {
            gl.GenQueries(static_cast<GLsizei>(timers.size()), timers.data());
        }
        if (timing) {
            gl.EndQuery(GL_TIME_ELAPSED);
        }
        const GLuint next = timers[timer_at % timers.size()];
        if (timer_at >= timers.size()) { // the query this one replaces is old enough to be ready
            GLuint64 ns = 0;
            gl.GetQueryObjectui64v(next, GL_QUERY_RESULT, &ns);
            (timer_at % 2 == 0 ? stats.gpu_present_ns : stats.gpu_scene_ns) += ns;
        }
        gl.BeginQuery(GL_TIME_ELAPSED, next);
        timing = true;
        ++timer_at;
        (void)presenting;
    }

    void present(const PicaGl::Screen& top, const PicaGl::Screen& bottom, const ScreenPlacement& placement) {
        if (timers_on) time_frame(true); // the scene's queries end, the present's begin
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        bound_key = {};
        int window_width = 0;
        int window_height = 0;
        SDL_GetWindowSizeInPixels(window, &window_width, &window_height);
        gl.Viewport(0, 0, window_width, window_height);
        gl.Disable(GL_DEPTH_TEST);
        gl.Disable(GL_STENCIL_TEST);
        gl.Disable(GL_BLEND);
        gl.Disable(GL_CULL_FACE);
        gl.Disable(GL_COLOR_LOGIC_OP);
        gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl.ClearColor(0, 0, 0, 1);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindSampler(0, 0);
        gl.UseProgram(present_program);
        used_program = 0;
        // From fractions of the window, top left first, to OpenGL's -1 to 1 from the bottom left.
        const auto show = [&](const PicaGl::Screen& screen, const ScreenRect& r) {
            if (r.shown) {
                draw_screen(screen, r.x0 * 2 - 1, 1 - r.y1 * 2, r.x1 * 2 - 1, 1 - r.y0 * 2);
            }
        };
        if (placement.bottom_first) {
            show(bottom, placement.bottom);
            show(top, placement.top);
        } else {
            show(top, placement.top);
            show(bottom, placement.bottom);
        }
        if (timers_on) time_frame(false); // the present's end, the next scene's begin
        if (!window_dump.empty()) {
            std::vector<std::uint8_t> pixels(static_cast<std::size_t>(window_width) * static_cast<std::size_t>(window_height) * 3);
            gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
            gl.ReadBuffer(GL_BACK);
            gl.ReadPixels(0, 0, window_width, window_height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
            if (FILE* out = std::fopen(window_dump.c_str(), "wb")) {
                std::fprintf(out, "P6\n%d %d\n255\n", window_width, window_height);
                for (int y = window_height - 1; y >= 0; --y) {
                    std::fwrite(pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(window_width) * 3, 1, static_cast<std::size_t>(window_width) * 3, out);
                }
                std::fclose(out);
            }
            window_dump.clear();
        }
        SDL_GL_SwapWindow(window);
    }

    std::vector<std::uint8_t> read_screen(std::uint32_t physical, int& width, int& height) {
        std::vector<std::uint8_t> rgb;
        const auto found = shown.find(physical);
        if (found == shown.end()) {
            return rgb;
        }
        int columns = 0;
        int rows = 0;
        const std::vector<std::uint32_t> pixels = read_shown(found->second, columns, rows);
        width = rows; // turned a quarter: its rows are the screen's columns, the bottom of the screen first in each
        height = columns;
        rgb.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const std::uint32_t c = pixels[static_cast<std::size_t>(x) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(columns - 1 - y)];
                std::uint8_t* p = rgb.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 3;
                p[0] = static_cast<std::uint8_t>(c);
                p[1] = static_cast<std::uint8_t>(c >> 8);
                p[2] = static_cast<std::uint8_t>(c >> 16);
            }
        }
        return rgb;
    }

    static std::array<std::int32_t, kTables> make_rows() {
        std::array<std::int32_t, kTables> rows;
        rows.fill(-1);
        return rows;
    }

    static constexpr std::size_t kVertexRing = 64u << 20;
    static constexpr std::size_t kIndexRing = 16u << 20;
    static constexpr std::size_t kUniformRing = 8u << 20;

    SDL_Window* window;
    SDL_GLContext context{};
    GuestMemory& memory;
    std::function<std::uint32_t(std::uint32_t)> to_virtual;
    int scale;
    Gl gl;

    GLuint program{}, present_program{}, vao{}, vertex_buffer{}, index_buffer{}, uniform_buffer{}, tables{}, proc_colors{}, blank{}, picture{};
    GLuint copy_from{}, copy_to{};
    GLint flip_location{}, rect_location{}, turned_location{};
    struct {
        unsigned draws, surface_uploads, readbacks, screen_reads, texture_uploads, framebuffer_switches;
        std::size_t texture_pixels;
        std::uint64_t gpu_scene_ns, gpu_present_ns;
    } stats{};
    bool timers_on = std::getenv("MHF_GL_STATS") != nullptr;
    std::string window_dump;
    std::unordered_map<std::uint64_t, Variant> variants;
    VariantKey last_key{};
    Variant last_variant{};
    bool variants_off{};
    GLuint used_program{}; // the fragment program bound last, so a draw with the same one binds nothing
    std::array<GLuint, 3> samplers_gl{};
    std::size_t uniform_stride{}, uniform_at{}, vertex_at{}, index_at{};
    std::map<SurfaceKey, Surface> surfaces;
    std::map<TextureKey, Decoded> textures;
    std::map<std::uint32_t, Shown> shown;
    std::unordered_map<std::uint64_t, std::int32_t> table_slots;
    std::unordered_map<std::uint64_t, std::int32_t> color_slots;
    std::array<std::int32_t, kTables> current_rows = make_rows();
    std::int32_t next_table_row{};
    std::int32_t next_color_row{};
    std::int32_t current_colors{};
    std::map<std::tuple<GLuint, GLuint>, GLuint> framebuffers;
    std::map<std::tuple<std::uint32_t, std::uint32_t, bool>, GLuint> staging;
    std::map<std::tuple<std::uint32_t, std::uint32_t>, GLuint> feedback;
    std::tuple<GLuint, GLuint> bound_key{};
    std::vector<std::uint32_t> indices;
    std::vector<Pica::Vertex> turned;
    Pica::Lighting lighting{};
    FragmentBlock block{};
    std::uint64_t list{1};
    std::uint64_t clock{};
};

PicaGl::PicaGl(void* window, GuestMemory& memory, std::function<std::uint32_t(std::uint32_t)> to_virtual, int scale)
    : impl_(std::make_unique<Impl>(window, memory, std::move(to_virtual), scale)) {}

PicaGl::~PicaGl() = default;

void PicaGl::begin_list() {
    ++impl_->list;
    impl_->evict();
}

Pica::TableRows PicaGl::capture(Pica::ProcTex& proctex, Pica::LightTables& lights, Pica::FogTable& fog) { return impl_->capture(proctex, lights, fog); }

void PicaGl::draw(const Pica::DrawInput& input) { impl_->draw(input); }

void PicaGl::flush(std::uint32_t physical, std::uint32_t size) { impl_->flush(physical, size); }

void PicaGl::invalidate(std::uint32_t physical, std::uint32_t size) { impl_->invalidate(physical, size); }

bool PicaGl::transfer(const Pica::Transfer& transfer) { return impl_->transfer(transfer); }

bool PicaGl::shows(std::uint32_t physical) const { return impl_->shown.find(physical) != impl_->shown.end(); }

void PicaGl::present(const Screen& top, const Screen& bottom, const ScreenPlacement& placement) { impl_->present(top, bottom, placement); }

void PicaGl::dump_window(const std::string& path) { impl_->window_dump = path; }

std::string PicaGl::take_stats() {
    auto& s = impl_->stats;
    char text[256];
    std::snprintf(text, sizeof text, "draws %u, framebuffers %u, textures %u (%zu kpixels), surfaces in %u, back %u, screens read %u, variants %zu, gpu ms per frame: scene %.2f present %.2f",
                  s.draws, s.framebuffer_switches, s.texture_uploads, s.texture_pixels / 1000, s.surface_uploads, s.readbacks, s.screen_reads, impl_->variants.size(),
                  static_cast<double>(s.gpu_scene_ns) / 120e6, static_cast<double>(s.gpu_present_ns) / 120e6);
    s = {};
    return text;
}

std::vector<std::uint8_t> PicaGl::read_screen(std::uint32_t physical, int& width, int& height) { return impl_->read_screen(physical, width, height); }

} // namespace mhf::ctr
