// The PICA200's fill stage on OpenGL 3.3. See pica_gl.hpp and docs/15-mh4u-plan.md (G2).
//
// Every buffer the title draws to gets a texture, `scale` times its size. Rows go bottom first in these textures and in
// the ones decoded from guest memory, so a coordinate means the same in both and a target can be sampled as a texture.
// Targets that overlap in guest memory do not see each other: titles reuse the same memory for short-lived buffers, and
// what a target held only reaches memory when a read of that memory asks for it, the newest one last.

#include "pica_gl.hpp"

#include "between.hpp"
#include "guest_memory.hpp"
#include "host/cores.hpp"
#include "pica_gl_shaders.hpp"
#include "shader_builder.hpp"
#include "work_thread.hpp"

#include <SDL3/SDL.h>
#if defined(MHF_GLES)
#include <GLES3/gl32.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL_opengl.h>
#endif

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <unordered_map>
#include <optional>
#include <unordered_set>
#include <vector>

namespace mhf::ctr {

namespace {

#define MHF_GL_FUNCTIONS(X)                                                                                                 \
    X(ActiveTexture) X(AttachShader) X(BindBuffer) X(BindBufferRange) X(BindFramebuffer) X(BindSampler) X(BindTexture)      \
    X(BindVertexArray) X(BlendColor) X(BlendEquationSeparate) X(BlendFuncSeparate) X(BlitFramebuffer) X(BufferData)         \
    X(BufferSubData) X(CheckFramebufferStatus) X(Clear) X(ClearColor) X(ClearStencil) X(ColorMask) X(CompileShader) X(CreateProgram)        \
    X(CreateShader) X(CullFace) X(DeleteFramebuffers) X(DeleteProgram) X(DeleteShader) X(DeleteTextures) X(DepthFunc)       \
    X(DepthMask) X(Disable) X(DrawArrays) X(DrawElements) X(Enable) X(EnableVertexAttribArray)                    \
    X(FramebufferTexture2D) X(FrontFace) X(GenBuffers) X(GenFramebuffers) X(GenSamplers) X(GenTextures) X(GenVertexArrays)  \
    X(GetIntegerv) X(GetProgramInfoLog) X(GetProgramiv) X(GetShaderInfoLog) X(GetShaderiv) X(GetString)                     \
    X(GetStringi) X(GetUniformBlockIndex) X(GetUniformLocation) X(LinkProgram) X(PixelStorei) X(ReadBuffer) X(ReadPixels)      \
    X(SamplerParameterf) X(SamplerParameterfv) X(SamplerParameteri) X(ShaderSource) X(StencilFunc) X(StencilMask)           \
    X(StencilOp) X(TexImage2D) X(TexParameteri) X(TexSubImage2D) X(Uniform1f) X(Uniform1i) X(Uniform4f) X(UniformBlockBinding)           \
    X(UseProgram) X(VertexAttribPointer) X(Viewport) X(GenQueries) X(BeginQuery) X(EndQuery)                              \
    X(GenerateMipmap) X(CompressedTexImage2D) X(MapBufferRange) X(UnmapBuffer) X(FenceSync)            \
    X(ClientWaitSync) X(DeleteSync)

// What only the desktop's OpenGL has.
#define MHF_GL_DESKTOP_FUNCTIONS(X) X(ClearDepth) X(DrawElementsBaseVertex) X(LogicOp) X(GetQueryObjectui64v) X(QueryCounter)

#if defined(MHF_GLES)
// OpenGL ES 3.0 and what of its extensions a device has (start()).
constexpr const char* kOpenGl = "OpenGL ES 3.0";
#ifndef APIENTRY
#define APIENTRY GL_APIENTRY
#endif
constexpr GLenum GL_COLOR_LOGIC_OP = 0x0BF2;
constexpr GLenum GL_TIME_ELAPSED = 0x88BF;
constexpr GLenum GL_TIMESTAMP = 0x8E28;
constexpr GLbitfield GL_MAP_PERSISTENT_BIT = 0x0040;
constexpr GLbitfield GL_MAP_COHERENT_BIT = 0x0080;
#else
constexpr const char* kOpenGl = "OpenGL 3.3";
#endif

struct Gl {
#define X(name) decltype(&::gl##name) name{};
    MHF_GL_FUNCTIONS(X)
#if defined(MHF_GLES)
    X(ClearDepthf)
    // OpenGL ES has no logic operations nor times on the graphics card: a draw that asks for one is drawn without.
    void ClearDepth(double depth) const { ClearDepthf(static_cast<GLfloat>(depth)); }
    void LogicOp(GLenum) const {}
    void QueryCounter(GLuint, GLenum) const {}
    void GetQueryObjectui64v(GLuint, GLenum, GLuint64* value) const { *value = 0; }
#else
    MHF_GL_DESKTOP_FUNCTIONS(X)
#endif
#undef X
};

// Bytes a pixel takes in memory for the formats used here, rows packed one byte apart.
std::size_t pixel_bytes(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_INT_24_8) return 4;
    const std::size_t channels = format == GL_RGBA ? 4 : format == GL_RGB ? 3 : format == GL_RG ? 2 : 1;
    return channels * (type == GL_FLOAT ? 4 : 1);
}

// The main thread's OpenGL calls, recorded for the thread that owns the context (work_thread.hpp), with the same names
// and arguments as Gl's. Data a call reads is copied as it is recorded; names come from batches made ahead.
struct Deferred {
    const Gl* gl{};
    WorkThread* work{};
    std::vector<GLuint> texture_names;
    std::vector<GLuint> framebuffer_names;

    // While a picture's work is held to be played more than once (WorkThread::hold), what it sends to the graphics card goes
    // with the first pass: later ones find it there. A texture sent twice in one picture would be the second from its
    // start: that picture is not held any longer. `each_time` is for what goes through a texture others use as well.
    bool each_time = false;
    std::unordered_set<std::uint64_t> sent;
    GLuint bound = 0; // the texture bound last, whatever the unit
    [[nodiscard]] WorkThread::When once() const { return each_time ? WorkThread::When::Every : WorkThread::When::First; }
    void uploads(GLint level, GLint row) {
        if (!work->holding() || each_time) return;
        if (!sent.insert(static_cast<std::uint64_t>(bound) << 32 | static_cast<std::uint64_t>(level) << 24 | static_cast<std::uint64_t>(row)).second) work->run_held();
    }

#define MHF_GL_VALUE_CALLS(X)                                                                                               \
    X(BindBuffer) X(BindBufferRange) X(BindFramebuffer) X(BlitFramebuffer) X(Clear) X(ClearColor) X(ClearDepth) X(ClearStencil)                            \
    X(FramebufferTexture2D) X(TexParameteri) X(Uniform1f) X(UseProgram) X(QueryCounter)
#define X(name)                                                                                                             \
    template <class... A>                                                                                                   \
    void name(A... a) {                                                                                                     \
        const Gl* g = gl;                                                                                                   \
        work->post([g, a...] { g->name(a...); });                                                                           \
    }
    MHF_GL_VALUE_CALLS(X)
#undef X
    void GenerateMipmap(GLenum target) {
        const Gl* g = gl;
        work->post([g, target] { g->GenerateMipmap(target); }, once());
    }

    // State calls are sent only when they change something: a draw sets all of its state, most of it as the draw before
    // left it, and the driver's own thread pays for every call (a village frame asked for some 25000). What was asked
    // for is kept per call and per key (the capability, the texture unit, the sampler and its parameter); forget()
    // clears it where the context's thread sets state of its own (present_now).
    enum Call : std::uint64_t { kEnabled = 1, kActive, kTexture, kSampler, kSamplerValue, kBlendColor, kBlendEquation, kBlendFunc,
                                kColorMask, kCullFace, kDepthFunc, kDepthMask, kFrontFace, kLogicOp, kStencilFunc, kStencilMask,
                                kStencilOp, kViewport };
    using Values = std::array<std::uint64_t, 4>;
    std::unordered_map<std::uint64_t, Values> known;
    GLenum active{}; // the texture unit last made active, 0 when not known

    template <class T>
    static std::uint64_t bits(T v) {
        if constexpr (std::is_floating_point_v<T>) {
            return std::bit_cast<std::uint32_t>(static_cast<float>(v));
        } else {
            return static_cast<std::uint64_t>(v);
        }
    }
    template <class... A>
    bool unchanged(Call call, std::uint64_t key, A... a) {
        Values v{};
        std::size_t i = 0;
        ((v[i++] = bits(a)), ...);
        const auto [it, added] = known.try_emplace(static_cast<std::uint64_t>(call) << 56 | key, v);
        if (!added && it->second == v) return true;
        it->second = v;
        return false;
    }
    void forget() {
        known.clear();
        active = 0;
    }

#define MHF_GL_SEND(name, ...)                                                                                              \
    do {                                                                                                                    \
        const Gl* g = gl;                                                                                                   \
        work->post([g, __VA_ARGS__] { g->name(__VA_ARGS__); });                                                             \
    } while (false)
    void Enable(GLenum cap) {
#if defined(MHF_GLES)
        if (cap == GL_COLOR_LOGIC_OP) return;
#endif
        if (!unchanged(kEnabled, cap, 1)) MHF_GL_SEND(Enable, cap);
    }
    void Disable(GLenum cap) {
#if defined(MHF_GLES)
        if (cap == GL_COLOR_LOGIC_OP) return;
#endif
        if (!unchanged(kEnabled, cap, 0)) MHF_GL_SEND(Disable, cap);
    }
    void ActiveTexture(GLenum unit) {
        if (unit == active) return;
        active = unit;
        MHF_GL_SEND(ActiveTexture, unit);
    }
    void BindTexture(GLenum target, GLuint texture) {
        bound = texture;
        if (active != 0 && unchanged(kTexture, static_cast<std::uint64_t>(active) << 16 | target, texture)) return;
        MHF_GL_SEND(BindTexture, target, texture);
    }
    void BindSampler(GLuint unit, GLuint sampler) {
        if (!unchanged(kSampler, unit, sampler)) MHF_GL_SEND(BindSampler, unit, sampler);
    }
    void SamplerParameteri(GLuint sampler, GLenum name, GLint value) {
        if (!unchanged(kSamplerValue, static_cast<std::uint64_t>(sampler) << 16 | name, value)) MHF_GL_SEND(SamplerParameteri, sampler, name, value);
    }
    void SamplerParameterf(GLuint sampler, GLenum name, GLfloat value) {
        if (!unchanged(kSamplerValue, static_cast<std::uint64_t>(sampler) << 16 | name, value)) MHF_GL_SEND(SamplerParameterf, sampler, name, value);
    }
    void SamplerParameterfv(GLuint sampler, GLenum name, const GLfloat* values) {
        if (unchanged(kSamplerValue, static_cast<std::uint64_t>(sampler) << 16 | name, values[0], values[1], values[2], values[3])) return;
        const Gl* g = gl;
        const GLfloat* v = work->copy(values, 4);
        work->post([g, sampler, name, v] { g->SamplerParameterfv(sampler, name, v); });
    }
    void BlendColor(GLfloat r, GLfloat gr, GLfloat b, GLfloat a) {
        if (!unchanged(kBlendColor, 0, r, gr, b, a)) MHF_GL_SEND(BlendColor, r, gr, b, a);
    }
    void BlendEquationSeparate(GLenum rgb, GLenum alpha) {
        if (!unchanged(kBlendEquation, 0, rgb, alpha)) MHF_GL_SEND(BlendEquationSeparate, rgb, alpha);
    }
    void BlendFuncSeparate(GLenum sr, GLenum dr, GLenum sa, GLenum da) {
        if (!unchanged(kBlendFunc, 0, sr, dr, sa, da)) MHF_GL_SEND(BlendFuncSeparate, sr, dr, sa, da);
    }
    void ColorMask(GLboolean r, GLboolean gr, GLboolean b, GLboolean a) {
        if (!unchanged(kColorMask, 0, r, gr, b, a)) MHF_GL_SEND(ColorMask, r, gr, b, a);
    }
    void CullFace(GLenum mode) {
        if (!unchanged(kCullFace, 0, mode)) MHF_GL_SEND(CullFace, mode);
    }
    void DepthFunc(GLenum func) {
        if (!unchanged(kDepthFunc, 0, func)) MHF_GL_SEND(DepthFunc, func);
    }
    void DepthMask(GLboolean on) {
        if (!unchanged(kDepthMask, 0, on)) MHF_GL_SEND(DepthMask, on);
    }
    void FrontFace(GLenum mode) {
        if (!unchanged(kFrontFace, 0, mode)) MHF_GL_SEND(FrontFace, mode);
    }
    void LogicOp(GLenum op) {
        if (!unchanged(kLogicOp, 0, op)) MHF_GL_SEND(LogicOp, op);
    }
    void StencilFunc(GLenum func, GLint ref, GLuint mask) {
        if (!unchanged(kStencilFunc, 0, func, ref, mask)) MHF_GL_SEND(StencilFunc, func, ref, mask);
    }
    void StencilMask(GLuint mask) {
        if (!unchanged(kStencilMask, 0, mask)) MHF_GL_SEND(StencilMask, mask);
    }
    void StencilOp(GLenum fail, GLenum depth_fail, GLenum pass) {
        if (!unchanged(kStencilOp, 0, fail, depth_fail, pass)) MHF_GL_SEND(StencilOp, fail, depth_fail, pass);
    }
    void Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
        if (!unchanged(kViewport, 0, x, y, w, h)) MHF_GL_SEND(Viewport, x, y, w, h);
    }
#undef MHF_GL_SEND

    void BufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
        const Gl* g = gl;
        const void* d = work->copy(static_cast<const std::byte*>(data), static_cast<std::size_t>(size));
        work->post([g, target, size, d, usage] { g->BufferData(target, size, d, usage); }, once());
    }
    void BufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
        const Gl* g = gl;
        const void* d = work->copy(static_cast<const std::byte*>(data), static_cast<std::size_t>(size));
        work->post([g, target, offset, size, d] { g->BufferSubData(target, offset, size, d); }, once());
    }
    void TexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const void* data) {
        uploads(level, 0);
        const Gl* g = gl;
        const void* d = work->copy(static_cast<const std::byte*>(data), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * pixel_bytes(format, type));
        work->post([g, target, level, internal, w, h, border, format, type, d] { g->TexImage2D(target, level, internal, w, h, border, format, type, d); }, once());
    }
    void CompressedTexImage2D(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLint border, GLsizei size, const void* data) {
        uploads(level, 0);
        const Gl* g = gl;
        const void* d = work->copy(static_cast<const std::byte*>(data), static_cast<std::size_t>(size));
        work->post([g, target, level, internal, w, h, border, size, d] { g->CompressedTexImage2D(target, level, internal, w, h, border, size, d); }, once());
    }
    void TexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void* data) {
        uploads(level, y);
        const Gl* g = gl;
        const void* d = work->copy(static_cast<const std::byte*>(data), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * pixel_bytes(format, type));
        work->post([g, target, level, x, y, w, h, format, type, d] { g->TexSubImage2D(target, level, x, y, w, h, format, type, d); }, once());
    }
    void DeleteTextures(GLsizei n, const GLuint* names) {
        std::erase_if(known, [&](const auto& entry) {
            return entry.first >> 56 == kTexture && std::find(names, names + n, static_cast<GLuint>(entry.second[0])) != names + n;
        });
        const Gl* g = gl;
        const GLuint* d = work->copy(names, static_cast<std::size_t>(n));
        work->post([g, n, d] { g->DeleteTextures(n, d); }, WorkThread::When::Last);
    }
    void GenTextures(GLsizei n, GLuint* out) { take(texture_names, n, out, false); }
    void GenFramebuffers(GLsizei n, GLuint* out) { take(framebuffer_names, n, out, true); }

    // Names made 64 at a time, the only calls here that wait for the other thread.
    void take(std::vector<GLuint>& names, GLsizei n, GLuint* out, bool framebuffers) {
        for (GLsizei i = 0; i < n; ++i) {
            if (names.empty()) {
                names.resize(64);
                const Gl* g = gl;
                GLuint* to = names.data();
                work->run_aside([g, to, framebuffers] { framebuffers ? g->GenFramebuffers(64, to) : g->GenTextures(64, to); });
            }
            out[i] = names.back();
            names.pop_back();
        }
    }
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
constexpr std::uint32_t kTextureShadow = 0x08B; // unit 0's shadow lookup: orthographic, bias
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
constexpr std::uint32_t kAttributeBase = 0x200; // where vertices come from, and three of the arrays there
constexpr std::uint32_t kIndexBuffer = 0x227;
constexpr std::uint32_t kFirstVertex = 0x22A;
constexpr std::uint32_t kVertexEntry = 0x2BA; // the vertex shader's first instruction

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
    Float4 shadow; // a shadow map's lookup: bias, a map is there, the border's depth and intensity
    Float4 lod_bias; // the three units': OpenGL ES has none in its samplers
    Float4 gas; // Pica::Gas: the scale to the table, the distance's slope and its function, 1 when the mask goes by the distance
    Int4 gas_depth; // the depth test of a draw that adds up gas, which its shader makes: on, its function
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

#if defined(MHF_GLES)
GLenum logic_op(std::uint32_t) { return 0; } // OpenGL ES has none
#else
GLenum logic_op(std::uint32_t op) {
    static constexpr GLenum ops[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_SET, GL_COPY_INVERTED, GL_NOOP, GL_INVERT,
                                       GL_NAND, GL_OR, GL_NOR, GL_XOR, GL_EQUIV, GL_AND_INVERTED, GL_OR_REVERSE, GL_OR_INVERTED};
    return ops[op & 15];
}
#endif

GLint wrap_mode(std::uint32_t mode, bool borders) {
    switch (mode) {
    case 0: case 4: return GL_CLAMP_TO_EDGE;
    case 1: case 5: return borders ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE;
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
        // With `behind`: memory holds this one pixel everywhere (as decode_color and decode_depth give it), so the surface
        // is cleared to it where it is next drawn to, instead of read from there.
        bool filled{};
        std::uint32_t fill_pixel{};
        // Drawn to as a shadow map (the fragment stage's shadow mode): the depth each pixel holds, in a depth texture
        // beside the color one, and whether it still has to be cleared since memory gave the surface again. The
        // hardware keeps it in the pixel's red, green and blue (the intensity in alpha): ordinary draws over it, the
        // title's clear for one, write there what their color says.
        GLuint shadow_depth{};
        bool shadow_stale{true};
    };
    // A texture decoded from guest memory.
    struct Decoded {
        GLuint texture{};
        std::uint64_t hash{};
        std::uint64_t checked{}; // the list its bytes were last compared in, and the picture; 0 when they changed since
        std::uint64_t checked_picture{};
        std::uint64_t used{};
        std::uint64_t replacement{}; // the texture pack's name for it; 0 when the pack has none
        std::uint64_t visit{};       // the last one it was counted in
        bool waiting{};              // its replacement is loading
        std::size_t replaced_bytes{}; // what its replacement takes on the graphics card
    };
    // What the textures from the pack take on the graphics card; past the budget the longest unused go.
    std::size_t replaced_bytes{};
    static constexpr std::size_t kReplacedBudget = std::size_t{2} << 30;
    // The pack's images sent before anything is drawn with them, while the area loads (TexturePack::learn). Those nothing is drawn
    // with go after a while, or past their budget, the oldest first.
    struct Ahead {
        GLuint texture{};
        std::size_t bytes{};
        std::chrono::steady_clock::time_point since;
    };
    std::unordered_map<std::uint64_t, Ahead> ahead;
    std::size_t ahead_bytes{};
    static constexpr std::chrono::seconds kAheadTime{30};
    // What one list may send of them: a whole area's at once would hold a picture up. Less of those there is still time for.
#if defined(MHF_GLES)
    static constexpr std::size_t kReplacedAList = std::size_t{12} << 20, kAheadAList = std::size_t{3} << 20, kAheadBudget = std::size_t{256} << 20;
#else
    static constexpr std::size_t kReplacedAList = std::size_t{48} << 20, kAheadAList = std::size_t{6} << 20, kAheadBudget = std::size_t{1} << 30;
#endif
    std::size_t replaced_in_list{};
    TexturePack* pack{};
    TextureDump* texture_dump{};

    // The images the title is about to need, as it reads the files of an area.
    void send_ahead() {
        std::optional<std::unordered_set<std::uint64_t>> shown; // the images of what is on the screen, which stay
        pack->begin_list([&](std::uint64_t name) {
            if (const auto it = ahead.find(name); it != ahead.end()) {
                it->second.since = std::chrono::steady_clock::now();
                return true;
            }
            if (!shown) {
                shown.emplace();
                for (const auto& [key, t] : textures) {
                    if (t.replaced_bytes != 0 && t.used + 8 >= list) shown->insert(t.replacement);
                }
            }
            return shown->contains(name);
        });
        const auto now = std::chrono::steady_clock::now();
        std::uint64_t name = 0;
        while (replaced_in_list < kAheadAList) {
            const auto image = pack->take_expected(name);
            if (!image) break;
            const auto [it, fresh] = ahead.try_emplace(name);
            it->second.since = now;
            if (!fresh) continue;
            gx.GenTextures(1, &it->second.texture);
            send_image(it->second.texture, *image, true);
            it->second.bytes = image->rgba.size() * 4 / 3;
            ahead_bytes += it->second.bytes;
            replaced_in_list += it->second.bytes;
        }
        while (!ahead.empty()) {
            const auto oldest = std::min_element(ahead.begin(), ahead.end(), [](const auto& a, const auto& b) { return a.second.since < b.second.since; });
            if (ahead_bytes <= kAheadBudget && now - oldest->second.since < kAheadTime) break;
            ahead_bytes -= oldest->second.bytes;
            gx.DeleteTextures(1, &oldest->second.texture);
            ahead.erase(oldest);
        }
    }

    // Draws `t` with the pack's image if it was sent ahead.
    bool use_ahead(Decoded& t, std::uint32_t levels, std::uint64_t name) {
        const auto it = ahead.find(name);
        if (it == ahead.end()) return false;
        gx.DeleteTextures(1, &t.texture);
        t.texture = it->second.texture;
        gx.ActiveTexture(GL_TEXTURE5);
        gx.BindTexture(GL_TEXTURE_2D, t.texture);
        if (levels <= 1) gx.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        ++stats.replaced;
        t.replaced_bytes = it->second.bytes;
        replaced_bytes += t.replaced_bytes;
        ahead_bytes -= it->second.bytes;
        ahead.erase(it);
        return true;
    }

    void send_image(GLuint texture, const TexturePack::Image& image, bool mipmaps) {
        gx.ActiveTexture(GL_TEXTURE5);
        gx.BindTexture(GL_TEXTURE_2D, texture);
        if (image.compressed != 0) {
            // A DDS's first level as it is; no mipmaps are made from compressed pictures.
            gx.CompressedTexImage2D(GL_TEXTURE_2D, 0, image.compressed, image.width, image.height, 0, static_cast<GLsizei>(image.rgba.size()), image.rgba.data());
            gx.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        } else {
            gx.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image.width, image.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
            // The limit first: mipmaps are only made up to it, and the title's own texture, shown until now, left its
            // number of levels there. A larger picture then lacks its smallest ones, and OpenGL draws it black.
            gx.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mipmaps ? 1000 : 0);
            if (mipmaps) gx.GenerateMipmap(GL_TEXTURE_2D);
        }
    }

    // The pack's image in place of the title's texture, mipmaps made from it when the title has levels.
    void use_replacement(Decoded& t, const TexturePack::Image& image, std::uint32_t levels, std::uint64_t name) {
        send_image(t.texture, image, levels > 1);
        ++stats.replaced;
        replaced_bytes -= t.replaced_bytes;
        t.replaced_bytes = image.rgba.size() * (levels > 1 ? 4 : 3) / 3;
        replaced_bytes += t.replaced_bytes;
        replaced_in_list += t.replaced_bytes;
        pack->forget(name); // the recorded upload holds its own copy of the pixels
    }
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
        work = std::make_unique<WorkThread>("gl");
        gx.gl = &gl;
        gx.work = work.get();
#if defined(__APPLE__)
        // Cocoa attaches a context to its window on the main thread only: from the context's thread SDL would wait for
        // the main thread, which waits here. Made on this thread, the context's thread only makes it current.
        context = SDL_GL_CreateContext(window);
        if (context == nullptr) throw std::runtime_error(std::string("no ") + kOpenGl + " context: " + SDL_GetError());
        SDL_GL_MakeCurrent(window, nullptr);
#endif
        sync([this] { start(); });
    }

    // Runs `f` on the context's thread after everything recorded, and waits: an exception there comes back here.
    template <class F>
    void sync(F&& f) {
        std::exception_ptr error;
        const bool apart = work->holding() && !stretch_begun; // between two pictures: the next one is still whole
        work->run_now([&] {
            try {
                f();
            } catch (...) {
                error = std::current_exception();
            }
        }, apart);
        if (apart) new_stretch();
        if (error) std::rethrow_exception(error);
    }

#if defined(__ANDROID__)
    // Android takes the window's surface away while the app is in the background and gives it a new one when it comes back.
    // SDL makes the context current again only on the thread that handles events, and the context is on another one: it
    // follows the surface at each present (surface_ready).
    void* bound_surface{};
    std::atomic<bool> in_background{false}, came_back{false};
    static bool SDLCALL watch_app(void* self, SDL_Event* event) {
        auto& impl = *static_cast<Impl*>(self);
        if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND) impl.in_background = true;
        if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
            impl.came_back = true;
            impl.in_background = false;
        }
        return true;
    }
    void* android_surface() const {
        return SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_ANDROID_SURFACE_POINTER, nullptr);
    }
    bool surface_ready() {
        if (in_background) return false;
        void* const surface = android_surface();
        if (surface == nullptr) return false;
        if (came_back.exchange(false) || surface != bound_surface) {
            SDL_GL_MakeCurrent(window, nullptr); // SDL skips making current what it thinks is current already
            SDL_GL_MakeCurrent(window, context);
            SDL_GL_SetSwapInterval(0); // the interval belongs to the surface
            bound_surface = surface;
        }
        return true;
    }
#endif

    // On the context's thread: the context, and what every draw shares.
    void start() {
        if (context == nullptr) context = SDL_GL_CreateContext(window);
        if (context == nullptr) {
            throw std::runtime_error(std::string("no ") + kOpenGl + " context: " + SDL_GetError());
        }
        SDL_GL_MakeCurrent(window, context);
        SDL_GL_SetSwapInterval(0);
#if defined(__ANDROID__)
        bound_surface = android_surface();
        SDL_AddEventWatch(&Impl::watch_app, this);
        host::use_cores(host::Cores::Fast);
#endif
#define X(name)                                                                                                             \
    gl.name = reinterpret_cast<decltype(gl.name)>(SDL_GL_GetProcAddress("gl" #name));                                       \
    if (gl.name == nullptr) throw std::runtime_error("OpenGL lacks gl" #name);
        MHF_GL_FUNCTIONS(X)
#if defined(MHF_GLES)
        X(ClearDepthf)
#else
        MHF_GL_DESKTOP_FUNCTIONS(X)
#endif
#undef X
        std::printf("OpenGL: %s\n", reinterpret_cast<const char*>(gl.GetString(GL_RENDERER)));

        program = link(gl_shaders::kVertex, gl_shaders::kFragment);
        vertex_shader = compile(GL_VERTEX_SHADER, gl_shaders::kVertex);
        GLint extensions = 0;
        gl.GetIntegerv(GL_NUM_EXTENSIONS, &extensions);
        for (GLint i = 0; i < extensions; ++i) {
            const auto* name = reinterpret_cast<const char*>(gl.GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
            if (name != nullptr && (std::strcmp(name, "GL_KHR_parallel_shader_compile") == 0 || std::strcmp(name, "GL_ARB_parallel_shader_compile") == 0)) {
                parallel_compile = true;
            }
            if (name != nullptr && (std::strcmp(name, "GL_ARB_buffer_storage") == 0 || std::strcmp(name, "GL_EXT_buffer_storage") == 0)) {
                buffer_storage = true;
            }
#if defined(MHF_GLES)
            if (name != nullptr && (std::strcmp(name, "GL_EXT_texture_border_clamp") == 0 || std::strcmp(name, "GL_OES_texture_border_clamp") == 0)) {
                border_clamp = true;
            }
#endif
        }
        GLint major = 0;
        GLint minor = 0;
        gl.GetIntegerv(GL_MAJOR_VERSION, &major);
        gl.GetIntegerv(GL_MINOR_VERSION, &minor);
#if defined(MHF_GLES)
        border_clamp = border_clamp || (major == 3 && minor >= 2);
        timers_on = false;
        draw_times_at = 0;
        std::printf("OpenGL ES: %d.%d, texture borders %s\n", major, minor, border_clamp ? "yes" : "no");
#else
        buffer_storage = buffer_storage || major > 4 || (major == 4 && minor >= 4);
#endif
        if (parallel_compile) {
            using Threads = void(APIENTRY*)(GLuint);
            auto threads = reinterpret_cast<Threads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR"));
            if (threads == nullptr) threads = reinterpret_cast<Threads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB"));
            if (threads != nullptr) threads(0xFFFFFFFFu); // as many as the driver likes
        }
        const char* where = parallel_compile ? "in the background" : "on the drawing thread";
#if defined(__ANDROID__)
        if (!parallel_compile && !wait_for_shaders) {
            builder = ShaderBuilder::start(vertex_shader);
            if (builder != nullptr) where = "on a thread of their own";
        }
#endif
        std::printf("OpenGL: shader variants compiled %s\n", where);
        present_program = link(gl_shaders::kPresentVertex, gl_shaders::kPresentFragment);
        overlay_program = link(gl_shaders::kPresentVertex, gl_shaders::kOverlayFragment);
        overlay_rect_location = gl.GetUniformLocation(overlay_program, "u_rect");
        overlay_turned_location = gl.GetUniformLocation(overlay_program, "u_turned");
        overlay_source_location = gl.GetUniformLocation(overlay_program, "u_source");
        gl.UseProgram(program);
        const char* samplers[8] = {"u_texture0", "u_texture1", "u_texture2", "u_tables", "u_proctex", nullptr, "u_shadow", "u_zbuffer"};
        for (int i = 0; i < 8; ++i) {
            if (samplers[i] == nullptr) continue;
            gl.Uniform1i(gl.GetUniformLocation(program, samplers[i]), i);
        }
        flip_location = gl.GetUniformLocation(program, "u_flip");
        gl.UniformBlockBinding(program, gl.GetUniformBlockIndex(program, "Fragment"), 0);
        variants_off = std::getenv("MHF_UBERSHADER") != nullptr;
        rect_location = gl.GetUniformLocation(present_program, "u_rect");
        turned_location = gl.GetUniformLocation(present_program, "u_turned");
        source_location = gl.GetUniformLocation(present_program, "u_source");

        gl.GenVertexArrays(1, &vao);
        gl.BindVertexArray(vao);
        gl.GenBuffers(1, &vertex_buffer);
        gl.GenBuffers(1, &index_buffer);
        gl.GenBuffers(1, &uniform_buffer);
        map_rings(buffer_storage && std::getenv("MHF_GL_NO_STORAGE") == nullptr);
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
        plain_filter(gl);
        gl.GenTextures(1, &proc_colors);
        gl.ActiveTexture(GL_TEXTURE4);
        gl.BindTexture(GL_TEXTURE_2D, proc_colors);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 256, kColorRows, 0, GL_RGBA, GL_FLOAT, nullptr);
        plain_filter(gl);

        gl.GenSamplers(3, samplers_gl.data());
        // Shadow maps are read on unit 6 through a comparing sampler: the four texels around the point, each against the
        // light's distance, mixed by the hardware's linear filter. A one-texel depth texture until a map is there.
        gl.GenSamplers(1, &shadow_sampler);
        gl.SamplerParameteri(shadow_sampler, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        gl.SamplerParameteri(shadow_sampler, GL_TEXTURE_COMPARE_FUNC, GL_LESS);
        gl.SamplerParameteri(shadow_sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl.SamplerParameteri(shadow_sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl.SamplerParameteri(shadow_sampler, GL_TEXTURE_WRAP_S, wrap_mode(1, border_clamp));
        gl.SamplerParameteri(shadow_sampler, GL_TEXTURE_WRAP_T, wrap_mode(1, border_clamp));
        // The screens shown with each pixel the nearest one drawn, when set_screen_filter asks (sharp, not smoothed).
        gl.GenSamplers(1, &nearest_sampler);
        gl.SamplerParameteri(nearest_sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.SamplerParameteri(nearest_sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.SamplerParameteri(nearest_sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.SamplerParameteri(nearest_sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl.GenTextures(1, &blank_depth);
        gl.ActiveTexture(GL_TEXTURE6);
        gl.BindTexture(GL_TEXTURE_2D, blank_depth);
        const float farthest = 1.0f;
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 1, 1, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &farthest);
        gl.BindSampler(6, shadow_sampler);
        gl.GenTextures(1, &blank);
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D, blank);
        const std::uint32_t black = 0xFF000000;
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &black);
        plain_filter(gl);
        gl.GenFramebuffers(1, &copy_from);
        gl.GenFramebuffers(1, &copy_to);
        gl.GenTextures(1, &picture);
        gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    }

    ~Impl() {
#if defined(__ANDROID__)
        SDL_RemoveEventWatch(&Impl::watch_app, this);
#endif
        set_between(0);
        work->run_now([this] {
#if defined(__ANDROID__)
            builder.reset();
#endif
#if defined(__APPLE__)
            SDL_GL_MakeCurrent(window, nullptr); // destroyed on the main thread below, as it was made
#else
            if (context != nullptr) {
                SDL_GL_DestroyContext(context);
            }
#endif
        });
        work.reset();
#if defined(__APPLE__)
        if (context != nullptr) SDL_GL_DestroyContext(context);
#endif
    }

    template <class G>
    static void plain_filter(G& g) {
        g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        g.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }

    GLuint compile(GLenum kind, const char* source) {
        const GLuint shader = gl.CreateShader(kind);
        const std::string text = gl_shaders::stage(source);
        const char* start = text.c_str();
        gl.ShaderSource(shader, 1, &start, nullptr);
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
    //
    // A variant is made on the context's thread while draws go on: until its program is linked, the general shader draws
    // what would use it, the same picture at a higher cost to the graphics card, and nothing waits for the compiler.
    // MHF_SHADERS_WAIT=1 waits for each one instead, so that runs compare to the pixel (developers).
    struct Variant {
        GLuint program{};
        GLint flip{};
        int state{}; // 0 being compiled, 1 ready, 2 failed: the general shader draws it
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
            k.test.v[1] = 0;
        }
        k.test.v[2] = 0; // read from the block: a carcass fades out by raising it, and each step would be a new program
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
        std::string s = gl_shaders::stage(gl_shaders::kFragment);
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
        std::string c = "#define VARIANT 1\n#define ALPHA_REFERENCE u_test.z\n";
        if ((k.texturing.v[0] & 8) != 0) {
            c += "#define WRITES_SHADOW_DEPTH 1\n";
        }
        if ((k.texturing.v[0] & 8) != 0 || k.texturing.v[3] != 0) {
            c += "#define WRITES_DEPTH 1\n"; // on OpenGL ES only these write the depth: the others keep the early depth test
        }
        if (const char* salt = std::getenv("MHF_SHADER_SALT")) { // a source the driver has not seen: its cache cannot help (developers)
            c += std::string("// ") + salt + "\n";
        }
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
        const char* samplers[8] = {"u_texture0", "u_texture1", "u_texture2", "u_tables", "u_proctex", nullptr, "u_shadow", "u_zbuffer"};
        for (int i = 0; i < 8; ++i) {
            if (samplers[i] == nullptr) continue;
            gl.Uniform1i(gl.GetUniformLocation(p, samplers[i]), i);
        }
        gl.UniformBlockBinding(p, gl.GetUniformBlockIndex(p, "Fragment"), 0);
        return gl.GetUniformLocation(p, "u_flip");
    }

    // The number of the variant a draw's values call for, -1 for the general shader. A new one starts compiling.
    int variant_for(const FragmentBlock& b) {
        if (variants_off) {
            return -1;
        }
        const VariantKey key = variant_key(b);
        if (last_variant >= 0 && std::memcmp(&key, &last_key, sizeof key) == 0) { // most draws follow one like them
            return last_variant;
        }
        last_key = key;
        const std::uint64_t hash = XXH3_64bits(&key, sizeof key);
        if (const auto found = variants.find(hash); found != variants.end()) {
            last_variant = found->second;
            return found->second;
        }
        int id = -1;
        try {
            const std::string source = variant_source(key);
            id = static_cast<int>(variants.size());
            char* text = static_cast<char*>(work->room(source.size() + 1));
            std::memcpy(text, source.c_str(), source.size() + 1);
            Impl* self = this;
            work->post([self, id, text] { self->start_variant(id, text); }, WorkThread::When::First);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "shader variant failed, the general shader draws it: %s\n", e.what());
            id = -1;
        }
        variants.emplace(hash, id);
        last_variant = id;
        return id;
    }

    // On the context's thread: the variant's program starts linking, in the background where the driver can.
    void start_variant(int id, const char* source) {
        if (programs.size() <= static_cast<std::size_t>(id)) {
            programs.resize(static_cast<std::size_t>(id) + 1);
        }
        Variant& v = programs[static_cast<std::size_t>(id)];
#if defined(__ANDROID__)
        if (builder != nullptr) {
            builder->add(id, source);
            return;
        }
#endif
        const GLuint fragment = gl.CreateShader(GL_FRAGMENT_SHADER);
        gl.ShaderSource(fragment, 1, &source, nullptr);
        gl.CompileShader(fragment);
        v.program = gl.CreateProgram();
        gl.AttachShader(v.program, vertex_shader);
        gl.AttachShader(v.program, fragment);
        gl.LinkProgram(v.program);
        gl.DeleteShader(fragment); // goes with the program
        v.state = 0;
    }

    // On the context's thread: the program a draw uses, and where its flip goes.
    std::pair<GLuint, GLint> program_for(int id) {
        if (id < 0 || static_cast<std::size_t>(id) >= programs.size()) {
            return {program, flip_location};
        }
        Variant& v = programs[static_cast<std::size_t>(id)];
#if defined(__ANDROID__)
        if (builder != nullptr) {
            if (v.state == 0 && builder->ready()) {
                for (const ShaderBuilder::Built& b : builder->take()) {
                    Variant& made = programs[static_cast<std::size_t>(b.id)];
                    if (b.program == 0) {
                        std::fprintf(stderr, "shader variant failed, the general shader draws it: %s\n", b.log.c_str());
                        made.state = 2;
                        continue;
                    }
                    made.program = b.program;
                    made.flip = prepare_program(b.program);
                    bound_program = b.program;
                    made.state = 1;
                }
            }
            if (v.state == 1) return {v.program, v.flip};
            return {program, flip_location};
        }
#endif
        if (v.state == 0) {
            GLint done = 1;
            if (parallel_compile && !wait_for_shaders) {
                gl.GetProgramiv(v.program, 0x91B1, &done); // COMPLETION_STATUS_KHR: asking does not wait
            }
            if (done != 0) {
                GLint good = 0;
                gl.GetProgramiv(v.program, GL_LINK_STATUS, &good);
                if (good == 0) {
                    std::string log(4096, '\0');
                    gl.GetProgramInfoLog(v.program, static_cast<GLsizei>(log.size()), nullptr, log.data());
                    std::fprintf(stderr, "shader variant failed, the general shader draws it: %s\n", log.c_str());
                    gl.DeleteProgram(v.program);
                    v.state = 2;
                } else {
                    v.flip = prepare_program(v.program);
                    bound_program = v.program;
                    v.state = 1;
                }
            }
        }
        if (v.state == 1) {
            return {v.program, v.flip};
        }
        return {program, flip_location};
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
            gx.GenTextures(1, &s.texture);
            gx.ActiveTexture(GL_TEXTURE5);
            gx.BindTexture(GL_TEXTURE_2D, s.texture);
            const auto w = static_cast<GLsizei>(width) * scale;
            const auto h = static_cast<GLsizei>(height) * scale;
            if (depth) {
                gx.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            } else {
                gx.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
            plain_filter(gx);
        }
        return s;
    }

    // Gives a texture drawn at `scale` times `width` x `height` the size it has at `new_scale`, with its picture fitted to
    // it. The texture keeps its name, so the framebuffers over it stay good.
    void resize(GLuint texture, std::uint32_t width, std::uint32_t height, bool depth, int new_scale) {
        const auto from_w = static_cast<GLsizei>(width) * scale;
        const auto from_h = static_cast<GLsizei>(height) * scale;
        const auto to_w = static_cast<GLsizei>(width) * new_scale;
        const auto to_h = static_cast<GLsizei>(height) * new_scale;
        const auto storage = [&](GLuint name, GLsizei w, GLsizei h) {
            gx.BindTexture(GL_TEXTURE_2D, name);
            if (depth) {
                gx.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            } else {
                gx.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
        };
        const GLbitfield what = depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : GL_COLOR_BUFFER_BIT;
        GLuint kept = 0;
        gx.GenTextures(1, &kept);
        gx.ActiveTexture(GL_TEXTURE5);
        storage(kept, to_w, to_h);
        plain_filter(gx);
        bind_staging(copy_from, GL_READ_FRAMEBUFFER, texture, depth);
        bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, kept, depth);
        gx.BlitFramebuffer(0, 0, from_w, from_h, 0, 0, to_w, to_h, what, depth ? GL_NEAREST : GL_LINEAR);
        storage(texture, to_w, to_h);
        bind_staging(copy_from, GL_READ_FRAMEBUFFER, kept, depth);
        bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, texture, depth);
        gx.BlitFramebuffer(0, 0, to_w, to_h, 0, 0, to_w, to_h, what, GL_NEAREST);
        gx.DeleteTextures(1, &kept);
    }

    void set_scale(int new_scale) {
        new_scale = std::max(new_scale, 1);
        if (new_scale == scale) {
            return;
        }
        gx.Disable(GL_SCISSOR_TEST);
        gx.ColorMask(true, true, true, true);
        for (auto& [key, s] : surfaces) {
            resize(s.texture, s.width, s.height, s.depth, new_scale);
            if (s.shadow_depth != 0) {
                resize(s.shadow_depth, s.width, s.height, true, new_scale);
            }
        }
        for (auto& [to, s] : shown) {
            resize(s.texture, s.width, s.height, false, new_scale);
        }
        for (auto& [size, texture] : feedback) {
            resize(texture, std::get<0>(size), std::get<1>(size), false, new_scale);
        }
        scale = new_scale;
        bound_key = {};
        if (work->holding()) work->run_held();
    }

    // A framebuffer object over a surface, for copies.
    void attach(GLuint framebuffer, GLenum target, const Surface& s) {
        gx.BindFramebuffer(target, framebuffer);
        gx.FramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.depth ? 0 : s.texture, 0);
        gx.FramebufferTexture2D(target, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, s.depth ? s.texture : 0, 0);
    }

    // The texture of a size made for moving a surface to and from memory, at one pixel a pixel.
    GLuint staging_texture(std::uint32_t width, std::uint32_t height, bool depth) {
        auto [it, fresh] = staging.try_emplace({width, height, depth});
        if (fresh) {
            gx.GenTextures(1, &it->second);
            gx.ActiveTexture(GL_TEXTURE5);
            gx.BindTexture(GL_TEXTURE_2D, it->second);
            if (depth) {
                gx.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            } else {
                gx.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            }
            plain_filter(gx);
        }
        return it->second;
    }

    void bind_staging(GLuint framebuffer, GLenum target, GLuint texture, bool depth) {
        gx.BindFramebuffer(target, framebuffer);
        gx.FramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, depth ? 0 : texture, 0);
        gx.FramebufferTexture2D(target, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth ? texture : 0, 0);
    }

    // The depth texture a surface drawn as a shadow map keeps its depths in, made the first time.
    GLuint shadow_depth_of(Surface& s) {
        if (s.shadow_depth == 0) {
            gx.GenTextures(1, &s.shadow_depth);
            gx.ActiveTexture(GL_TEXTURE5);
            gx.BindTexture(GL_TEXTURE_2D, s.shadow_depth);
            gx.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(s.width) * scale, static_cast<GLsizei>(s.height) * scale, 0,
                          GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
            plain_filter(gx);
            s.shadow_stale = true;
        }
        return s.shadow_depth;
    }

    // The shadow map texture unit 0 reads (its type Shadow2D), when it was drawn since the title last cleared it.
    const Surface* shadow_map(const Pica::DrawInput& input) const {
        const auto& regs = *input.regs;
        const std::uint32_t base = kTextureUnits[0];
        const std::uint32_t height = regs[base + 1] & 0x7FF;
        const std::uint32_t width = regs[base + 1] >> 16 & 0x7FF;
        const std::uint32_t address = (regs[base + 4] & 0x0FFFFFFF) << 3;
        const Surface* found = nullptr;
        for (const auto& [key, s] : surfaces) {
            if (!s.depth && s.address == address && s.width == width && s.height == height && s.shadow_depth != 0 && (found == nullptr || s.written > found->written)) {
                found = &s;
            }
        }
        return found != nullptr && !found->behind && !found->shadow_stale ? found : nullptr;
    }

    // Memory changed under a surface: its pixels come from there again.
    void load(Surface& s) {
        s.behind = false;
        s.filled = false;
        s.shadow_stale = true; // the title cleared it (a memory fill): no shadow in it yet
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
        gx.ActiveTexture(GL_TEXTURE5);
        gx.BindTexture(GL_TEXTURE_2D, target);
        gx.each_time = true;
        gx.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, s.depth ? GL_DEPTH_STENCIL : GL_RGBA, s.depth ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_BYTE, pixels.data());
        gx.each_time = false;
        ++stats.surface_uploads;
        if (scale != 1) {
            bind_staging(copy_from, GL_READ_FRAMEBUFFER, target, s.depth);
            attach(copy_to, GL_DRAW_FRAMEBUFFER, s);
            gx.Disable(GL_SCISSOR_TEST);
            gx.BlitFramebuffer(0, 0, w, h, 0, 0, w * scale, h * scale, s.depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        bound_key = {};
    }

    // What a surface holds goes to memory.
    void store(Surface& s) {
        s.ahead = false;
        written(s.address, s.bytes);
        std::uint8_t* data = memory.span(to_virtual(s.address), s.bytes);
        if (data == nullptr) {
            return;
        }
#if defined(MHF_GLES)
        if (s.depth) {
            return; // OpenGL ES cannot read a depth buffer back: memory keeps what the title had there
        }
#endif
        const auto w = static_cast<GLsizei>(s.width);
        const auto h = static_cast<GLsizei>(s.height);
        if (scale == 1) {
            attach(copy_from, GL_READ_FRAMEBUFFER, s);
        } else {
            const GLuint target = staging_texture(s.width, s.height, s.depth);
            attach(copy_from, GL_READ_FRAMEBUFFER, s);
            bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, target, s.depth);
            gx.BlitFramebuffer(0, 0, w * scale, h * scale, 0, 0, w, h, s.depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : GL_COLOR_BUFFER_BIT, s.depth ? GL_NEAREST : GL_LINEAR);
            bind_staging(copy_from, GL_READ_FRAMEBUFFER, target, s.depth);
        }
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(s.width) * s.height);
        sync([&] { gl.ReadPixels(0, 0, w, h, s.depth ? GL_DEPTH_STENCIL : GL_RGBA, s.depth ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_BYTE, pixels.data()); });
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
        sync([&] { gl.ReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data()); });
        ++stats.screen_reads;
        bound_key = {};
        return pixels;
    }

    // Something asked for a transfer's picture in memory after all.
    void store_shown(std::uint32_t to, Shown& s) {
        s.ahead = false;
        written(to, s.bytes);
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
        ++pictures;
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
        if (source == nullptr) {
            return false;
        }
        // A title can draw to the lower lines of a tall buffer only and keep the screen's picture where its upper ones would
        // be (Monster Hunter 3 Ultimate's touch screen).
        const std::uint32_t read_bytes = rows * source->width * Pica::color_bytes(source->format);
        const bool apart = t.to + bytes <= t.from || t.from + read_bytes <= t.to;
        for (auto& [key, s] : surfaces) {
            if (s.address < t.to + bytes && t.to < s.address + s.bytes && !(&s == source && apart)) {
                return false; // into a buffer it draws to
            }
        }
        for (auto it = shown.begin(); it != shown.end();) {
            const bool same = it->first == t.to && it->second.width == t.out_width && it->second.height == t.out_height;
            if (!same && it->first < t.to + bytes && t.to < it->first + it->second.bytes) {
                gx.DeleteTextures(1, &it->second.texture);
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
            gx.GenTextures(1, &s.texture);
            gx.ActiveTexture(GL_TEXTURE5);
            gx.BindTexture(GL_TEXTURE_2D, s.texture);
            gx.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(t.out_width) * scale, static_cast<GLsizei>(t.out_height) * scale, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            plain_filter(gx);
            gx.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gx.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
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
        gx.Disable(GL_SCISSOR_TEST);
        gx.ColorMask(true, true, true, true);
        gx.BlitFramebuffer(0, flip ? bottom : top, static_cast<GLint>(columns) * scale, flip ? top : bottom, 0, 0, static_cast<GLint>(t.out_width) * scale,
                           static_cast<GLint>(t.out_height) * scale, GL_COLOR_BUFFER_BIT, halving != 0 ? GL_LINEAR : GL_NEAREST);
        bound_key = {};
        if (timing_draws) mark("display transfer");
        if (work->holding()) end_picture(t.to, s);
        return true;
    }

    void written(std::uint32_t address, std::uint32_t size) {
        constexpr std::uint32_t kLargest = 6u << 20; // a texture's bytes, mipmaps and all
        for (auto it = textures.lower_bound(TextureKey{address > kLargest ? address - kLargest : 0, 0, 0, 0, 0});
             it != textures.end() && std::get<0>(it->first) < address + size; ++it) {
            it->second.checked = it->second.checked_picture = 0;
        }
    }

    void invalidate(std::uint32_t address, std::uint32_t size) {
        written(address, size);
        for (auto& [key, s] : surfaces) {
            if (s.address < address + size && address < s.address + s.bytes) {
                if (s.ahead && !(address <= s.address && s.address + s.bytes <= address + size)) {
                    store(s); // only part of it changes: the rest has to be there to come back
                    // Whatever was written over it lands on top of it again by the caller's order of events: a partial
                    // write of a target is rare enough to read back the old pixels with it.
                }
                s.ahead = false;
                s.behind = true;
                s.filled = false;
            }
        }
        for (auto it = shown.begin(); it != shown.end();) {
            if (it->first < address + size && address < it->first + it->second.bytes) {
                gx.DeleteTextures(1, &it->second.texture);
                it = shown.erase(it);
            } else {
                ++it;
            }
        }
    }

    void fill(std::uint32_t address, std::uint32_t size, std::uint32_t value, std::uint32_t width) {
        invalidate(address, size);
        for (auto& [key, s] : surfaces) {
            if (s.address < address || s.address + s.bytes > address + size) continue;
            // One tile of the pattern says whether every pixel comes out the same, and how.
            const std::uint32_t bytes = s.bytes / (s.width * s.height) * 64;
            std::array<std::uint8_t, 256> tile{};
            for (std::uint32_t i = 0; i < bytes && i < tile.size(); ++i) tile[i] = static_cast<std::uint8_t>(value >> (8 * ((s.address - address + i) % width)));
            std::array<std::uint32_t, 64> pixels{};
            if (s.depth) {
                Pica::decode_depth(tile.data(), s.format, 8, 8, pixels.data());
            } else {
                Pica::decode_color(tile.data(), s.format, 8, 8, reinterpret_cast<std::uint8_t*>(pixels.data()));
            }
            s.fill_pixel = pixels[0];
            s.filled = std::all_of(pixels.begin(), pixels.end(), [&](std::uint32_t p) { return p == pixels[0]; });
        }
    }

    // Clears what the framebuffer bound now draws to as memory was filled (Surface::filled). At the start of a pass a phone's
    // graphics card then has nothing to read back.
    void clear_filled(Surface& color, Surface* depth) {
        GLbitfield what = 0;
        stretch_begun = true;
        gx.Disable(GL_SCISSOR_TEST);
        if (color.filled) {
            const std::uint32_t p = color.fill_pixel;
            const auto part = [&](int shift) { return static_cast<float>(p >> shift & 0xFF) / 255.0f; };
            gx.ColorMask(true, true, true, true);
            gx.ClearColor(part(0), part(8), part(16), part(24));
            what |= GL_COLOR_BUFFER_BIT;
            color.behind = color.filled = false;
            color.shadow_stale = true;
        }
        if (depth != nullptr && depth->filled) {
            gx.DepthMask(GL_TRUE);
            gx.StencilMask(0xFF);
            gx.ClearDepth(static_cast<double>(depth->fill_pixel >> 8) / 16777215.0);
            gx.ClearStencil(static_cast<GLint>(depth->fill_pixel & 0xFF));
            what |= GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
            depth->behind = depth->filled = false;
        }
        gx.Clear(what);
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
            gx.TexSubImage2D(GL_TEXTURE_2D, 0, 0, it->second, entries, 1, GL_RG, GL_FLOAT, data);
        }
        return it->second;
    }

    Pica::TableRows capture(Pica::ProcTex& proc, Pica::LightTables& lights, Pica::FogTable& fog) {
        const bool any = lights.dirty != 0 || fog.dirty || (proc.dirty & 7) != 0 ||
                         std::find(current_rows.begin(), current_rows.end(), -1) != current_rows.end();
        if (any) {
            gx.ActiveTexture(GL_TEXTURE3);
            gx.BindTexture(GL_TEXTURE_2D, tables);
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
                gx.ActiveTexture(GL_TEXTURE4);
                gx.BindTexture(GL_TEXTURE_2D, proc_colors);
                gx.TexSubImage2D(GL_TEXTURE_2D, 0, 0, it->second, 256, 1, GL_RGBA, GL_FLOAT, proc.colors.data());
                gx.TexSubImage2D(GL_TEXTURE_2D, 0, 0, it->second + 1, 256, 1, GL_RGBA, GL_FLOAT, proc.steps.data());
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
        gx.ActiveTexture(GL_TEXTURE0 + unit);
        gx.BindTexture(GL_TEXTURE_2D, texture);

        const GLuint sampler = samplers_gl[unit];
        const bool mag_linear = (config & 2) != 0;
        const bool min_linear = (config & 4) != 0;
        const bool between = (config >> 24 & 1) != 0;
        GLint min_filter = min_linear ? GL_LINEAR : GL_NEAREST;
        if (levels > 1) {
            min_filter = min_linear ? (between ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST)
                                    : (between ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
        }
        gx.SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, min_filter);
        gx.SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, mag_linear ? GL_LINEAR : GL_NEAREST);
        gx.SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, wrap_mode(config >> 12 & 7, border_clamp));
        gx.SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, wrap_mode(config >> 8 & 7, border_clamp));
        const Float4 border = unpack(regs[base]);
        if (border_clamp) gx.SamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR, border.v);
        const float top = static_cast<float>(std::min(lod >> 16 & 0xF, levels - 1));
        gx.SamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, std::min(static_cast<float>(lod >> 24 & 0xF), top));
        gx.SamplerParameterf(sampler, GL_TEXTURE_MAX_LOD, top);
        lod_bias.v[unit] = static_cast<float>(static_cast<std::int32_t>((lod & 0x1FFF) << 19) >> 19) / 256.0f;
#if !defined(MHF_GLES) // there the shader adds it
        gx.SamplerParameterf(sampler, GL_TEXTURE_LOD_BIAS, lod_bias.v[unit]);
#endif
        gx.BindSampler(unit, sampler);
        return true;
    }

    GLuint feedback_copy(const Surface& target) {
        auto [it, fresh] = feedback.try_emplace({target.width, target.height});
        if (fresh) {
            gx.GenTextures(1, &it->second);
            gx.ActiveTexture(GL_TEXTURE5);
            gx.BindTexture(GL_TEXTURE_2D, it->second);
            gx.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(target.width) * scale, static_cast<GLsizei>(target.height) * scale, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            plain_filter(gx);
        }
        const auto w = static_cast<GLint>(target.width) * scale;
        const auto h = static_cast<GLint>(target.height) * scale;
        attach(copy_from, GL_READ_FRAMEBUFFER, target);
        bind_staging(copy_to, GL_DRAW_FRAMEBUFFER, it->second, false);
        gx.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        bound_key = {};
        if (timing_draws) mark("copy of a target sampled while drawn to");
        return it->second;
    }

    GLuint decoded(std::uint32_t address, std::uint32_t width, std::uint32_t height, std::uint32_t format, std::uint32_t levels,
                   const std::uint8_t* data, std::size_t bytes) {
        auto [it, fresh] = textures.try_emplace(TextureKey{address, width, height, format, levels});
        Decoded& t = it->second;
        t.used = list;
        // A title draws a picture in up to dozens of lists, and says when it changes a texture (written()); what it does
        // not say shows a picture later.
        if (!fresh && (t.checked == list || t.checked_picture == pictures)) {
            return t.texture;
        }
        const auto drawn = [&] { // for what the area needs (TexturePack::learn)
            if (t.replacement == 0 || t.visit == pack->visit()) return;
            t.visit = pack->visit();
            pack->drawn(t.replacement);
        };
        t.checked = list;
        t.checked_picture = pictures;
        const std::uint64_t hash = XXH3_64bits(data, bytes);
        stats.hashed += bytes;
        if (!fresh && hash == t.hash) {
            if (t.waiting) { // its replacement may have loaded since
                if (const auto image = pack->get(t.replacement); image && replaced_in_list < kReplacedAList) {
                    use_replacement(t, *image, levels, t.replacement);
                    t.waiting = false;
                }
            }
            drawn();
            return t.texture;
        }
        t.hash = hash;
        t.replacement = 0;
        t.visit = 0;
        if (fresh) {
            gx.GenTextures(1, &t.texture);
        }
        t.waiting = false;
        replaced_bytes -= t.replaced_bytes;
        t.replaced_bytes = 0;
        if (pack != nullptr || texture_dump != nullptr) {
            // Azahar's name for the texture: CityHash64 of its first level's bytes, or of its pixels for a pack made
            // with Azahar's old hashes.
            const std::size_t first = static_cast<std::size_t>(width) * height * Pica::texture_bits(format) / 8;
            std::uint64_t name = TexturePack::hash(data, std::min(first, bytes));
            std::vector<std::uint8_t> rgba;
            if (texture_dump != nullptr || (pack != nullptr && !pack->new_hash())) {
                rgba.resize(static_cast<std::size_t>(width) * height * 4);
                Pica::decode_texture(data, format, width, height, rgba.data());
            }
            if (texture_dump != nullptr) {
                const std::uint64_t dumped = texture_dump->old_hash() && first <= bytes ? TexturePack::old_hash(data, format, width, height, rgba.data()) : name;
                texture_dump->write(dumped, width, height, format, 0, rgba.data());
            }
            if (pack != nullptr && !pack->new_hash() && first <= bytes) name = TexturePack::old_hash(data, format, width, height, rgba.data());
            if (pack != nullptr && pack->has(name)) {
                t.replacement = name;
                drawn();
                if (use_ahead(t, levels, name)) return t.texture;
                if (const auto image = pack->get(name); image && replaced_in_list < kReplacedAList) {
                    use_replacement(t, *image, levels, name);
                    return t.texture;
                }
                t.waiting = true; // the title's own texture until the image has loaded
            }
        }
        gx.ActiveTexture(GL_TEXTURE5);
        gx.BindTexture(GL_TEXTURE_2D, t.texture);
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
        std::size_t at = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const std::uint32_t w = width >> level;
            const std::uint32_t h = height >> level;
            Pica::decode_texture(data + at, format, w, h, pixels.data());
            gx.TexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            ++stats.texture_uploads;
            stats.texture_pixels += w * h;
            at += static_cast<std::size_t>(w) * h * Pica::texture_bits(format) / 8;
        }
        gx.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(levels - 1));
        return t.texture;
    }

    void evict() {
        // Replacements past their budget: the longest unused go first, the ones of the last lists never.
        while (replaced_bytes > kReplacedBudget) {
            auto oldest = textures.end();
            for (auto it = textures.begin(); it != textures.end(); ++it) {
                if (it->second.replaced_bytes != 0 && it->second.used + 2 < list && (oldest == textures.end() || it->second.used < oldest->second.used)) oldest = it;
            }
            if (oldest == textures.end()) break;
            replaced_bytes -= oldest->second.replaced_bytes;
            gx.DeleteTextures(1, &oldest->second.texture);
            textures.erase(oldest);
        }
        if (textures.size() < 3000) {
            return;
        }
        for (auto it = textures.begin(); it != textures.end();) {
            if (it->second.used + 2000 < list) {
                replaced_bytes -= it->second.replaced_bytes;
                gx.DeleteTextures(1, &it->second.texture);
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
        const Pica::Gas gas = Pica::Gas::read(regs);
        b.gas = {{gas.scale, gas.slope, static_cast<float>(gas.function), gas.by_distance ? 1.0f : 0.0f}};
        b.modes = {{(update & 7) == 5, (update >> 16 & 1) != 0, gas.skipped ? 1 : gas.accumulates ? 2 : gas.masks ? 3 : 0, proc ? static_cast<std::int32_t>(std::min<std::uint32_t>(regs[kTextureConfig] >> 8 & 3, 2)) : -1}};
        // Unit 0's type: 1 projected, 2 a shadow map, 6 one made with an orthographic projection (no division by w).
        const std::uint32_t type0 = regs[kTextureUnits[0] + 2] >> 28 & 7;
        const std::int32_t unit0 = type0 == 3 ? 1 : type0 == 2 ? ((regs[kTextureShadow] & 1) != 0 ? 6 : 2) : 0;
        b.texturing = {{static_cast<std::int32_t>(units_on), (regs[kTextureConfig] >> 13 & 1) != 0, unit0, (regs[kDepthMapEnable] & 1) == 0}};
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

    // A draw as it goes to the context's thread: the shader's values, the vertices and their order, in a work room.
    struct DrawPacket {
        FragmentBlock block;
        const Pica::Vertex* vertices;
        std::size_t vertex_count;
        const std::uint32_t* order;
        std::size_t count;
        std::uint32_t topology;
        bool lit;
        int variant;
        float flip;
        std::uint64_t ring_end; // where the vertices end in the ring, counted from its start ever; 0 when copied
        // For the pictures between two (between.hpp).
        std::uint64_t key, place;
        bool world;
        std::size_t at; // which draw of its picture
    };

    using Clock = WorkThread::Clock;

    // The image over the screens (set_overlay), as present() hands it to the context's thread.
    struct Overlay {
        const void* pixels{}; // new pixels to upload, or null to keep the texture's
        int width{}, height{};
        float rect[4]{};      // left, bottom, right, top, from -1 to 1
        float dim{};
        bool shown{};
    };
    struct Shot {
        GLuint texture{};
        const std::uint8_t* rgb{};
        int width{}, height{};
        float left{}, bottom{}, right{}, top{};
        float source[4]{0, 0, 1, 1}; // the part of the screen shown, from its top left
        bool nearest{};              // shown with the nearest pixel, not smoothed (set_screen_filter)
        bool upright{};              // a texture with the screen's rows, not its columns
        bool top_screen{};           // the top screen's newest picture, or one before it (set_between)
        bool operator==(const Shot&) const = default;
    };
    static constexpr int kShots = 2 + kMaxViews;

    // A present, for the context's thread to take when it has the picture (show_due).
    struct Look {
        std::array<Shot, kShots> shots{};
        int count{};
        Overlay over{};
        std::vector<std::uint32_t> over_pixels;
        std::vector<std::uint8_t> rgb;
        std::string dump;
        int dump_waited{};
        bool top{}; // one of the shots is the top screen's
        bool changed{}, touch_changed{}; // what is shown beside it is not as it was
    };

    // The pictures between two of the title's (set_between). The context's thread keeps a picture's work until the transfer
    // that ends it, and plays it once for each picture wanted between it and the one before, with the vertices part of the way
    // (between.hpp), and once more as it is. Each goes to a texture of its own and to the window at its time, between two
    // passes: a pass says all the state it needs, so that nothing has to be put back.
    std::vector<DrawPacket*> stretch; // the main thread's: the draws since the last transfer
    bool stretch_begun{};
    int asked_steps = 0;
    std::uint64_t top_pictures{}, bottom_pictures{};
    std::array<std::uint32_t, 3> recent_tops{}; // where the title left the top screen's last pictures

    void new_stretch() {
        stretch.clear();
        stretch_begun = false;
        gx.sent.clear();
        gx.forget();
        bound_key = {};
    }

    void name_draw(DrawPacket& p, const std::array<std::uint32_t, 0x300>& regs, std::uint32_t units_on, bool world) const {
        const auto texture = [&](std::uint32_t unit) { return (units_on >> unit & 1) != 0 ? regs[kTextureUnits[unit] + 4] : 0u; };
        const std::uint32_t what[] = {regs[kColorAddress], static_cast<std::uint32_t>(p.vertex_count), static_cast<std::uint32_t>(p.count), p.topology, regs[kDepthColorMask],
                                      regs[kColorOperation], regs[kBlendFunc], regs[kTextureConfig] & 7, texture(0), texture(1), texture(2), regs[kVertexEntry], regs[kDimensions]};
        const std::uint32_t where[] = {regs[kAttributeBase], regs[kAttributeBase + 3], regs[kAttributeBase + 6], regs[kAttributeBase + 9], regs[kIndexBuffer], regs[kFirstVertex]};
        p.key = XXH3_64bits(what, sizeof what);
        p.place = XXH3_64bits(where, sizeof where);
        p.world = world;
    }

    struct Finished {
        DrawPacket* const* draws;
        std::size_t count;
        GLuint texture;
        int width, height;
        bool top; // the top screen's: the one with pictures between
        Clock::time_point made;
    };
    void end_picture(std::uint32_t to, const Shown& s) {
        Finished f{nullptr, stretch.size(), s.texture, static_cast<int>(s.width) * scale, static_cast<int>(s.height) * scale, s.height >= 400, Clock::now()};
        f.draws = work->copy(stretch.data(), stretch.size());
        Impl* self = this;
        work->end_stretch([self, f] { self->play_picture(f); });
        if (f.top) {
            ++top_pictures;
            if (std::find(recent_tops.begin(), recent_tops.end(), to) == recent_tops.end()) recent_tops[top_pictures % recent_tops.size()] = to;
        } else {
            ++bottom_pictures;
        }
        new_stretch();
    }

    // From here to still_waiting(), the context's thread.
    struct Lights {
        int count;
        LightBlock lights[8];
    };
    int steps = 1;       // pictures shown for each of the title's
    float between_at{};  // how far the pass is from the older picture to the newer, 0 for the newer one as it is
    bool keeps_vertices{}; // another pass needs them
    between::Pairs pairs;
    std::vector<between::Drawn> newer;
    std::vector<Lights> lights_now, lights_before;
    std::vector<Pica::Vertex> moved_vertices;
    DrawPacket moved_packet;
    double pass_ms = 1; // what a pass takes
    GLsync last_pass{};

    const DrawPacket& moved(const DrawPacket& p) {
        if (!pairs.blend(newer, p.at, between_at, moved_vertices)) return p;
        moved_packet = p;
        moved_packet.vertices = moved_vertices.data();
        moved_packet.ring_end = 0;
        // The lights are in the camera's space, as the surfaces are.
        if (const int o = pairs.partner(p.at); o >= 0 && p.lit) {
            const Lights& before = lights_before[static_cast<std::size_t>(o)];
            for (int i = 0; before.count == p.block.light_config.v[1] && i < before.count; ++i) {
                LightBlock& to = moved_packet.block.lights[i];
                const LightBlock& from = before.lights[i];
                for (const auto part : {&LightBlock::position, &LightBlock::direction, &LightBlock::spot}) {
                    for (int k = 0; k < 3; ++k) (to.*part).v[k] = (1 - between_at) * (from.*part).v[k] + between_at * (to.*part).v[k];
                }
            }
        }
        return moved_packet;
    }

    void play_picture(const Finished& f) {
        if (!f.top) {
            if (work->whole()) work->play(true, true);
            return;
        }
        struct Finish { // whoever waits for the picture is told when all of it is there
            Impl* self;
            ~Finish() {
                {
                    const std::lock_guard lock(self->looks_mutex);
                    ++self->finished_tops;
                }
                self->looks_changed.notify_all();
            }
        } finish{this};
        if (!work->whole()) { // it was drawn as it came
            pairs.forget();
            lights_before.clear();
            ready.push_back(copy_out(f));
            schedule(f.made);
            return;
        }
        newer.clear();
        lights_now.resize(f.count);
        for (std::size_t i = 0; i < f.count; ++i) {
            DrawPacket& p = *f.draws[i];
            p.at = i;
            between::Drawn d{p.key, p.place, p.vertices, p.vertex_count, p.world};
            if (between::is_label(d)) d.label = true, d.key = between::letter(d);
            newer.push_back(d);
            lights_now[i].count = p.lit ? p.block.light_config.v[1] : 0;
            if (p.lit) std::copy(std::begin(p.block.lights), std::end(p.block.lights), lights_now[i].lights);
        }
        // As many as there is time for; none while the graphics card is still at the last picture's.
        int passes = std::clamp(static_cast<int>(kPictureMs * 0.85 / std::max(pass_ms, 0.1)), 1, steps);
        if (last_pass != nullptr) {
            if (gl.ClientWaitSync(last_pass, GL_SYNC_FLUSH_COMMANDS_BIT, 0) == GL_TIMEOUT_EXPIRED) passes = 1;
            gl.DeleteSync(last_pass);
        }
        if (!pairs.match(newer)) passes = 1;
        bool first = true;
        const auto pass = [&](bool last) {
            still_waiting();
            const auto began = Clock::now();
            work->play(first, last);
            first = false;
            ready.push_back(copy_out(f));
            pass_ms += (std::chrono::duration<double, std::milli>(Clock::now() - began).count() - pass_ms) * 0.1;
        };
        keeps_vertices = true;
        for (int i = 1; i < passes; ++i) {
            between_at = static_cast<float>(i) / static_cast<float>(passes);
            pass(false);
        }
        between_at = 0;
        keeps_vertices = false;
        pairs.keep(newer);
        std::swap(lights_now, lights_before);
        pass(true);
        last_pass = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        schedule(f.made);
    }

    // The textures pictures wait in until they are shown.
    struct Waiting {
        GLuint texture{};
        int width{}, height{};
        bool used{};
    };
    std::vector<Waiting> waiting;
    GLuint out_from{}, out_to{};
    void release(int i) {
        if (i >= 0) waiting[static_cast<std::size_t>(i)].used = false;
    }
    int copy_out(const Finished& f) {
        auto it = std::find_if(waiting.begin(), waiting.end(), [](const Waiting& w) { return !w.used; });
        if (it == waiting.end()) it = waiting.emplace(waiting.end());
        Waiting& w = *it;
        w.used = true;
        if (out_from == 0) {
            gl.GenFramebuffers(1, &out_from);
            gl.GenFramebuffers(1, &out_to);
        }
        if (w.width != f.width || w.height != f.height) {
            if (w.texture == 0) gl.GenTextures(1, &w.texture);
            w.width = f.width;
            w.height = f.height;
            gl.ActiveTexture(GL_TEXTURE5);
            gl.BindTexture(GL_TEXTURE_2D, w.texture);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, f.width, f.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            plain_filter(gl);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        }
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, out_from);
        gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f.texture, 0);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, out_to);
        gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, w.texture, 0);
        gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl.BlitFramebuffer(0, 0, f.width, f.height, 0, 0, f.width, f.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        return static_cast<int>(it - waiting.begin());
    }

    // What goes to the window and when.
    struct Show {
        Clock::time_point due;
        int picture;
        std::string dump;
    };
    static constexpr double kPictureMs = 2000 / 59.83; // two refreshes of the console
    std::vector<int> ready; // the picture just drawn, last, and those before it
    std::deque<Show> shows;
    int on_screen = -1;
    Clock::time_point pace{}; // when the last picture was made, had they come evenly
    double delay = 0;         // from there to showing the first of its pictures, in milliseconds

    // When each of `ready` is shown: a picture as long after the one before as the others, whatever the title and the drawing
    // take. The title's own comes last, the more so the more there are between.
    void schedule(Clock::time_point made) {
        using Ms = std::chrono::duration<double, std::milli>;
        const auto after = [](double ms) { return std::chrono::duration_cast<Clock::duration>(Ms(ms)); };
        const double off = Ms(made - pace).count() - kPictureMs;
        pace = std::fabs(off) < 25 ? pace + after(kPictureMs + off * 0.1) : made;
        // As late as the slowest of the last seconds was drawn, a stop of the game's own aside.
        const double late = Ms(Clock::now() - pace).count() + 0.5;
        delay = std::max(late < 25 ? late : 0, delay - 0.05);
        if (!look.top) {
            for (const int p : ready) release(p);
        } else {
            for (std::size_t i = 0; i < ready.size(); ++i) {
                std::string dump = look.dump;
                if (!dump.empty() && i + 1 != ready.size()) dump.insert(dump.rfind('.'), "_before" + std::to_string(i + 1));
                shows.push_back({pace + after(delay + kPictureMs * static_cast<double>(i) / static_cast<double>(ready.size())), ready[i], std::move(dump)});
            }
            look.dump.clear();
        }
        ready.clear();
    }

    // Takes what present() left, shows what is due, and says when the next one is.
    std::optional<Clock::time_point> show_due() {
        for (;;) {
            Look next;
            {
                const std::lock_guard lock(looks_mutex);
                if (looks.empty()) break;
                next = std::move(looks.front());
                looks.pop_front();
            }
            take_look(std::move(next));
        }
        while (!shows.empty()) {
            const auto now = Clock::now();
            if (const auto left = shows.front().due - now; left > std::chrono::microseconds(1500)) return shows.front().due - std::chrono::microseconds(1200);
            else if (left > Clock::duration::zero()) SDL_DelayPrecise(static_cast<Uint64>(std::chrono::duration_cast<std::chrono::nanoseconds>(left).count()));
            Show s = std::move(shows.front());
            shows.pop_front();
            if (s.dump.empty() && !shows.empty() && shows.front().due <= now) { // too late for this one
                release(s.picture);
                continue;
            }
            release(std::exchange(on_screen, s.picture));
            show_again(s.dump);
        }
        return std::nullopt;
    }
    // A pass is about to begin: what would be due in its middle is shown first.
    void still_waiting() {
        while (const auto next = show_due()) {
            if (*next - Clock::now() > std::chrono::duration<double, std::milli>(pass_ms * 1.2)) return;
            std::this_thread::sleep_until(*next);
        }
    }

    void take_look(Look&& next) {
        if (next.over.shown && !next.over_pixels.empty()) {
            next.over.pixels = reinterpret_cast<const std::uint8_t*>(next.over_pixels.data());
            gl.ActiveTexture(GL_TEXTURE0);
            upload_overlay(next.over);
            next.over.pixels = nullptr;
        }
        for (int i = 0; i < next.count; ++i) { // a screen in memory: its bytes do not stay
            Shot& shot = next.shots[static_cast<std::size_t>(i)];
            if (shot.rgb == nullptr) continue;
            GLuint& to = upright[static_cast<std::size_t>(i)];
            if (to == 0) gl.GenTextures(1, &to);
            gl.ActiveTexture(GL_TEXTURE0);
            gl.BindTexture(GL_TEXTURE_2D, to);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, shot.width, shot.height, 0, GL_RGB, GL_UNSIGNED_BYTE, shot.rgb);
            plain_filter(gl);
            shot.rgb = nullptr;
            shot.texture = to;
            shot.upright = true;
        }
        next.rgb.clear();
        // A picture of the window is of the next the title makes, with those before it, unless it makes none.
        if (next.dump.empty() && !look.dump.empty()) {
            next.dump = std::move(look.dump);
            next.dump_waited = look.dump_waited + 1;
        }
        touch_waits = touch_waits || next.touch_changed;
        look = std::move(next);
        if (!look.top) { // a film, or a screen the title fills itself
            for (const Show& s : shows) release(s.picture);
            shows.clear();
        }
        // The touch screen's pictures go with the top one's, unless there are none.
        const bool alone = touch_waits && Clock::now() - last_shown > std::chrono::milliseconds(50);
        const bool dumps = !look.dump.empty() && (!look.top || look.dump_waited > 8);
        if (dumps || (shows.empty() && (look.changed || alone))) show_again(dumps ? std::exchange(look.dump, {}) : std::string());
    }

    void show_again(const std::string& dump) {
        touch_waits = false;
        std::array<Shot, kShots> shots = look.shots;
        for (Shot& s : shots) {
            if (s.top_screen && on_screen >= 0) s.texture = waiting[static_cast<std::size_t>(on_screen)].texture;
        }
        present_now(shots.data(), look.count, dump.empty() ? nullptr : dump.c_str(), look.over);
    }

    // What is left of it all, when the title's own pictures are shown as they come again.
    void forget_pictures() {
        shows.clear();
        ready.clear();
        on_screen = -1;
        pairs.forget();
        for (Waiting& w : waiting) {
            if (w.texture != 0) gl.DeleteTextures(1, &w.texture);
        }
        waiting.clear();
    }

    void set_between(int pictures_each) {
        if (pictures_each == asked_steps) return;
        asked_steps = pictures_each;
        if (work->holding()) work->run_held();
        work->hold(false);
        work->run_now([&] {
            forget_pictures();
            steps = std::max(pictures_each, 1);
        });
        work->set_idle(pictures_each != 0 ? [this] { return show_due(); } : std::function<std::optional<Clock::time_point>()>{});
        {
            const std::lock_guard lock(looks_mutex);
            looks.clear();
            finished_tops = top_pictures;
        }
        recent_tops = {};
        last_shots = {};
        work->hold(pictures_each != 0);
        new_stretch();
    }

    // The ring the shading threads write vertices into (vertex_room): the main thread hands out room in order, and the
    // context's thread takes it back in the same order once a draw's vertices are in the graphics card's buffer.
    // Positions count vertices from the start ever, so that full and empty are told apart.
    static constexpr std::size_t kRingVertices = 1u << 19; // 46 MB
    std::unique_ptr<Pica::Vertex[]> ring = std::make_unique<Pica::Vertex[]>(kRingVertices);
    std::uint64_t ring_given{};                 // main thread
    std::atomic<std::uint64_t> ring_taken_back{}; // the context's thread
    std::deque<std::pair<const Pica::Vertex*, std::uint64_t>> ring_rooms; // given, not yet drawn: where, and its end

    Pica::Vertex* vertex_room(std::size_t count) {
        if (count == 0 || count > kRingVertices / 4) return nullptr;
        std::uint64_t at = ring_given;
        if (at % kRingVertices + count > kRingVertices) {
            at += kRingVertices - at % kRingVertices; // not across the end: the rest of the lap stays unused
        }
        // Full: the vector is used instead. Waiting could wait for draws of this same list, not sent yet.
        if (at + count - ring_taken_back.load(std::memory_order_acquire) > kRingVertices) return nullptr;
        ring_given = at + count;
        Pica::Vertex* room = ring.get() + at % kRingVertices;
        ring_rooms.emplace_back(room, ring_given);
        return room;
    }

    void give_back(const DrawPacket& p) {
        if (p.ring_end != 0 && !keeps_vertices) ring_taken_back.store(p.ring_end, std::memory_order_release);
    }

    // The buffers the draws' values, vertices and triangles stream through. With buffer storage (OpenGL 4.4) each is
    // mapped once and written in place, a quarter at a time: a quarter's fence, set when the writes move on from it, is
    // waited for before they come back, so nothing the card may still read is written over, and a write never straddles
    // two quarters. Writing with BufferSubData into a buffer the card is reading made the driver stage and order every
    // write: a village frame of some 700 draws ran at 55 fps for that alone, 90 without the vertices' writes.
    // Without it (or with MHF_GL_NO_STORAGE), each write maps its own stretch without waiting for the card, which reads
    // others, and a full buffer is orphaned.
    struct Ring {
        GLuint buffer{};
        std::size_t size{};
        std::byte* bytes{};
        std::size_t at{};
        std::size_t quarter{};
        std::array<GLsync, 4> fences{};
    };
    Ring vertex_ring, index_ring, uniform_ring;
    bool rings_mapped{};
#if defined(MHF_GLES)
    bool border_clamp{}; // the context's thread finds it out before anything is drawn
#else
    static constexpr bool border_clamp = true;
#endif
    Float4 lod_bias{};

#if defined(MHF_GLES)
    static constexpr const char* kBufferStorage = "glBufferStorageEXT";
#else
    static constexpr const char* kBufferStorage = "glBufferStorage";
#endif

    void map_rings(bool storage) {
        using Storage = void(APIENTRY*)(GLenum, GLsizeiptr, const void*, GLbitfield);
        const auto buffer_storage_call = storage ? reinterpret_cast<Storage>(SDL_GL_GetProcAddress(kBufferStorage)) : nullptr;
        const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        const auto make = [&](Ring& ring, GLuint buffer, GLenum target, std::size_t size) {
            ring = {};
            ring.buffer = buffer;
            ring.size = size;
            gl.BindBuffer(target, buffer);
            if (buffer_storage_call != nullptr) {
                buffer_storage_call(target, static_cast<GLsizeiptr>(size), nullptr, flags);
                ring.bytes = static_cast<std::byte*>(gl.MapBufferRange(target, 0, static_cast<GLsizeiptr>(size), flags));
            }
            return ring.bytes != nullptr;
        };
        rings_mapped = buffer_storage_call != nullptr && make(vertex_ring, vertex_buffer, GL_ARRAY_BUFFER, kVertexRing) &&
                       make(index_ring, index_buffer, GL_ELEMENT_ARRAY_BUFFER, kIndexRing) &&
                       make(uniform_ring, uniform_buffer, GL_UNIFORM_BUFFER, kUniformRing);
        if (!rings_mapped && buffer_storage_call != nullptr) { // a buffer made with storage cannot be made again: new names
            const GLuint old[3] = {vertex_buffer, index_buffer, uniform_buffer};
            using Delete = void(APIENTRY*)(GLsizei, const GLuint*);
            if (const auto delete_buffers = reinterpret_cast<Delete>(SDL_GL_GetProcAddress("glDeleteBuffers"))) delete_buffers(3, old);
            gl.GenBuffers(1, &vertex_buffer);
            gl.GenBuffers(1, &index_buffer);
            gl.GenBuffers(1, &uniform_buffer);
        }
        if (!rings_mapped) {
            gl.BindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
            gl.BufferData(GL_ARRAY_BUFFER, kVertexRing, nullptr, GL_STREAM_DRAW);
            gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, index_buffer);
            gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, kIndexRing, nullptr, GL_STREAM_DRAW);
            gl.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
            gl.BufferData(GL_UNIFORM_BUFFER, kUniformRing, nullptr, GL_STREAM_DRAW);
        }
        std::printf("OpenGL: draws stream through %s\n", rings_mapped ? "mapped buffers" : "buffer updates");
    }

    // The most one write into a ring may take: a quarter, less room for its alignment.
    static constexpr std::size_t ring_room(std::size_t size) { return size / 4 - 4096; }

    // Where `length` bytes went in the ring, at a multiple of `align`.
    std::size_t put(Ring& r, const void* data, std::size_t length, std::size_t align) {
        const std::size_t part = r.size / 4;
        std::size_t at = (r.at + align - 1) / align * align;
        if (at + length > (r.quarter + 1) * part) { // on to the next quarter, from its start
            r.fences[r.quarter] = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            r.quarter = (r.quarter + 1) % 4;
            if (GLsync& fence = r.fences[r.quarter]; fence != nullptr) {
                gl.ClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, ~GLuint64{0});
                gl.DeleteSync(fence);
                fence = nullptr;
            }
            at = (r.quarter * part + align - 1) / align * align;
        }
        std::memcpy(r.bytes + at, data, length);
        r.at = at + length;
        return at;
    }

    // A write into a buffer that is not mapped for good, where nothing was written since it was last orphaned.
    void put_unmapped(GLenum target, std::size_t at, const void* data, std::size_t length) {
        void* room = gl.MapBufferRange(target, static_cast<GLintptr>(at), static_cast<GLsizeiptr>(length),
                                       GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (room != nullptr) {
            std::memcpy(room, data, length);
            if (gl.UnmapBuffer(target) == GL_TRUE) return;
        }
        gl.BufferSubData(target, static_cast<GLintptr>(at), static_cast<GLsizeiptr>(length), data);
    }

    // On the context's thread: a draw's values, triangles and vertices into the rings, and the draw.
    void draw_now(const DrawPacket& packet) {
        const DrawPacket& p = between_at > 0 ? moved(packet) : packet;
        const auto [use, flip_at] = program_for(p.variant);
        if (use != bound_program) {
            gl.UseProgram(use);
            bound_program = use;
        }
#if defined(MHF_GLES)
        const bool own_depth = p.block.texturing.v[3] != 0; // a depth by w: the shader writes it
        gl.Uniform4f(flip_at, p.flip, own_depth ? 1.0f : p.block.depth.v[0], own_depth ? 1.0f : p.block.depth.v[1], 0.0f);
#else
        gl.Uniform1f(flip_at, p.flip);
#endif
        std::size_t uniform_offset = 0;
        if (rings_mapped) {
            uniform_offset = put(uniform_ring, &p.block, sizeof p.block, uniform_stride);
        } else {
            if (uniform_at + uniform_stride > kUniformRing) {
                gl.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
                gl.BufferData(GL_UNIFORM_BUFFER, kUniformRing, nullptr, GL_STREAM_DRAW);
                uniform_at = 0;
            }
            gl.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
            put_unmapped(GL_UNIFORM_BUFFER, uniform_at, &p.block, sizeof p.block);
            uniform_offset = uniform_at;
            uniform_at += uniform_stride;
        }
        gl.BindBufferRange(GL_UNIFORM_BUFFER, 0, uniform_buffer, static_cast<GLintptr>(uniform_offset), sizeof p.block);

        // The triangles, as a list: strips and fans do not survive the quaternions below.
        const std::uint32_t topology = p.topology;
        const std::uint32_t* order = p.order;
        indices.clear();
        const std::size_t count = p.count;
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
            indices.assign(order, order + count / 3 * 3);
        }
        if (indices.empty()) {
            give_back(p);
            return;
        }

        // A surface's quaternions have to be on one side within a triangle, or they interpolate the long way round.
        const Pica::Vertex* vertices = p.vertices;
        std::size_t vertex_count = p.vertex_count;
        if (p.lit) {
            bool opposed = false;
            const auto along = [&](std::uint32_t a, std::uint32_t b) {
                const auto& u = vertices[a].quaternion;
                const auto& q = vertices[b].quaternion;
                return u[0] * q[0] + u[1] * q[1] + u[2] * q[2] + u[3] * q[3];
            };
            for (std::size_t i = 0; i + 2 < indices.size() && !opposed; i += 3) {
                opposed = along(indices[i], indices[i + 1]) < 0 || along(indices[i], indices[i + 2]) < 0;
            }
            if (opposed) {
                turned.assign(p.vertices, p.vertices + p.vertex_count);
                const std::size_t triangles = indices.size();
                for (std::size_t i = 0; i + 2 < triangles; i += 3) {
                    for (std::size_t k = 1; k < 3; ++k) {
                        if (along(indices[i], indices[i + k]) < 0) {
                            Pica::Vertex v = p.vertices[indices[i + k]];
                            for (float& c : v.quaternion) {
                                c = -c;
                            }
                            indices[i + k] = static_cast<std::uint32_t>(turned.size());
                            turned.push_back(v);
                        }
                    }
                }
                vertices = turned.data();
                vertex_count = turned.size();
            }
        }

        const std::size_t vertex_bytes = vertex_count * sizeof(Pica::Vertex);
        const std::size_t index_bytes = indices.size() * sizeof(std::uint32_t);
        const std::size_t vertex_room = rings_mapped ? ring_room(kVertexRing) : kVertexRing;
        const std::size_t index_room = rings_mapped ? ring_room(kIndexRing) : kIndexRing;
        if (indices.empty() || vertex_bytes > vertex_room || index_bytes > index_room) {
            give_back(p);
            return;
        }
        std::size_t vertex_offset = 0;
        std::size_t index_offset = 0;
        // OpenGL ES 3.0 draws from no other vertex than the first: the triangles count from the buffer's start there.
        const auto place_indices = [&](std::size_t offset) {
#if defined(MHF_GLES)
            const auto base = static_cast<std::uint32_t>(offset / sizeof(Pica::Vertex));
            for (std::uint32_t& i : indices) i += base;
#else
            (void)offset;
#endif
        };
        if (rings_mapped) {
            vertex_offset = put(vertex_ring, vertices, vertex_bytes, sizeof(Pica::Vertex));
            give_back(p);
            place_indices(vertex_offset);
            index_offset = put(index_ring, indices.data(), index_bytes, sizeof(std::uint32_t));
        } else {
            if (vertex_at + vertex_bytes > kVertexRing) {
                gl.BufferData(GL_ARRAY_BUFFER, kVertexRing, nullptr, GL_STREAM_DRAW);
                vertex_at = 0;
            }
            if (index_at + index_bytes > kIndexRing) {
                gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, kIndexRing, nullptr, GL_STREAM_DRAW);
                index_at = 0;
            }
            put_unmapped(GL_ARRAY_BUFFER, vertex_at, vertices, vertex_bytes);
            give_back(p);
            place_indices(vertex_at);
            put_unmapped(GL_ELEMENT_ARRAY_BUFFER, index_at, indices.data(), index_bytes);
            vertex_offset = vertex_at;
            index_offset = index_at;
            vertex_at += (vertex_bytes + sizeof(Pica::Vertex) - 1) / sizeof(Pica::Vertex) * sizeof(Pica::Vertex);
            index_at += index_bytes;
        }
#if defined(MHF_GLES)
        gl.DrawElements(GL_TRIANGLES, static_cast<GLsizei>(indices.size()), GL_UNSIGNED_INT, reinterpret_cast<const void*>(index_offset));
#else
        gl.DrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(indices.size()), GL_UNSIGNED_INT, reinterpret_cast<const void*>(index_offset),
                                  static_cast<GLint>(vertex_offset / sizeof(Pica::Vertex)));
#endif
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

        // How many triangles: strips and fans become lists on the context's thread (draw_now).
        const std::uint32_t topology = input.list ? 0 : regs[kPrimitiveConfig] >> 8 & 3;
        const std::size_t count = input.order->size();
        const std::size_t triangles = topology == 1 || topology == 2 ? (count >= 3 ? count - 2 : 0) : count / 3;
        if (triangles == 0) {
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
        // The shadow mode draws the nearest depth of each pixel into the color buffer instead of a color (here into the
        // surface's depth texture), with no depth buffer of the title's.
        const bool shadow_pass = (regs[kColorOperation] & 3) == 3;
        // Gas adds up a density by its distance to what is drawn: the shader reads the depth buffer, which is then a
        // texture and not attached, and makes the depth test itself.
        const bool gas_pass = Pica::Gas::read(regs).accumulates;
        const Surface* behind_gas = nullptr;
        if (gas_pass) {
            Surface& z = surface((regs[kDepthAddress] & 0x0FFFFFFF) << 3, buffer_width, buffer_height, depth_format, true);
            if (z.behind || z.filled) {
                load(z);
            }
            behind_gas = &z;
        }
        Surface* depth = nullptr;
        if (!shadow_pass && !gas_pass && (depth_test || depth_writes || stencil)) {
            depth = &surface((regs[kDepthAddress] & 0x0FFFFFFF) << 3, buffer_width, buffer_height, depth_format, true);
        }
        if (color.behind && !color.filled) {
            load(color);
        }
        if (depth != nullptr && depth->behind && !depth->filled) {
            load(*depth);
        }

        // Textures first: a copy of the target goes through framebuffers of its own.
        std::uint32_t units_on = 0;
        lod_bias = {};
        const bool shadow_lookup = (regs[kTextureUnits[0] + 2] >> 28 & 7) == 2;
        Float4 shadow{};
        for (std::uint32_t unit = 0; unit < 3; ++unit) {
            if (unit == 0 && shadow_lookup && (regs[kTextureConfig] & 1) != 0) {
                // A shadow map: its depths, compared in the shader with the light's distance (pica_gl_shaders.hpp).
                const Surface* map = shadow_map(input);
                gx.ActiveTexture(GL_TEXTURE0);
                gx.BindTexture(GL_TEXTURE_2D, blank);
                gx.BindSampler(0, 0);
                gx.ActiveTexture(GL_TEXTURE6);
                gx.BindTexture(GL_TEXTURE_2D, map != nullptr ? map->shadow_depth : blank_depth);
                const std::uint32_t border = regs[kTextureUnits[0]];
                const std::uint32_t border_depth = (border & 0xFF) << 16 | (border >> 8 & 0xFF) << 8 | (border >> 16 & 0xFF);
                const Float4 border_color{{static_cast<float>(border_depth) / 16777215.0f, 0.0f, 0.0f, 0.0f}};
                if (border_clamp) gx.SamplerParameterfv(shadow_sampler, GL_TEXTURE_BORDER_COLOR, border_color.v);
                shadow = {{static_cast<float>(regs[kTextureShadow] & 0xFFFFFE) / 16777215.0f, map != nullptr ? 1.0f : 0.0f,
                           static_cast<float>(border_depth) / 16777215.0f, static_cast<float>(border >> 24) / 255.0f}};
                units_on |= 1;
                continue;
            }
            if ((regs[kTextureConfig] >> unit & 1) != 0 && bind_texture(input, unit, color)) {
                units_on |= 1u << unit;
            } else {
                gx.ActiveTexture(GL_TEXTURE0 + unit);
                gx.BindTexture(GL_TEXTURE_2D, blank);
                gx.BindSampler(unit, 0);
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

        // Where it is drawn.
        const bool shadow_write = !shadow_pass && depth == nullptr && color.shadow_depth != 0; // an ordinary draw over a shadow map
        const GLuint depth_texture = shadow_pass || shadow_write ? shadow_depth_of(color) : depth != nullptr ? depth->texture : 0;
        const std::tuple<GLuint, GLuint> key{color.texture, depth_texture};
        if (bound_key != key) {
            auto [it, fresh] = framebuffers.try_emplace(key);
            if (fresh) {
                gx.GenFramebuffers(1, &it->second);
                gx.BindFramebuffer(GL_FRAMEBUFFER, it->second);
                gx.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color.texture, 0);
                if (depth_texture != 0) {
                    gx.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth_texture, 0);
                }
            }
            gx.BindFramebuffer(GL_FRAMEBUFFER, it->second);
            bound_key = key;
            ++stats.framebuffer_switches;
        }
        if (color.filled || (depth != nullptr && depth->filled)) clear_filled(color, depth);
        const int y0 = flip ? static_cast<int>(buffer_height) - static_cast<int>(std::lround(vy + vh)) : static_cast<int>(std::lround(vy));
        gx.Viewport(static_cast<GLint>(std::lround(vx)) * scale, y0 * scale, static_cast<GLsizei>(std::lround(vw)) * scale, static_cast<GLsizei>(std::lround(vh)) * scale);
        // What happens around the shader.
        const std::uint32_t cull = regs[kFaceCulling] & 3;
        if (cull == 1 || cull == 2) {
            gx.Enable(GL_CULL_FACE);
            gx.FrontFace(GL_CCW);
            gx.CullFace((cull == 1) != flip ? GL_FRONT : GL_BACK);
        } else {
            gx.Disable(GL_CULL_FACE);
        }
        const bool color_on = regs[kColorWrite] != 0;
        const std::uint32_t color_mask = mask >> 8;
        gx.ColorMask(color_on && (color_mask & 1) != 0, color_on && (color_mask & 2) != 0, color_on && (color_mask & 4) != 0, color_on && (color_mask & 8) != 0);
        if (shadow_pass) {
            // The nearest depth wins, as the hardware keeps the smaller one. The casters' intensity (the combiner's
            // green) is not kept: the shadow is whole wherever something is nearer, as with MH4U's casters, all 0.
            gx.ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            gx.Enable(GL_DEPTH_TEST);
            gx.DepthFunc(GL_LESS);
            gx.DepthMask(GL_TRUE);
        }
        if (shadow_write) {
            gx.Enable(GL_DEPTH_TEST);
            gx.DepthFunc(GL_ALWAYS);
            gx.DepthMask(GL_TRUE);
        }
        if (shadow_pass || shadow_write) {
            if (color.shadow_stale) {
                gx.ClearDepth(1.0);
                gx.Clear(GL_DEPTH_BUFFER_BIT);
                color.shadow_stale = false;
            }
        } else if (depth != nullptr) {
            gx.Enable(GL_DEPTH_TEST);
            gx.DepthFunc(depth_test ? compare_function(mask >> 4 & 7) : GL_ALWAYS);
            gx.DepthMask(depth_writes);
        } else {
            gx.Disable(GL_DEPTH_TEST);
        }
        if (depth != nullptr && stencil && !shadow_pass) {
            gx.Enable(GL_STENCIL_TEST);
            gx.StencilFunc(stencil_test ? compare_function(test >> 4 & 7) : GL_ALWAYS, static_cast<GLint>(test >> 16 & 0xFF), test >> 24 & 0xFF);
            gx.StencilOp(stencil_op(ops), stencil_op(ops >> 4), stencil_op(ops >> 8));
            gx.StencilMask(writable ? test >> 8 & 0xFF : 0);
        } else {
            gx.Disable(GL_STENCIL_TEST);
        }
        const std::uint32_t logic = regs[kLogicOp] & 15;
        if ((regs[kColorOperation] & 0x100) != 0 && !gas_pass) {
            const std::uint32_t blend = regs[kBlendFunc];
            gx.Disable(GL_COLOR_LOGIC_OP);
            gx.Enable(GL_BLEND);
            gx.BlendEquationSeparate(blend_equation(blend), blend_equation(blend >> 8));
            gx.BlendFuncSeparate(blend_factor(blend >> 16), blend_factor(blend >> 20), blend_factor(blend >> 24), blend_factor(blend >> 28));
            const Float4 constant = unpack(regs[kBlendColor]);
            gx.BlendColor(constant.v[0], constant.v[1], constant.v[2], constant.v[3]);
        } else {
            gx.Disable(GL_BLEND);
            if (logic != 3 && !gas_pass) {
#if defined(MHF_GLES)
                if (logic == 6) gx.ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); // "leave it as it is"
#endif
                gx.Enable(GL_COLOR_LOGIC_OP);
                gx.LogicOp(logic_op(logic));
            } else {
                gx.Disable(GL_COLOR_LOGIC_OP);
            }
        }

        // The shader's values.
        std::memset(&block, 0, sizeof block);
        fill_block(input, block, lit, lighting, units_on);
        block.shadow = shadow;
        block.lod_bias = lod_bias;
        if (behind_gas != nullptr) {
            gx.ActiveTexture(GL_TEXTURE7);
            gx.BindTexture(GL_TEXTURE_2D, behind_gas->texture);
            block.gas_depth = {{depth_test ? 1 : 0, static_cast<std::int32_t>(mask >> 4 & 7), 0, 0}};
        }
        if (shadow_write) {
            block.texturing.v[0] |= 8; // the depth it writes is its color (pica_gl_shaders.hpp)
        }
        const int variant = variant_for(block);

        // The values, the vertices and their order go to the context's thread in one piece, where the triangles are
        // made and drawn (draw_now).
        const std::size_t vertex_count = input.vertex_count;
        // Vertices shaded into the ring go as they are; the ring is taken back up to their end once they are drawn.
        std::uint64_t ring_end = 0;
        const auto given = std::find_if(ring_rooms.begin(), ring_rooms.end(), [&](const auto& r) { return r.first == input.vertex_data; });
        if (given != ring_rooms.end()) {
            ring_end = given->second;
            ring_rooms.erase(ring_rooms.begin(), given + 1); // with the room of draws before it that were never sent
        }
        const std::size_t copied = ring_end != 0 ? 0 : vertex_count;
        auto* room = static_cast<std::byte*>(work->room(sizeof(DrawPacket) + copied * sizeof(Pica::Vertex) + count * sizeof(std::uint32_t)));
        auto* packet = new (room) DrawPacket;
        packet->block = block;
        auto* vertices = reinterpret_cast<Pica::Vertex*>(room + sizeof(DrawPacket));
        std::memcpy(vertices, input.vertex_data, copied * sizeof(Pica::Vertex));
        auto* order = reinterpret_cast<std::uint32_t*>(vertices + copied);
        std::memcpy(order, input.order->data(), count * sizeof(std::uint32_t));
        packet->vertices = ring_end != 0 ? input.vertex_data : vertices;
        packet->ring_end = ring_end;
        packet->vertex_count = vertex_count;
        packet->order = order;
        packet->count = count;
        packet->topology = topology;
        packet->lit = lit;
        packet->variant = variant;
        packet->flip = flip ? -1.0f : 1.0f;
        if (work->holding()) {
            name_draw(*packet, regs, units_on, depth_test || shadow_pass);
            stretch.push_back(packet);
            stretch_begun = true;
        }
        Impl* self = this;
        work->post([self, packet] { self->draw_now(*packet); });
        ++stats.draws;
        if (timing_draws) {
            char note[200];
            std::snprintf(note, sizeof note, "draw: %zu indices, %zu vertices, viewport %.0fx%.0f into %ux%u format %u%s, %s, textures %u, %s, variant %d",
                          triangles * 3, vertex_count, static_cast<double>(vw), static_cast<double>(vh), color.width, color.height, color.format,
                          depth != nullptr ? " with depth" : "", lit ? "lit" : "unlit", units_on,
                          (regs[kColorOperation] & 0x100) != 0 ? "blended" : logic != 3 ? "logic op" : "opaque", variant);
            mark(note);
        }
        work->submit_some();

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

    // A screen as it goes to the window: the texture of a picture kept here, or else its RGB bytes, and where it goes,
    // in OpenGL's -1 to 1 from the bottom left.
    std::mutex looks_mutex;
    std::condition_variable looks_changed;
    std::deque<Look> looks;
    std::uint64_t finished_tops{};
    std::array<Shot, kShots> last_shots{};
    std::uint64_t last_bottoms{};
    Look look; // the context's thread's: the last one taken
    bool touch_waits{};
    std::array<GLuint, kShots> upright{};

    // Leaves a present for the context's thread, and waits while the picture before the last is still being drawn.
    void post_look(Look&& next) {
        std::unique_lock lock(looks_mutex);
        if (!looks.empty()) { // not taken yet: this one in its place
            Look& before = looks.back();
            if (next.over_pixels.empty()) next.over_pixels = std::move(before.over_pixels);
            if (next.dump.empty()) next.dump = std::move(before.dump);
            next.changed = next.changed || before.changed;
            next.touch_changed = next.touch_changed || before.touch_changed;
            before = std::move(next);
        } else {
            looks.push_back(std::move(next));
        }
        lock.unlock();
        work->poke();
        const auto began = Clock::now();
        lock.lock();
        looks_changed.wait(lock, [this] { return finished_tops + 1 >= top_pictures; });
        stats.present_wait_us += static_cast<std::size_t>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - began).count());
    }

    void draw_screen(const Shot& shot) {
        gl.BindSampler(0, shot.nearest ? nearest_sampler : 0);
        if (shot.texture != 0) {
            gl.BindTexture(GL_TEXTURE_2D, shot.texture);
        } else if (shot.rgb != nullptr) {
            gl.BindTexture(GL_TEXTURE_2D, picture);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, shot.width, shot.height, 0, GL_RGB, GL_UNSIGNED_BYTE, shot.rgb);
            plain_filter(gl);
        } else {
            return;
        }
        gl.Uniform1i(turned_location, shot.texture != 0 && !shot.upright ? 1 : 0);
        gl.Uniform4f(rect_location, shot.left, shot.bottom, shot.right, shot.top);
        gl.Uniform4f(source_location, shot.source[0], shot.source[1], shot.source[2], shot.source[3]);
        gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // The image over the screens: everything else darkened by `dim` (the constant blend colour scales what is there), then
    // the image blended over it.
    void upload_overlay(const Overlay& over) {
        if (overlay_texture == 0) gl.GenTextures(1, &overlay_texture);
        gl.BindTexture(GL_TEXTURE_2D, overlay_texture);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, over.width, over.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, over.pixels);
        plain_filter(gl);
    }
    void draw_overlay(const Overlay& over) {
        if (over.pixels != nullptr) upload_overlay(over);
        if (!over.shown || overlay_texture == 0) return;
        gl.UseProgram(overlay_program);
        gl.BindTexture(GL_TEXTURE_2D, overlay_texture);
        gl.Uniform1i(overlay_turned_location, 0);
        gl.Uniform4f(overlay_source_location, 0, 0, 1, 1);
        gl.Enable(GL_BLEND);
        gl.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        if (over.dim > 0) {
            const float keep = 1.0f - over.dim;
            gl.BlendColor(keep, keep, keep, 1);
            gl.BlendFuncSeparate(GL_ZERO, GL_CONSTANT_COLOR, GL_ZERO, GL_ONE);
            gl.Uniform4f(overlay_rect_location, -1, -1, 1, 1);
            gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        gl.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl.Uniform4f(overlay_rect_location, over.rect[0], over.rect[1], over.rect[2], over.rect[3]);
        gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        gl.Disable(GL_BLEND);
        gl.UseProgram(present_program);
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
            (timer_at % 2 == 0 ? gpu_present_ns : gpu_scene_ns) += ns;
        }
        gl.BeginQuery(GL_TIME_ELAPSED, next);
        timing = true;
        ++timer_at;
        (void)presenting;
    }

    void present(const PicaGl::Screen& top, const PicaGl::Screen& bottom, const ScreenPlacement& placement) {
        bound_key = {};
        ++presents_seen;
        if (timing_draws) report_draw_times();
        if (draw_times_at != 0 && presents_seen + 1 == draw_times_at) {
            timing_draws = true;
            mark("start");
        }
        // Bytes the screens not kept here and the dump's path need, all in one room so they go with the work below.
        const auto bytes_of = [&](const PicaGl::Screen& screen, const ScreenRect& r) -> std::size_t {
            return r.shown && shown.find(screen.physical) == shown.end() && screen.rgb != nullptr
                       ? static_cast<std::size_t>(screen.width) * static_cast<std::size_t>(screen.height) * 3
                       : 0;
        };
        // The views of parts of the touch screen need its picture too, when it is not kept here and not shown whole.
        ScreenRect bottom_needed = placement.bottom;
        if (placement.view_count > 0) bottom_needed.shown = true;
        const std::size_t overlay_bytes = overlay_changed ? overlay_pixels.size() * sizeof(std::uint32_t) : 0;
        const bool holding = work->holding(); // the pictures go to the window by their own way (post_look)
        Look next;
        std::size_t bytes = bytes_of(top, placement.top) + bytes_of(bottom, bottom_needed);
        if (holding) next.rgb.resize(bytes);
        else bytes += (window_dump.empty() ? 0 : window_dump.size() + 1) + overlay_bytes;
        auto* room = bytes == 0 ? nullptr : holding ? next.rgb.data() : static_cast<std::uint8_t*>(work->room(bytes));
        const auto shot = [&](const PicaGl::Screen& screen, const ScreenRect& r) {
            Shot out;
            if (!r.shown) return out;
            out.nearest = screen_nearest;
            if (const auto found = shown.find(screen.physical); found != shown.end()) {
                out.texture = found->second.texture;
                out.top_screen = holding && &screen == &top && std::find(recent_tops.begin(), recent_tops.end(), screen.physical) != recent_tops.end();
            } else if (screen.rgb != nullptr) {
                const std::size_t size = bytes_of(screen, r);
                std::memcpy(room, screen.rgb, size);
                out.rgb = room;
                room += size;
                out.width = screen.width;
                out.height = screen.height;
            }
            // From fractions of the window, top left first, to OpenGL's -1 to 1 from the bottom left.
            out.left = r.x0 * 2 - 1;
            out.bottom = 1 - r.y1 * 2;
            out.right = r.x1 * 2 - 1;
            out.top = 1 - r.y0 * 2;
            return out;
        };
        std::array<Shot, kShots> shots{};
        int count = 0;
        if (placement.bottom_first) {
            shots[count++] = shot(bottom, placement.bottom);
            shots[count++] = shot(top, placement.top);
        } else {
            shots[count++] = shot(top, placement.top);
            shots[count++] = shot(bottom, placement.bottom);
        }
        // The views reuse the touch screen's picture: its texture, or the bytes copied for it just above.
        Shot whole = placement.bottom.shown ? (placement.bottom_first ? shots[0] : shots[1]) : Shot{};
        if (placement.view_count > 0 && !placement.bottom.shown) whole = shot(bottom, bottom_needed);
        for (int i = 0; i < placement.view_count; ++i) {
            const ScreenView& v = placement.views[static_cast<std::size_t>(i)];
            Shot out = whole;
            out.left = v.dest.x0 * 2 - 1;
            out.bottom = 1 - v.dest.y1 * 2;
            out.right = v.dest.x1 * 2 - 1;
            out.top = 1 - v.dest.y0 * 2;
            out.source[0] = v.source.x0;
            out.source[1] = v.source.y0;
            out.source[2] = v.source.x1;
            out.source[3] = v.source.y1;
            shots[count++] = out;
        }
        Overlay over = overlay_next;
        over.pixels = nullptr;
        if (holding) {
            auto around = shots; // the top screen's picture changes by itself
            for (Shot& s : around) {
                if (s.top_screen) s.texture = 0;
            }
            next.over = over;
            next.changed = overlay_changed || over.shown != last_overlay || !next.rgb.empty() || around != last_shots;
            next.touch_changed = bottom_pictures != last_bottoms;
            if (overlay_changed) next.over_pixels = std::move(overlay_pixels);
            overlay_changed = false;
            last_overlay = over.shown;
            last_bottoms = bottom_pictures;
            last_shots = around;
            next.shots = shots;
            next.count = count;
            next.top = std::any_of(shots.begin(), shots.end(), [](const Shot& s) { return s.top_screen; });
            next.dump = std::exchange(window_dump, {});
            post_look(std::move(next));
            return;
        }
        if (overlay_bytes != 0) {
            std::memcpy(room, overlay_pixels.data(), overlay_bytes);
            over.pixels = room;
            room += overlay_bytes;
        }
        overlay_changed = false;
        const char* dump = nullptr;
        if (!window_dump.empty()) { // last in the room
            std::memcpy(room, window_dump.c_str(), window_dump.size() + 1);
            dump = reinterpret_cast<const char*>(room);
            window_dump.clear();
        }
        Impl* self = this;
        work->post([self, shots, count, dump, over] {
            self->present_now(shots.data(), count, dump, over);
            self->presents_done.fetch_add(1);
            self->presents_done.notify_all();
        });
        gx.forget(); // present_now sets state of its own
        work->submit();
        // One picture at most waits to be shown beside the one being drawn, so the window stays close behind the game.
        ++presents_posted;
        const auto began = std::chrono::steady_clock::now();
        for (std::uint64_t done = presents_done.load(); done + 1 < presents_posted; done = presents_done.load()) {
            presents_done.wait(done);
        }
        stats.present_wait_us += static_cast<std::size_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
    }

    // MHF_GL_DRAW_TIMES=<n>: the draws before the n-th picture shown, timed one by one on the graphics card, the slowest
    // printed (developers). With the card behind, as at a large --scale, each draw's time is from the end of the one
    // before to its own end, its state changes included.
    std::uint64_t draw_times_at = std::getenv("MHF_GL_DRAW_TIMES") != nullptr ? std::strtoull(std::getenv("MHF_GL_DRAW_TIMES"), nullptr, 10) : 0;
    bool timing_draws{};
    std::uint64_t presents_seen{};
    std::vector<GLuint> draw_queries;
    std::vector<std::string> draw_notes;

    void mark(const char* what) {
        if (draw_queries.empty()) {
            draw_queries.resize(8192);
            sync([this] { gl.GenQueries(static_cast<GLsizei>(draw_queries.size()), draw_queries.data()); });
        }
        if (draw_notes.size() >= draw_queries.size()) return;
        gx.QueryCounter(draw_queries[draw_notes.size()], GL_TIMESTAMP);
        draw_notes.emplace_back(what);
    }

    void report_draw_times() {
        timing_draws = false;
        std::vector<GLuint64> times(draw_notes.size());
        sync([this, &times] {
            for (std::size_t i = 0; i < times.size(); ++i) gl.GetQueryObjectui64v(draw_queries[i], GL_QUERY_RESULT, &times[i]);
        });
        std::vector<std::pair<GLuint64, std::size_t>> spans;
        for (std::size_t i = 1; i < times.size(); ++i) {
            spans.emplace_back(times[i] - times[i - 1], i);
        }
        std::sort(spans.rbegin(), spans.rend());
        const GLuint64 total = times.empty() ? 0 : times.back() - times.front();
        std::printf("draw times before picture %llu: %zu pieces of work, %.3f ms on the graphics card\n", static_cast<unsigned long long>(presents_seen),
                    spans.size(), static_cast<double>(total) / 1e6);
        for (std::size_t k = 0; k < spans.size() && k < 25; ++k) {
            std::printf("  %7.3f ms  #%zu %s\n", static_cast<double>(spans[k].first) / 1e6, spans[k].second, draw_notes[spans[k].second].c_str());
        }
        std::fflush(stdout);
        draw_notes.clear();
    }

    // On the context's thread.
    void present_now(const Shot* shots, int count, const char* dump, const Overlay& over) {
#if defined(__ANDROID__)
        if (!surface_ready()) { // nowhere to show it, and what is drawn all the same piles up in the driver
            return;
        }
#endif
        if (timers_on) time_frame(true); // the scene's queries end, the present's begin
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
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
        bound_program = present_program;
        for (int i = 0; i < count; ++i) draw_screen(shots[i]);
        gl.BindSampler(0, 0);
        draw_overlay(over);
        if (timers_on) time_frame(false); // the present's end, the next scene's begin
        if (dump != nullptr) {
            const std::size_t count_pixels = static_cast<std::size_t>(window_width) * static_cast<std::size_t>(window_height);
            std::vector<std::uint8_t> pixels(count_pixels * 4); // four bytes a pixel, the format every OpenGL reads
            gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
            gl.ReadBuffer(GL_BACK);
            gl.ReadPixels(0, 0, window_width, window_height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            for (std::size_t i = 0; i < count_pixels; ++i) {
                for (std::size_t c = 0; c < 3; ++c) pixels[i * 3 + c] = pixels[i * 4 + c];
            }
            if (FILE* out = std::fopen(dump, "wb")) {
                std::fprintf(out, "P6\n%d %d\n255\n", window_width, window_height);
                for (int y = window_height - 1; y >= 0; --y) {
                    std::fwrite(pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(window_width) * 3, 1, static_cast<std::size_t>(window_width) * 3, out);
                }
                std::fclose(out);
            }
        }
        SDL_GL_SwapWindow(window);
        const std::lock_guard lock(shown_mutex);
        const auto now = Clock::now();
        ++shown_count;
        longest_shown = std::max(longest_shown, std::chrono::duration<double, std::milli>(now - last_shown).count());
        last_shown = now;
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
    GLint flip_location{}, rect_location{}, turned_location{}, source_location{};
    // The image over the screens (set_overlay): the caller's side, and the context's thread's texture.
    std::vector<std::uint32_t> overlay_pixels;
    Overlay overlay_next{};
    bool overlay_changed{};
    bool last_overlay{};
    GLuint overlay_program{}, overlay_texture{};
    GLint overlay_rect_location{}, overlay_turned_location{}, overlay_source_location{};
    struct {
        unsigned draws, surface_uploads, readbacks, screen_reads, texture_uploads, framebuffer_switches, lists, replaced;
        std::size_t texture_pixels, hashed, present_wait_us;
    } stats{};
    std::uint64_t gpu_scene_ns{}, gpu_present_ns{}; // the context's thread's
    std::unique_ptr<WorkThread> work;
    Deferred gx;
    std::mutex shown_mutex; // for take_shown
    unsigned shown_count{};
    double longest_shown{};
    Clock::time_point last_shown = Clock::now();
    std::uint64_t presents_posted{};
    std::atomic<std::uint64_t> presents_done{};
    bool timers_on = std::getenv("MHF_GL_STATS") != nullptr;
    std::string window_dump;
    std::unordered_map<std::uint64_t, int> variants; // a configuration's hash to its variant's number
    std::vector<Variant> programs;                   // the context's thread's, by number
    GLuint vertex_shader{};                          // every variant's
    bool buffer_storage{};
    bool parallel_compile{};
#if defined(__ANDROID__)
    std::unique_ptr<ShaderBuilder> builder; // for the drivers without it
#endif
    bool wait_for_shaders = std::getenv("MHF_SHADERS_WAIT") != nullptr;
    GLuint bound_program{};                          // the context's thread's: the program bound last
    VariantKey last_key{};
    int last_variant = -1;
    bool variants_off{};
    std::array<GLuint, 3> samplers_gl{};
    GLuint shadow_sampler{};
    GLuint nearest_sampler{};
    bool screen_nearest{}; // set_screen_filter: on the game's thread, copied into each Shot
    GLuint blank_depth{};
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
    std::uint64_t pictures{1}; // counts the transfers to a screen
    std::uint64_t clock{};
};

PicaGl::PicaGl(void* window, GuestMemory& memory, std::function<std::uint32_t(std::uint32_t)> to_virtual, int scale)
    : impl_(std::make_unique<Impl>(window, memory, std::move(to_virtual), scale)) {}

PicaGl::~PicaGl() = default;

void PicaGl::begin_list() {
    ++impl_->list;
    ++impl_->stats.lists;
    impl_->replaced_in_list = 0;
    if (impl_->pack != nullptr) impl_->send_ahead();
    impl_->evict();
}

void PicaGl::end_list() { impl_->work->submit(); }

Pica::TableRows PicaGl::capture(Pica::ProcTex& proctex, Pica::LightTables& lights, Pica::FogTable& fog) { return impl_->capture(proctex, lights, fog); }

void PicaGl::draw(const Pica::DrawInput& input) { impl_->draw(input); }

Pica::Vertex* PicaGl::vertex_room(std::size_t count) { return impl_->vertex_room(count); }

void PicaGl::flush(std::uint32_t physical, std::uint32_t size) { impl_->flush(physical, size); }

void PicaGl::fill(std::uint32_t physical, std::uint32_t size, std::uint32_t value, std::uint32_t width) { impl_->fill(physical, size, value, width); }
void PicaGl::invalidate(std::uint32_t physical, std::uint32_t size) { impl_->invalidate(physical, size); }
void PicaGl::written(std::uint32_t physical, std::uint32_t size) { impl_->written(physical, size); }

bool PicaGl::transfer(const Pica::Transfer& transfer) { return impl_->transfer(transfer); }

bool PicaGl::shows(std::uint32_t physical) const { return impl_->shown.find(physical) != impl_->shown.end(); }

void PicaGl::present(const Screen& top, const Screen& bottom, const ScreenPlacement& placement) { impl_->present(top, bottom, placement); }

void PicaGl::set_between(int pictures_each) { impl_->set_between(pictures_each); }

void PicaGl::set_scale(int scale) { impl_->set_scale(scale); }

void PicaGl::dump_window(const std::string& path) { impl_->window_dump = path; }

void PicaGl::set_screen_filter(bool nearest) { impl_->screen_nearest = nearest; }

void PicaGl::set_overlay(std::vector<std::uint32_t> pixels, int width, int height, float x0, float y0, float x1, float y1, float dim) {
    Impl& d = *impl_;
    d.overlay_next.shown = !pixels.empty() && width > 0 && height > 0;
    d.overlay_next.width = width;
    d.overlay_next.height = height;
    d.overlay_next.rect[0] = x0 * 2 - 1;
    d.overlay_next.rect[1] = 1 - y1 * 2;
    d.overlay_next.rect[2] = x1 * 2 - 1;
    d.overlay_next.rect[3] = 1 - y0 * 2;
    d.overlay_next.dim = dim;
    d.overlay_changed = d.overlay_next.shown;
    d.overlay_pixels = std::move(pixels);
}
void PicaGl::set_texture_pack(TexturePack* pack) { impl_->pack = pack; }
void PicaGl::set_texture_dump(TextureDump* dump) { impl_->texture_dump = dump; }

std::pair<unsigned, double> PicaGl::take_shown() {
    const std::lock_guard lock(impl_->shown_mutex);
    return {std::exchange(impl_->shown_count, 0), std::exchange(impl_->longest_shown, 0)};
}

std::string PicaGl::take_stats() {
    auto& s = impl_->stats;
    std::uint64_t scene_ns = 0;
    std::uint64_t present_ns = 0;
    impl_->sync([&] {
        scene_ns = std::exchange(impl_->gpu_scene_ns, 0);
        present_ns = std::exchange(impl_->gpu_present_ns, 0);
    });
    char text[512];
    std::snprintf(text, sizeof text, "lists %u, draws %u, framebuffers %u, textures %u (%zu kpixels, %u from the pack), %zu kB hashed, surfaces in %u, back %u, screens read %u, variants %zu, waited for the window %.1f ms, gpu ms per frame: scene %.2f present %.2f",
                  s.lists, s.draws, s.framebuffer_switches, s.texture_uploads, s.texture_pixels / 1000, s.replaced, s.hashed / 1000, s.surface_uploads, s.readbacks, s.screen_reads, impl_->variants.size(), static_cast<double>(s.present_wait_us) / 1000,
                  static_cast<double>(scene_ns) / 120e6, static_cast<double>(present_ns) / 120e6);
    s = {};
    return text;
}

std::vector<std::uint8_t> PicaGl::read_screen(std::uint32_t physical, int& width, int& height) { return impl_->read_screen(physical, width, height); }

} // namespace mhf::ctr
