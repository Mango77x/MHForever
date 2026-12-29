// OpenGL 3.3 drawing for the GE. See gl_backend.hpp and docs/05-runtime-hle.md §6.
//
// Model: every framebuffer address the game draws to gets a render target (color texture + depth buffer) at
// `scale` times the PSP resolution. Primitives arrive in screen space from the Ge; consecutive ones with the same
// draw state are batched into one draw call. Textures are decoded once and cached by content hash; a texture that
// lives inside a render target is sampled from that target directly (render-to-texture effects). Block transfers out
// of a render target are done on the GPU. The displayed framebuffer is drawn to the window, letterboxed, when the
// game flips; one the GE has not drawn (CPU-made screens, movies) is uploaded from guest memory instead.

#include "gl_backend.hpp"
#include "dx_window.hpp"
#include "gl_shaders.hpp"
#include "fps_counter.hpp"
#include "frame_matching.hpp"
#include "mapped_memory.hpp"
#include "picture_rate.hpp"
#include "shadow_geometry.hpp"
#include "sharpness_blade.hpp"
#include "smaa_shaders.hpp"
#include "texture_images.hpp"
#include "texture_pack.hpp"
#include "overlay/painter.hpp"
#include "host/disc_reads.hpp"
#include "host/texture_use.hpp"
#include "mhf/psp/font_glyphs.hpp"
#include "mhf/psp/host_threads.hpp"

#include "ge.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <optional>
#include <functional>
#include <future>
#include <ranges>
#include <set>
#include <span>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <cctype>
#include <cstring>
#include <unordered_set>
#include <string>
#include <vector>

namespace mhf::psp {

namespace {

using shadow::KeptRange;

// GE registers used here (see platforms/psp/gpu/ge.cpp).
enum Reg : std::uint32_t {
    kVertexType = 0x12, kTextureMapEnable = 0x1E, kFogEnable = 0x1F, kAlphaBlendEnable = 0x21,
    kAlphaTestEnable = 0x22, kZTestEnable = 0x23, kStencilTestEnable = 0x24, kShadeMode = 0x50,
    kFramebufPtr = 0x9C, kFramebufWidth = 0x9D, kTexAddr0 = 0xA0, kTexBufWidth0 = 0xA8, kClutAddr = 0xB0,
    kClutAddrUpper = 0xB1, kTexSize0 = 0xB8, kTexMode = 0xC2, kTexFormat = 0xC3, kClutFormat = 0xC5,
    kTexFilter = 0xC6, kTexWrap = 0xC7, kTexFunc = 0xC9, kTexEnvColor = 0xCA, kFogColor = 0xCF,
    kFramebufPixFormat = 0xD2, kClearMode = 0xD3, kScissor1 = 0xD4, kScissor2 = 0xD5, kMinZ = 0xD6, kMaxZ = 0xD7,
    kAlphaTest = 0xDB, kZTest = 0xDE, kBlendMode = 0xDF, kBlendFixedA = 0xE0, kBlendFixedB = 0xE1,
    kZWriteDisable = 0xE7, kMaskRgb = 0xE8, kMaskAlpha = 0xE9, kViewportXScale = 0x42, kViewportYScale = 0x43,
    kViewportZScale = 0x44, kViewportXCenter = 0x45, kViewportYCenter = 0x46, kViewportZCenter = 0x47, kOffsetX = 0x4C,
    kOffsetY = 0x4D,
};

// Registers whose value changes how a primitive is drawn (anything else only affects vertex processing).
// GL_TEXTURE_MAX_ANISOTROPY and GL_MAX_TEXTURE_MAX_ANISOTROPY (the same values in OpenGL 4.6 and its extensions; not every
// header has them).
constexpr GLenum kGlTextureMaxAnisotropy = 0x84FE;
constexpr GLenum kGlMaxTextureMaxAnisotropy = 0x84FF;

constexpr std::array<std::uint32_t, 36> kStateRegs = {
    kVertexType, kTextureMapEnable, kFogEnable, kAlphaBlendEnable, kAlphaTestEnable, kZTestEnable,
    kStencilTestEnable, kShadeMode, kFramebufPtr, kFramebufWidth, kTexAddr0, kTexBufWidth0, kClutAddr,
    kClutAddrUpper, kTexSize0, kTexMode, kTexFormat, kClutFormat, kTexFilter, kTexWrap, kTexFunc, kTexEnvColor,
    kFogColor, kFramebufPixFormat, kClearMode, kScissor1, kScissor2, kMinZ, kMaxZ, kAlphaTest, kZTest, kBlendMode,
    kBlendFixedA, kBlendFixedB, kZWriteDisable, kMaskRgb,
};

// OpenGL 1.x entry points (not every platform header declares pointer types for them).
#ifndef APIENTRY
#define APIENTRY
#endif
using MhfGetString = const GLubyte *(APIENTRY *)(GLenum);
using MhfGetError = GLenum(APIENTRY *)();
using MhfViewport = void(APIENTRY *)(GLint, GLint, GLsizei, GLsizei);
using MhfScissor = void(APIENTRY *)(GLint, GLint, GLsizei, GLsizei);
using MhfEnable = void(APIENTRY *)(GLenum);
using MhfDisable = void(APIENTRY *)(GLenum);
using MhfClear = void(APIENTRY *)(GLbitfield);
using MhfClearColor = void(APIENTRY *)(GLfloat, GLfloat, GLfloat, GLfloat);
using MhfColorMask = void(APIENTRY *)(GLboolean, GLboolean, GLboolean, GLboolean);
using MhfDepthMask = void(APIENTRY *)(GLboolean);
using MhfDepthFunc = void(APIENTRY *)(GLenum);
using MhfStencilFunc = void(APIENTRY *)(GLenum, GLint, GLuint);
using MhfStencilOp = void(APIENTRY *)(GLenum, GLenum, GLenum);
#if defined(MHF_GLES)
using MhfClearDepth = void(APIENTRY *)(GLfloat);
#define MHF_GL_CLEAR_DEPTH(X) X(MhfClearDepth, ClearDepth, glClearDepthf)
#else
using MhfClearDepth = void(APIENTRY *)(GLdouble);
#define MHF_GL_CLEAR_DEPTH(X) X(MhfClearDepth, ClearDepth, glClearDepth)
#endif
using MhfFlush = void(APIENTRY *)();
using MhfPolygonOffset = void(APIENTRY *)(GLfloat, GLfloat);
using MhfGenTextures = void(APIENTRY *)(GLsizei, GLuint *);
using MhfDeleteTextures = void(APIENTRY *)(GLsizei, const GLuint *);
using MhfBindTexture = void(APIENTRY *)(GLenum, GLuint);
using MhfTexImage2D = void(APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
using MhfTexSubImage2D = void(APIENTRY *)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
using MhfCompressedTexImage2D = void(APIENTRY *)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *);
using MhfTexParameteri = void(APIENTRY *)(GLenum, GLenum, GLint);
using MhfTexParameterf = void(APIENTRY *)(GLenum, GLenum, GLfloat);
using MhfGetIntegerv = void(APIENTRY *)(GLenum, GLint *);
using MhfGetFloatv = void(APIENTRY *)(GLenum, GLfloat *);
using MhfGetStringi = const GLubyte *(APIENTRY *)(GLenum, GLuint);
using MhfPixelStorei = void(APIENTRY *)(GLenum, GLint);
using MhfDrawArrays = void(APIENTRY *)(GLenum, GLint, GLsizei);
using MhfReadPixels = void(APIENTRY *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);

// ---------------------------------------------------------------- OpenGL entry points

#define MHF_GL_FUNCTIONS(X)                                                                                        \
    X(MhfGetString, GetString, glGetString)                                                                  \
    X(MhfGetError, GetError, glGetError)                                                                     \
    X(MhfViewport, Viewport, glViewport)                                                                     \
    X(MhfScissor, Scissor, glScissor)                                                                        \
    X(MhfEnable, Enable, glEnable)                                                                           \
    X(MhfDisable, Disable, glDisable)                                                                        \
    X(MhfClear, Clear, glClear)                                                                              \
    X(MhfClearColor, ClearColor, glClearColor)                                                               \
    MHF_GL_CLEAR_DEPTH(X)                                                                                    \
    X(MhfStencilFunc, StencilFunc, glStencilFunc)                                                            \
    X(MhfStencilOp, StencilOp, glStencilOp)                                                                  \
    X(MhfColorMask, ColorMask, glColorMask)                                                                  \
    X(MhfDepthMask, DepthMask, glDepthMask)                                                                  \
    X(MhfPolygonOffset, PolygonOffset, glPolygonOffset)                                                      \
    X(MhfDepthFunc, DepthFunc, glDepthFunc)                                                                  \
    X(PFNGLBLENDFUNCSEPARATEPROC, BlendFuncSeparate, glBlendFuncSeparate)                                          \
    X(PFNGLBLENDEQUATIONSEPARATEPROC, BlendEquationSeparate, glBlendEquationSeparate)                              \
    X(PFNGLBLENDCOLORPROC, BlendColor, glBlendColor)                                                               \
    X(MhfGenTextures, GenTextures, glGenTextures)                                                            \
    X(MhfDeleteTextures, DeleteTextures, glDeleteTextures)                                                   \
    X(MhfBindTexture, BindTexture, glBindTexture)                                                            \
    X(MhfTexImage2D, TexImage2D, glTexImage2D)                                                               \
    X(MhfTexSubImage2D, TexSubImage2D, glTexSubImage2D)                                                      \
    X(MhfCompressedTexImage2D, CompressedTexImage2D, glCompressedTexImage2D)                                 \
    X(MhfTexParameteri, TexParameteri, glTexParameteri)                                                      \
    X(MhfTexParameterf, TexParameterf, glTexParameterf)                                                      \
    X(MhfGetIntegerv, GetIntegerv, glGetIntegerv)                                                            \
    X(MhfGetFloatv, GetFloatv, glGetFloatv)                                                                  \
    X(MhfGetStringi, GetStringi, glGetStringi)                                                               \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture, glActiveTexture)                                                      \
    X(MhfPixelStorei, PixelStorei, glPixelStorei)                                                            \
    X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap, glGenerateMipmap)                                                   \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers, glGenFramebuffers)                                                \
    X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers, glDeleteFramebuffers)                                       \
    X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer, glBindFramebuffer)                                                \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D, glFramebufferTexture2D)                                 \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer, glFramebufferRenderbuffer)                        \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus, glCheckFramebufferStatus)                           \
    X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers, glGenRenderbuffers)                                             \
    X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers, glDeleteRenderbuffers)                                    \
    X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer, glBindRenderbuffer)                                             \
    X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage, glRenderbufferStorage)                                    \
    X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer, glBlitFramebuffer)                                                \
    X(PFNGLCREATESHADERPROC, CreateShader, glCreateShader)                                                         \
    X(PFNGLSHADERSOURCEPROC, ShaderSource, glShaderSource)                                                         \
    X(PFNGLCOMPILESHADERPROC, CompileShader, glCompileShader)                                                      \
    X(PFNGLGETSHADERIVPROC, GetShaderiv, glGetShaderiv)                                                            \
    X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog, glGetShaderInfoLog)                                             \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram, glCreateProgram)                                                      \
    X(PFNGLDELETEPROGRAMPROC, DeleteProgram, glDeleteProgram)                                                      \
    X(PFNGLATTACHSHADERPROC, AttachShader, glAttachShader)                                                         \
    X(PFNGLLINKPROGRAMPROC, LinkProgram, glLinkProgram)                                                            \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv, glGetProgramiv)                                                         \
    X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog, glGetProgramInfoLog)                                          \
    X(PFNGLUSEPROGRAMPROC, UseProgram, glUseProgram)                                                               \
    X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation, glGetUniformLocation)                                       \
    X(PFNGLUNIFORM1IPROC, Uniform1i, glUniform1i)                                                                  \
    X(PFNGLUNIFORM1FPROC, Uniform1f, glUniform1f)                                                                  \
    X(PFNGLUNIFORM2FPROC, Uniform2f, glUniform2f)                                                                  \
    X(PFNGLUNIFORM3FPROC, Uniform3f, glUniform3f)                                                                  \
    X(PFNGLUNIFORM3IPROC, Uniform3i, glUniform3i)                                                                  \
    X(PFNGLUNIFORM4FPROC, Uniform4f, glUniform4f)                                                                  \
    X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays, glGenVertexArrays)                                                \
    X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray, glBindVertexArray)                                                \
    X(PFNGLGENBUFFERSPROC, GenBuffers, glGenBuffers)                                                               \
    X(PFNGLBINDBUFFERPROC, BindBuffer, glBindBuffer)                                                               \
    X(PFNGLBUFFERDATAPROC, BufferData, glBufferData)                                                               \
    X(PFNGLMAPBUFFERRANGEPROC, MapBufferRange, glMapBufferRange)                                                   \
    X(PFNGLUNMAPBUFFERPROC, UnmapBuffer, glUnmapBuffer)                                                            \
    X(PFNGLFENCESYNCPROC, FenceSync, glFenceSync)                                                                  \
    X(PFNGLWAITSYNCPROC, WaitSync, glWaitSync)                                                                     \
    X(MhfFlush, Flush, glFlush)                                                                                    \
    X(PFNGLGENSAMPLERSPROC, GenSamplers, glGenSamplers)                                                            \
    X(PFNGLBINDSAMPLERPROC, BindSampler, glBindSampler)                                                            \
    X(PFNGLSAMPLERPARAMETERIPROC, SamplerParameteri, glSamplerParameteri)                                          \
    X(PFNGLSAMPLERPARAMETERFPROC, SamplerParameterf, glSamplerParameterf)                                          \
    X(PFNGLCLIENTWAITSYNCPROC, ClientWaitSync, glClientWaitSync)                                                   \
    X(PFNGLDELETESYNCPROC, DeleteSync, glDeleteSync)                                                               \
    X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer, glVertexAttribPointer)                                    \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray, glEnableVertexAttribArray)                        \
    X(MhfDrawArrays, DrawArrays, glDrawArrays)                                                                     \
    X(MhfReadPixels, ReadPixels, glReadPixels)

struct Gl {
#define MHF_GL_MEMBER(type, name, symbol) type name{};
    MHF_GL_FUNCTIONS(MHF_GL_MEMBER)
#undef MHF_GL_MEMBER
    bool load() {
        bool ok = true;
#define MHF_GL_LOAD(type, name, symbol)                                                                            \
    name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#symbol));                                                 \
    if (name == nullptr) {                                                                                         \
        std::fprintf(stderr, "[gl] missing %s\n", #symbol);                                                       \
        ok = false;                                                                                                \
    }
        MHF_GL_FUNCTIONS(MHF_GL_LOAD)
#undef MHF_GL_LOAD
        return ok;
    }
};

// Testing aid (MHF_GPU_LOG=1, desktop OpenGL): how long the GPU works on each part of the pictures. `mark` closes a part,
// which lasts from the mark before it; the times are read some pictures later, without waiting for the GPU.
class GpuClock {
public:
#if defined(MHF_GLES)
    void start() {}
    void mark(const char *) {}
    void report(double, const char * = "") {}
#else
    void start() {
        gen_ = reinterpret_cast<PFNGLGENQUERIESPROC>(SDL_GL_GetProcAddress("glGenQueries"));
        counter_ = reinterpret_cast<PFNGLQUERYCOUNTERPROC>(SDL_GL_GetProcAddress("glQueryCounter"));
        available_ = reinterpret_cast<PFNGLGETQUERYOBJECTUIVPROC>(SDL_GL_GetProcAddress("glGetQueryObjectuiv"));
        result_ = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VPROC>(SDL_GL_GetProcAddress("glGetQueryObjectui64v"));
        on_ = gen_ != nullptr && counter_ != nullptr && available_ != nullptr && result_ != nullptr;
        if (on_) gen_(static_cast<GLsizei>(queries_.size()), queries_.data());
    }
    void mark(const char *part) {
        if (!on_) return;
        read();
        if (head_ - tail_ == queries_.size()) return; // the GPU is that far behind: this one goes with the next
        parts_[head_ % queries_.size()] = part;
        counter_(queries_[head_ % queries_.size()], GL_TIMESTAMP);
        ++head_;
    }
    void report(double seconds, const char *whose = "") {
        if (!on_ || seconds <= 0.0) return;
        double total = 0.0;
        for (const auto &[part, ns] : spent_) total += ns;
        std::fprintf(stderr, "[gpu] %sbusy %.0f%% of the time:", whose, total / seconds / 1e7);
        for (const auto &[part, ns] : spent_) std::fprintf(stderr, " %s %.1f%%", part.c_str(), ns / seconds / 1e7);
        std::fprintf(stderr, "\n");
        spent_.clear();
    }

private:
    void read() {
        while (tail_ != head_) {
            const std::size_t i = tail_ % queries_.size();
            GLuint ready = 0;
            available_(queries_[i], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (ready == 0) return;
            GLuint64 at = 0;
            result_(queries_[i], GL_QUERY_RESULT, &at);
            // "idle": from the end of a picture to the first work of the next; whatever waited there is not counted.
            if (last_ != 0 && at > last_ && std::strcmp(parts_[i], "idle") != 0) spent_[parts_[i]] += static_cast<double>(at - last_);
            last_ = at;
            ++tail_;
        }
    }
    PFNGLGENQUERIESPROC gen_{};
    PFNGLQUERYCOUNTERPROC counter_{};
    PFNGLGETQUERYOBJECTUIVPROC available_{};
    PFNGLGETQUERYOBJECTUI64VPROC result_{};
    bool on_ = false;
    std::array<GLuint, 8192> queries_{};
    std::array<const char *, 8192> parts_{};
    std::size_t head_{}, tail_{};
    std::uint64_t last_{};
    std::map<std::string, double> spent_;
#endif
};

// ---------------------------------------------------------------- shaders (gl_shaders.hpp)

using namespace gl_shaders;

// ---------------------------------------------------------------- pixel helpers

std::uint32_t expand(std::uint32_t v, int bits) {
    return bits == 5 ? (v << 3u) | (v >> 2u) : bits == 6 ? (v << 2u) | (v >> 4u) : (v << 4u) | v;
}

// PSP framebuffer pixel (format 0..3) to ABGR8888.
std::uint32_t framebuffer_pixel(const std::uint8_t *p, std::uint32_t format) {
    if (format == 3) {
        std::uint32_t c;
        std::memcpy(&c, p, 4);
        return c;
    }
    std::uint16_t v;
    std::memcpy(&v, p, 2);
    std::uint32_t r, g, b, a;
    if (format == 0) { r = expand(v & 31u, 5); g = expand((v >> 5u) & 63u, 6); b = expand((v >> 11u) & 31u, 5); a = 255; }
    else if (format == 1) { r = expand(v & 31u, 5); g = expand((v >> 5u) & 31u, 5); b = expand((v >> 10u) & 31u, 5); a = (v & 0x8000u) ? 255u : 0u; }
    else { r = expand(v & 15u, 4); g = expand((v >> 4u) & 15u, 4); b = expand((v >> 8u) & 15u, 4); a = expand(v >> 12u, 4); }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

void unpack_rgb(std::uint32_t c, float out[3]) {
    out[0] = static_cast<float>(c & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((c >> 8u) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((c >> 16u) & 0xFFu) / 255.0f;
}

struct GpuVertex {
    float x, y, z, inv_w;
    float u, v;
    std::uint8_t color[4];
    std::uint8_t spec[4];
    float fog;
};

using DrawKey = std::array<std::uint32_t, kStateRegs.size() + 2>;

// The value of a state register as it was when `key` was captured (kStateRegs plus the alpha mask).
// Where each register sits in a DrawKey (-1: not a draw-state register).
constexpr std::array<int, 256> kKeyIndex = [] {
    std::array<int, 256> index{};
    index.fill(-1);
    for (std::size_t i = 0; i < kStateRegs.size(); ++i) index[kStateRegs[i] & 0xFFu] = static_cast<int>(i);
    return index;
}();

std::uint32_t key_reg(const DrawKey &key, std::uint32_t reg) {
    if (reg == kMaskAlpha) return key[kStateRegs.size() + 1];
    const int i = kKeyIndex[reg & 0xFFu];
    return i >= 0 ? key[static_cast<std::size_t>(i)] : 0; // not a draw-state register: nothing here reads one
}

// Everything needed to set up OpenGL for a batch of primitives: the registers plus what was resolved from guest
// memory when the batch started (the texture and the render target).
struct DrawSetup {
    DrawKey key{};
    GLuint texture{};     // 0: untextured
    float uv_xform[4]{1, 1, 0, 0};
    bool texture_mips{};          // a texture pack image: mipmapped filtering over the levels it has, anisotropic
    std::uint8_t texture_filter{}; // a texture pack's [filtering] for it: 0 the game's, 1 nearest, 2 linear
    bool texture_hd_text{};       // HD glyph page or built-in HD text texture (preserved smooth under Nearest)
    bool through{};
    float tex_width{1}, tex_height{1};
    std::uint32_t target{}; // VRAM offset of the render target
    bool self_sampled{};    // the texture is a copy of the target being drawn: it cannot be replayed later
    bool haze{};            // haze on the game's list: the projected shadows must come before it
    std::uint64_t tex_hash{}; // the texture's, for the shadows
    bool listed{};            // on one of the shadows' lists of textures
    std::uint32_t largest_draw{}; // triangles of the largest single draw in the batch
    std::uint32_t layer{0xFFFFu}; // the game's layer its draws are in (gpu::DrawInfo::kNoLayer: none)
    bool moving{true};            // not one of the map's own textures (see fx_map_textures_)
    float hud[3]{1, 0, 0};  // HUD size: the scale of a 2D draw and the point it shrinks toward (its scissor follows)
    bool hud_clamp{};       // and its texture coordinates stay inside the texture (no repeating pattern)
    // Widescreen: a 2D draw over a widened 3D picture, narrowed by wide[0] (1 / the stretch) toward x = wide[1] (the
    // left edge, the middle or the right edge), so that it keeps its shape once the picture is stretched to the window.
    float wide[2]{1, 240};
    bool wide_names{}; // names over hunters, each narrowed toward its own middle (or a HUD's text of both sides): the scissor stays
    // Widescreen: a 3D overlay sized to the PSP's picture (a snowstorm's darkening in front of the camera), widened by
    // this much around x 240 so it still covers the wider picture; 1: none.
    float overlay_stretch{1};
    // A clear that fills one rectangle with one colour and one depth (clear_of): x1, y1, x2, y2, and the depth.
    bool clears{};
    float clear_box[4]{}, clear_depth{};
    std::uint8_t clear_color[4]{};
    bool masked{}; // an effect also written into the shadows' mask, with the same state (shadow_mask_effect)
};

// The camera a vertex was placed with: view and projection matrices, viewport and screen offset.
struct Camera {
    std::array<float, 12> view{};
    std::array<float, 16> proj{};
    std::array<float, 8> viewport{}; // x, y, z scale; x, y, z center; x, y offset
    bool operator==(const Camera &) const = default;
};
constexpr std::uint16_t kNoCamera = 0xFFFF;

// Where a recorded vertex came from, to place it again for an in-between picture (frame interpolation): its point in
// the world (before the view matrix) and the camera. Sprite corners take x and y from different points.
struct Origin {
    float x_world[3]{}, y_world[3]{};
    std::uint64_t x_key{}, y_key{};  // the same point in another flip has the same key (0: no identity)
    std::uint16_t camera{kNoCamera}; // kNoCamera: drawn where it was recorded
    bool sprite{};
    // Where the same points were in the previous flip, when they were drawn then (filled in for the flip shown).
    bool x_moved{}, y_moved{};
    float x_before[3]{}, y_before[3]{};
};

// Where a register sits in a DrawKey.
constexpr std::size_t state_index(std::uint32_t reg) {
    for (std::size_t i = 0; i < kStateRegs.size(); ++i) {
        if (kStateRegs[i] == reg) return i;
    }
    return kStateRegs.size();
}

// A see-through sheet hanging right in front of the camera. It writes depth, which would hide the scene from the shadows, and
// the game needs that depth: it keeps what comes next from showing. So the shadows are worked out before it.
bool is_camera_haze(const DrawKey &key, const std::vector<GpuVertex> &vertices) {
    if ((key_reg(key, kAlphaBlendEnable) & 1u) == 0 || (key_reg(key, kZTestEnable) & 1u) == 0 || (key_reg(key, kZWriteDisable) & 1u) != 0) return false;
    // One alpha for the whole sheet: layers of ground fade from vertex to vertex.
    return !vertices.empty() && std::all_of(vertices.begin(), vertices.end(), [&](const GpuVertex &v) {
        return v.color[3] < 200u && v.color[3] == vertices.front().color[3] && v.inv_w > 1.0f / 60.0f;
    });
}

// Effects: blended and not writing depth (particles such as dust and smoke, but also layers such as the snow over the
// terrain).
bool is_effect(const DrawKey &key) {
    return (key[state_index(kAlphaBlendEnable)] & 1u) != 0 && (key[state_index(kZWriteDisable)] & 1u) != 0;
}

// A particle system reuses the memory of a particle that ended for a new one somewhere else, and the points are paired
// by that memory: moving them back drew the new particle on its way from the old one (fragments around the footsteps at
// 180 fps). A triangle of a reused particle jumps several times its own size in one flip, which the triangles of a layer
// such as the snow over the terrain never do (measured: none in a run through the village), although their points shift
// a little every flip and need their pairing. So in an effect, a piece (triangles joined by shared points) in which any
// fully paired triangle jumped more than twice its own size is drawn where this flip put it, through the interpolated
// camera, as a whole so that no shared point is torn apart. Everything else keeps its pairing.
void unpair_jumping_particles(std::vector<Origin> &origins) {
    for (const Origin &o : origins) {
        if (o.sprite) return; // triangles only (sprites take x and y from different points)
    }
    const std::size_t count = origins.size() / 3;
    if (count == 0) return;
    const auto distance = [](const float *a, const float *b) {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    // Triangles that jumped.
    std::vector<bool> jumped(count, false);
    bool any = false;
    for (std::size_t t = 0; t < count; ++t) {
        const Origin *p = &origins[t * 3];
        if (!p[0].x_moved || !p[1].x_moved || !p[2].x_moved) continue;
        const float size = std::max({distance(p[0].x_world, p[1].x_world), distance(p[1].x_world, p[2].x_world),
                                     distance(p[0].x_world, p[2].x_world)});
        const float jump = std::max({distance(p[0].x_world, p[0].x_before), distance(p[1].x_world, p[1].x_before),
                                     distance(p[2].x_world, p[2].x_before)});
        jumped[t] = jump > 2.0f * size;
        any = any || jumped[t];
    }
    if (!any) return;
    // Pieces: triangles that share a point (the same key) are joined.
    std::vector<std::size_t> parent(count);
    for (std::size_t i = 0; i < count; ++i) parent[i] = i;
    const auto root = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::unordered_map<std::uint64_t, std::size_t> owner;
    owner.reserve(origins.size());
    for (std::size_t i = 0; i < origins.size(); ++i) {
        if (origins[i].x_key == 0) continue;
        const auto [it, fresh] = owner.emplace(origins[i].x_key, i / 3);
        if (!fresh) parent[root(i / 3)] = root(it->second);
    }
    std::vector<bool> piece_jumped(count, false);
    for (std::size_t t = 0; t < count; ++t) {
        if (jumped[t]) piece_jumped[root(t)] = true;
    }
    for (std::size_t t = 0; t < count; ++t) {
        if (!piece_jumped[root(t)]) continue;
        for (std::size_t a = t * 3; a < t * 3 + 3; ++a) origins[a].x_moved = origins[a].y_moved = false;
    }
}

// Interpolation v2: a 3D triangle as the GE had it before clipping, to be moved, clipped and placed again for each
// in-between picture: its points in the world (after the world matrix), what the vertices carry, and its draw.
struct RawVertex {
    float world[3];
    float u, v;
    std::uint8_t color[4], spec[4];
    float fog;
};
struct RawTriangle {
    RawVertex v[3];
    std::uint32_t draw; // index into the flip's draw summaries
};

// Triangles of one draw that follow one another in a batch.
struct RawRun {
    std::uint32_t draw, count;
};

// How many times each key was seen (open addressing: made again every flip, so it allocates nothing once it has grown).
class KeyCounts {
public:
    void reset(std::size_t keys) {
        std::size_t capacity = 64;
        while (capacity < keys * 2) capacity <<= 1;
        slots_.assign(capacity, Slot{});
        used_ = 0;
    }
    void reset() { reset(used_); } // for about as many keys as last time
    std::uint32_t &operator[](std::uint64_t key) {
        if (used_ * 2 >= slots_.size()) grow();
        Slot &s = slots_[place(key)];
        if (s.key == 0) {
            s.key = key | (key == 0);
            ++used_;
        }
        return s.count;
    }
    [[nodiscard]] std::uint32_t count(std::uint64_t key) const { return slots_.empty() ? 0u : slots_[place(key)].count; }

private:
    struct Slot {
        std::uint64_t key{};
        std::uint32_t count{};
    };
    [[nodiscard]] std::size_t place(std::uint64_t key) const {
        key |= key == 0;
        const std::size_t mask = slots_.size() - 1;
        std::size_t i = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 20u) & mask;
        while (slots_[i].key != 0 && slots_[i].key != key) i = (i + 1) & mask;
        return i;
    }
    void grow() { // more keys than it was told
        std::vector<Slot> old(std::max<std::size_t>(64, slots_.size() * 2));
        old.swap(slots_);
        for (const Slot &s : old) {
            if (s.key != 0) slots_[place(s.key)] = s;
        }
    }
    std::vector<Slot> slots_;
    std::size_t used_ = 0;
};

// One batch of primitives as it was drawn, kept to draw it again between two flips (frame interpolation).
struct TapeEntry {
    DrawSetup setup;
    std::vector<GpuVertex> vertices;
    std::vector<Origin> origins; // one per vertex
    std::vector<RawTriangle> raw; // interpolation v2: the batch's 3D triangles before clipping
    std::vector<RawRun> runs;     // and which draws they are of
    bool raw_complete = true;     // every primitive of the batch is among them (no 3D sprite, no point without a world)
};

// A copy of a finished picture (the last two are kept).
struct Slot {
    GLuint texture{}, fbo{};
    GLsizei width{}, height{};
};

// The name the built-in textures' images go by among the pack images (a pack may use the same file names).
constexpr const char *kBuiltinImage = "builtin:";
// The `shown` name of a cached texture drawn with its HD text page (the page's texture is not the slot's own).
constexpr const char *kHdTextImage = "hd-text:";

std::uint8_t to_byte(float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

// ---------------------------------------------------------------- the backend

// Splits work between the drawing thread and up to three helpers, which sleep in between. The drawing thread starts at once
// and only waits for the helpers that took part: one that wakes up late finds nothing left to do.
class Crew {
public:
    Crew() = default;
    Crew(const Crew &) = delete;
    Crew &operator=(const Crew &) = delete;
    ~Crew() {
        {
            std::lock_guard lock(mutex_);
            quit_ = true;
        }
        wake_.notify_all();
        for (std::thread &t : threads_) t.join();
    }

    // Runs `work(from, to)` over [0, count) in pieces of `grain` items, from several threads at a time.
    void run(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)> &work) {
        const unsigned cores = std::thread::hardware_concurrency();
        if (count <= grain || cores < 3) {
            if (count > 0) work(0, count);
            return;
        }
        {
            std::lock_guard lock(mutex_);
            if (threads_.empty()) {
                for (unsigned k = 1; k < std::min(4u, cores - 1u); ++k) threads_.emplace_back([this] { help(); });
            }
            work_ = &work;
            count_ = count;
            grain_ = grain;
            next_.store(0, std::memory_order_relaxed);
            ++job_;
        }
        wake_.notify_all();
        take(work, count, grain);
        std::unique_lock lock(mutex_);
        work_ = nullptr;
        done_.wait(lock, [this] { return busy_ == 0; });
    }

private:
    void take(const std::function<void(std::size_t, std::size_t)> &work, std::size_t count, std::size_t grain) {
        for (;;) {
            const std::size_t from = next_.fetch_add(grain, std::memory_order_relaxed);
            if (from >= count) return;
            work(from, std::min(count, from + grain));
        }
    }
    void help() {
        use_cores(Cores::Fast); // a picture waits for it
        std::uint64_t last = 0;
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return quit_ || (work_ != nullptr && job_ != last); });
            if (quit_) return;
            last = job_;
            const auto *work = work_;
            const std::size_t count = count_, grain = grain_;
            ++busy_;
            lock.unlock();
            take(*work, count, grain);
            lock.lock();
            if (--busy_ == 0) done_.notify_one();
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(std::size_t, std::size_t)> *work_{};
    std::size_t count_{}, grain_{};
    std::atomic<std::size_t> next_{0};
    std::uint64_t job_{};
    int busy_{};
    bool quit_{};
};

class GlBackend final : public gpu::Backend {
public:
    GlBackend(SDL_Window *window, int scale, psprecomp::GuestMemory &memory, TextureFilter texture_filter,
              OverlayImage *overlay, int factor, LiveSettings *live)
        : window_(window), scale_(std::max(1, scale)), memory_(memory), live_(live != nullptr ? live : &own_live_), world_scale_(live_->world_scale),
          overlay_(overlay), factor_(std::clamp(factor, 1, 6)), interpolate_(factor > 1), picture_rate_(factor_) {
        if (live == nullptr) own_live_.texture_filter = texture_filter;
        open_texture_pack();
        const char *hud_log = std::getenv("MHF_HUD_LOG");
        hud_log_ = hud_log != nullptr && hud_log[0] == '1';
        if (const char *every = std::getenv("MHF_HUD_LOG_EVERY")) hud_log_every_ = static_cast<std::uint64_t>(std::max(1, std::atoi(every)));
    }
    // The one that puts the pictures on the window for `owner`, on a thread and with an OpenGL context of its own (start_window).
    explicit GlBackend(GlBackend &owner)
        : window_(owner.window_), scale_(owner.scale_), memory_(owner.memory_), live_(owner.live_), world_scale_(owner.world_scale_),
          overlay_(owner.overlay_), factor_(owner.factor_), interpolate_(false), picture_rate_(owner.factor_), owner_(&owner), shown_(owner.shown_) {}

    ~GlBackend() override {
        stop_window();
#if defined(__ANDROID__)
        SDL_RemoveEventWatch(&GlBackend::watch_app, this);
#endif
        stop_placing();
        if (placing_thread_.joinable()) {
            {
                std::lock_guard lock(placing_mutex_);
                placing_quit_ = true;
            }
            placing_wake_.notify_all();
            placing_thread_.join();
        }
        if (context_ != nullptr) SDL_GL_DestroyContext(context_);
    }

    bool init();
    bool init_context();

    // The round shadows' image is a corner of a texture the game shares with dust and other effects. Some monsters' are
    // drawn from that same corner in other ways (white over a dark image, opaque, writing the depth): what is drawn from only
    // that corner, blended over, and comes out as dark as a round shadow is one too. Dust from the same image stays: it comes
    // out light. Learnt again in each zone, as each map has its own texture at that address.
    struct BlobCorner {
        float u0{1e9f}, v0{1e9f}, u1{-1e9f}, v1{-1e9f};
        std::vector<std::uint32_t> texels;
        std::uint32_t width{}, height{};
        float shade[3]{1.0f, 1.0f, 1.0f}; // the image's colour there, weighted by its alpha
        std::unordered_map<std::uint64_t, std::array<float, 3>> cells; // the shade of other places of its size, by where
    };
    std::unordered_map<std::uint32_t, BlobCorner> blob_corners_; // by texture address, for the zone shadow_zone_
    static void blob_shade(BlobCorner &k) { blob_shade(k, k.u0, k.v0, k.u1, k.v1, k.shade); }
    static void blob_shade(const BlobCorner &k, float u0, float v0, float u1, float v1, float *shade) {
        if (k.texels.empty() || k.width == 0 || k.height == 0) return;
        const auto x0 = static_cast<std::uint32_t>(std::clamp(u0 * k.width, 0.0f, k.width - 1.0f));
        const auto x1 = static_cast<std::uint32_t>(std::clamp(u1 * k.width, 0.0f, k.width - 1.0f));
        const auto y0 = static_cast<std::uint32_t>(std::clamp(v0 * k.height, 0.0f, k.height - 1.0f));
        const auto y1 = static_cast<std::uint32_t>(std::clamp(v1 * k.height, 0.0f, k.height - 1.0f));
        double sum[3]{}, weight = 0.0;
        for (std::uint32_t y = y0; y <= y1; ++y) {
            for (std::uint32_t x = x0; x <= x1; ++x) {
                const std::uint32_t px = k.texels[static_cast<std::size_t>(y) * k.width + x];
                const double alpha = static_cast<double>(px >> 24u);
                for (int i = 0; i < 3; ++i) sum[i] += alpha * static_cast<double>((px >> (8u * i)) & 0xFFu);
                weight += alpha;
            }
        }
        if (weight <= 0.0) return;
        for (int i = 0; i < 3; ++i) shade[i] = static_cast<float>(sum[i] / weight / 255.0);
    }
    bool hidden_round_shadow(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) {
        if (live_ == nullptr || !live_->shadow.load(std::memory_order_relaxed)) return false;
        const std::uint32_t tex = (ge.reg(kTexAddr0) & 0xFFFFF0u) | ((ge.reg(kTexBufWidth0) & 0x0F0000u) << 8u);
        if (hidden_round_shadow_rule(ge, a)) {
            BlobCorner &k = blob_corners_[tex];
            bool grew = false;
            for (const gpu::Vertex *v : {&a, &b, &c}) {
                if (v->u < k.u0) k.u0 = v->u, grew = true;
                if (v->u > k.u1) k.u1 = v->u, grew = true;
                if (v->v < k.v0) k.v0 = v->v, grew = true;
                if (v->v > k.v1) k.v1 = v->v, grew = true;
            }
            if (k.texels.empty() && (ge.reg(kTextureMapEnable) & 1u) != 0) {
                const auto info = ge.texture_info();
                if (info.width != 0 && info.height != 0 && info.width <= 1024 && info.height <= 1024) {
                    k.width = info.width;
                    k.height = info.height;
                    k.texels.resize(static_cast<std::size_t>(info.width) * info.height);
                    ge.decode_texture(k.texels.data());
                    grew = true;
                }
            }
            if (grew) blob_shade(k);
            return true;
        }
        if (!a.has_world || (ge.reg(kAlphaBlendEnable) & 1u) == 0 || (ge.reg(kTextureMapEnable) & 1u) == 0 || ge.reg(kBlendMode) != 0x32u) return false;
        const auto corner = blob_corners_.find(tex);
        if (corner == blob_corners_.end()) return false;
        BlobCorner &k = corner->second;
        constexpr float e = 0.002f;
        bool inside = true;
        for (const gpu::Vertex *v : {&a, &b, &c})
            inside = inside && v->u >= k.u0 - e && v->u <= k.u1 + e && v->v >= k.v0 - e && v->v <= k.v1 + e;
        // As dark as the hunters' round shadow comes out (their grey of up to 35 over the image): up to 60 of 255.
        float out = std::max({a.r * k.shade[0], a.g * k.shade[1], a.b * k.shade[2]});
        // Some monsters' round shadow is another image of the same size next to the hunters' (the snowy mountains: just
        // above it), learnt only where one was also drawn the hunters' way. A place of that size, as dark: one too.
        if (!inside) {
            const float u0 = std::min({a.u, b.u, c.u}), u1 = std::max({a.u, b.u, c.u});
            const float v0 = std::min({a.v, b.v, c.v}), v1 = std::max({a.v, b.v, c.v});
            const float w = k.u1 - k.u0, h = k.v1 - k.v0;
            if (w > 0.0f && h > 0.0f && std::fabs((u1 - u0) - w) <= 0.15f * w + e && std::fabs((v1 - v0) - h) <= 0.15f * h + e && !k.texels.empty()) {
                const std::uint64_t where = static_cast<std::uint64_t>(std::lround(u0 * 4096.0f)) << 32u | static_cast<std::uint32_t>(std::lround(v0 * 4096.0f));
                auto cell = k.cells.find(where);
                if (cell == k.cells.end()) {
                    std::array<float, 3> shade{1.0f, 1.0f, 1.0f};
                    blob_shade(k, u0, v0, u1, v1, shade.data());
                    cell = k.cells.emplace(where, shade).first;
                }
                out = std::max({a.r * cell->second[0], a.g * cell->second[1], a.b * cell->second[2]});
                inside = true;
            }
        }
        inside = inside && out <= 60.0f;
        return inside && live_ != nullptr && live_->shadow.load(std::memory_order_relaxed);
    }

    // The game's own round shadows under hunters and monsters: over the ground without writing the depth, always the same dark
    // grey, and nothing else that dark was drawn with this alpha test.
    bool hidden_round_shadow_rule(const gpu::Ge &ge, const gpu::Vertex &a) {
        if ((ge.reg(kZWriteDisable) & 1u) == 0 || ge.reg(kBlendMode) != 0x32u || a.a < 250.0f || ge.reg(kAlphaTest) != 0x00FF0006u) return false;
        const auto dark_grey = [](float value) { return value >= 15.0f && value <= 35.0f; };
        if (!dark_grey(a.r) || !dark_grey(a.g) || !dark_grey(a.b)) return false;
        return live_ != nullptr && live_->shadow.load(std::memory_order_relaxed);
    }

    void triangle(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) override {
        if (hidden_round_shadow(ge, a, b, c)) return;
        prepare(ge);
        if (!through_ && !(a.has_world && b.has_world && c.has_world)) raw_incomplete(); // a 3D line, say
        const bool flat = (ge.reg(kShadeMode) & 1u) == 0;
        push(a, flat ? &c : nullptr);
        push(b, flat ? &c : nullptr);
        push(c, nullptr);
        setup_.largest_draw = std::max(setup_.largest_draw, ++draw_triangles_);
        if (needs_origins()) {
            const std::uint16_t camera = a.has_world && b.has_world && c.has_world ? camera_for(ge) : kNoCamera;
            record(a, a, camera, false);
            record(b, b, camera, false);
            record(c, c, camera, false);
        }
    }

    void draw_started(const gpu::DrawInfo &draw) override {
        ++draw_serial_; // the GE's state can only have changed since the last draw
        if (draw.layer != draw_layer_) draw_batch(); // a batch holds draws of one layer (see size_hud)
        draw_layer_ = draw.layer;
        draw_triangles_ = 0;
        shadow_begin_draw(draw);
        if (!interpolate_) return;
        draw_use_ = ++draw_uses_[draw.vertex_address];
        recording_.push_back(interpolation::summarize(draw));
        if (world_scale_ != 1.0f) interpolation::rescale(recording_.back(), world_scale_);
        recording_viewports_.push_back(draw.viewport);
    }

    void triangle_unclipped(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) override {
        if (hidden_round_shadow(ge, a, b, c)) return;
        if (shadow_draw_ok_) {
            shadow_capture(ge, a, b, c);
        }
        if (!interpolate_ || !v2_enabled_ || recording_.empty()) return;
        prepare(ge);
        if (!a.has_world || !b.has_world || !c.has_world) {
            raw_incomplete();
            return;
        }
        const bool flat = (ge.reg(kShadeMode) & 1u) == 0;
        RawTriangle t;
        t.draw = static_cast<std::uint32_t>(recording_.size() - 1);
        {
            // Where the draw's geometry is (interpolation::DrawSummary::world_sum), for telling apart instances that
            // share a matrix.
            interpolation::DrawSummary &summary = recording_.back();
            for (const gpu::Vertex *v : {&a, &b, &c}) {
                for (int k = 0; k < 3; ++k) summary.world_sum[static_cast<std::size_t>(k)] += v->world[k] * world_scale_;
            }
            summary.world_points += 3u;
        }
        const gpu::Vertex *in[3] = {&a, &b, &c};
        for (int i = 0; i < 3; ++i) {
            const gpu::Vertex &v = *in[i];
            const gpu::Vertex &col = flat ? c : v; // flat shading: the last vertex's colour
            RawVertex &r = t.v[i];
            for (int k = 0; k < 3; ++k) r.world[k] = v.world[k] * world_scale_;
            r.u = v.u;
            r.v = v.v;
            r.color[0] = to_byte(col.r); r.color[1] = to_byte(col.g); r.color[2] = to_byte(col.b); r.color[3] = to_byte(col.a);
            r.spec[0] = to_byte(col.sr); r.spec[1] = to_byte(col.sg); r.spec[2] = to_byte(col.sb); r.spec[3] = 0;
            r.fog = v.fog;
        }
        raw_batch_.push_back(t);
        if (raw_runs_.empty() || raw_runs_.back().draw != t.draw) raw_runs_.push_back({t.draw, 0u});
        ++raw_runs_.back().count;
    }

    // The usual case of the two above, with what does not change from one triangle to the next worked out once, and each vertex
    // turned into the backend's own form once however many triangles share it.
    void triangles(const gpu::Ge &ge, const Triangles &all) override {
        const bool flat = (ge.reg(kShadeMode) & 1u) == 0;
        if (all.count == 0) return;
        if (flat || !interpolate_ || !v2_enabled_ || recording_.empty() || shadow_draw_ok_ || live_->shadow.load(std::memory_order_relaxed)) {
            Backend::triangles(ge, all);
            return;
        }
        prepare(ge);
        if (through_ || !raw_complete_) {
            Backend::triangles(ge, all);
            return;
        }
        if (corner_raw_.size() < all.vertices) {
            corner_raw_.resize(all.vertices);
            corner_gpu_.resize(all.vertices);
            corner_known_.resize(all.vertices);
        }
        std::fill_n(corner_known_.begin(), all.vertices, std::uint8_t{0});
        for (std::size_t i = 0; i < all.count * 3; ++i) corner_known_[all.corners[i]] |= all.outside[i / 3] != 0 ? 1u : 3u;
        for (std::size_t i = 0; i < all.vertices; ++i) {
            if (corner_known_[i] == 0) continue;
            const gpu::Vertex &v = all.clip[i];
            const float second[4] = {v.sr, v.sg, v.sb, 0.0f};
            RawVertex &r = corner_raw_[i];
            for (int k = 0; k < 3; ++k) r.world[k] = v.world[k] * world_scale_;
            r.u = v.u;
            r.v = v.v;
            gpu::Four::bytes(&v.r, r.color);
            gpu::Four::bytes(second, r.spec);
            r.fog = v.fog;
            if (corner_known_[i] == 1) continue; // of no triangle that is drawn: it may be behind the eye
            const gpu::Vertex &s = all.screen[i];
            GpuVertex &g = corner_gpu_[i];
            g.x = s.x;
            g.y = s.y;
            g.z = s.z;
            g.inv_w = s.w > 0.0f ? s.w : 1.0f;
            g.u = r.u;
            g.v = r.v;
            std::memcpy(g.color, r.color, 4);
            std::memcpy(g.spec, r.spec, 4);
            g.fog = r.fog;
        }
        const auto draw = static_cast<std::uint32_t>(recording_.size() - 1);
        interpolation::DrawSummary &summary = recording_.back();
        const std::size_t raw_from = raw_batch_.size(), from = batch_.size();
        raw_batch_.resize(raw_from + all.count);
        batch_.resize(from + all.count * 3);
        RawTriangle *raw = raw_batch_.data() + raw_from;
        GpuVertex *out = batch_.data() + from;
        for (std::size_t i = 0; i < all.count; ++i, ++raw) {
            const std::uint32_t *const k = all.corners + i * 3;
            for (std::size_t c = 0; c < 3; ++c) {
                raw->v[c] = corner_raw_[k[c]];
                for (std::size_t axis = 0; axis < 3; ++axis) summary.world_sum[axis] += raw->v[c].world[axis];
            }
            raw->draw = draw;
            if (all.outside[i] != 0) continue;
            for (std::size_t c = 0; c < 3; ++c) *out++ = corner_gpu_[k[c]];
        }
        summary.world_points += static_cast<std::uint32_t>(all.count * 3);
        if (raw_runs_.empty() || raw_runs_.back().draw != draw) raw_runs_.push_back({draw, 0u});
        raw_runs_.back().count += static_cast<std::uint32_t>(all.count);
        const std::size_t drawn = static_cast<std::size_t>(out - (batch_.data() + from));
        if (from == 0 && drawn != 0) batch_layer_ = draw_layer_;
        batch_.resize(from + drawn);
        draw_triangles_ += static_cast<decltype(draw_triangles_)>(drawn / 3);
        if (drawn != 0) setup_.largest_draw = std::max(setup_.largest_draw, draw_triangles_);
    }

    void sprite(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b) override {
        prepare(ge);
        if (!through_) raw_incomplete(); // a 3D sprite: interpolation v2 cannot make this batch again
        gpu::Vertex tl = b, tr = b, bl = b, br = b;
        tl.x = a.x; tl.y = a.y; tl.u = a.u; tl.v = a.v;
        tr.x = b.x; tr.y = a.y; tr.u = b.u; tr.v = a.v;
        bl.x = a.x; bl.y = b.y; bl.u = a.u; bl.v = b.v;
        // A 2D sprite whose second corner is up and right (or down and left) of its first shows its texture turned a
        // quarter: the other two corners swap their texture coordinates (as the PSP draws it; PPSSPP does the same).
        // The bowgun and bow sight's vertical pieces are drawn so (issue #77): without this they came out stretched.
        if (through_ && ((a.x < b.x && a.y > b.y) || (a.x > b.x && a.y < b.y))) {
            std::swap(tr.u, bl.u);
            std::swap(tr.v, bl.v);
        }
        for (gpu::Vertex *v : {&tl, &tr, &bl, &br}) v->w = 1.0f; // sprites interpolate linearly
        push(tl, nullptr);
        push(tr, nullptr);
        push(bl, nullptr);
        push(tr, nullptr);
        push(br, nullptr);
        push(bl, nullptr);
        draw_triangles_ += 2;
        setup_.largest_draw = std::max(setup_.largest_draw, draw_triangles_);
        if (needs_origins()) {
            const std::uint16_t camera = a.has_world && b.has_world ? camera_for(ge) : kNoCamera;
            record(a, a, camera, true); // top left: x and y from a
            record(b, a, camera, true); // top right
            record(a, b, camera, true); // bottom left
            record(b, a, camera, true);
            record(b, b, camera, true); // bottom right
            record(a, b, camera, true);
        }
    }

    void block_transfer(std::uint32_t src, std::uint32_t src_stride, std::uint32_t sx, std::uint32_t sy,
                        std::uint32_t dst, std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy,
                        std::uint32_t width, std::uint32_t height, std::uint32_t bpp) override;

    void flush() override;

    void present(std::uint32_t address, std::uint32_t stride, std::uint32_t pixel_format) override;

    [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> next_wakeup() const override {
        if (pacing_.active) return pacing_.next_due;
        if (overlay_ != nullptr) { // the menu is up: redraw it every refresh, even when the game shows nothing new
            std::lock_guard lock(overlay_->mutex);
            if (overlay_->continuous) return std::max(last_show_, window_until_) + std::chrono::milliseconds(16);
        }
        return std::nullopt;
    }
    void tick() override;
    void waited(std::chrono::steady_clock::duration time) override { spare_ += time; }
    [[nodiscard]] std::chrono::steady_clock::duration tick_time() const override { return mid_list_time_; }

private:
    struct RenderTarget;
    // Projected shadows: the 3D of the picture by object, in eye space.
    struct ShadowGroup { // the draws of one picture that share their matrices: one object
        std::array<float, 12> world{}, view{};
        bool skinned{};
        float axis[3][3]{};                      // the world matrix's axes, unscaled, to measure the object in its own frame
        float low[3]{1e30f, 1e30f, 1e30f}, high[3]{-1e30f, -1e30f, -1e30f}; // its bounds in that frame
        float eye_low[3]{1e30f, 1e30f, 1e30f}, eye_high[3]{-1e30f, -1e30f, -1e30f};
        std::uint32_t triangles{};
        std::uint64_t place{};                   // how far it stands from the picture's first object, which the camera does not change
        [[nodiscard]] float size() const {
            return std::max({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
        }
    };
    struct ShadowDraw {
        std::uint64_t known_key{};
        std::uint32_t group{}, first{}, count{}, target{};
        GLuint texture{};
        float xform[4]{1, 1, 0, 0};
        std::int32_t func{1}, ref{}, mask{255}, clamp_s{}, clamp_t{};
        bool cutout{};                           // a texture with real holes: leaves, fronds, grass
        bool blended{};                          // layers over the ground, haze: no whole-map shadows from these
        bool translucent{};                      // blended with a texture that fades: clouds, haze, dust
        bool has_holes{};                        // its texture has some clear texels
        std::uint64_t texture_hash{};            // which of the game's textures it uses (0: none)
        int zone{-1};                            // the zone of its pack image
        std::uint32_t vertices{};                // where the game keeps its vertices: the same from one flip to the next
        std::uint32_t fog_color{};
        float fog_low{1e30f}, fog_high{-1e30f}; // how much of its own colour the fog leaves: 1 all, 0 none
        std::uint32_t paint[7]{};                // how it paints, for the test views: blend, its two fixed colours, colour mask, alpha test, texture function, material
        std::uint8_t listed{};                   // the game's list says what its texture is: 1 air, 2 solid, 3 inside of a cave
        float holes{-1.0f}, alpha_low{255.0f}, alpha_high{0.0f}; // the texture's clear share; the vertices' alpha
        float low[3]{1e30f, 1e30f, 1e30f}, high[3]{-1e30f, -1e30f, -1e30f}; // its bounds in the object's frame
        [[nodiscard]] float size() const { return std::max({high[0] - low[0], high[1] - low[1], high[2] - low[2]}); }
        [[nodiscard]] float height() const { return high[1] - low[1]; }
        [[nodiscard]] float width() const { return std::max(high[0] - low[0], high[2] - low[2]); }
    };
    struct ShadowRange { // what of the picture goes into the map
        std::uint32_t draw{}, first{}, count{};
    };
    // Everything a picture's shadows need to be worked out again from its depth (an in-between picture).
    struct ShadowPass {
        bool valid{};
        std::uint64_t generation{};
        std::uint32_t address{};
        int map{};
        float proj[6]{}, vz[2]{}, vp[4]{};
        float center[3]{}, right[3]{}, up[3]{}, dir[3]{};
        float half{}, darkness{}, drop{};
        float fog[3]{};                          // the game's fog end and scale, and 1 where the shadows fade in it
        float player_center[3]{}, player_half{}; // the player's own map (half 0: none)
        int facing{};                            // which buffer holds the surfaces turned away from the sun
        float facing_motion[12]{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; // from the eye space they were worked out in to this one's
    };
    struct ShadowKept {
        std::uint64_t generation{};
        std::vector<float> vertices; // eye x, y, z and u, v, as in shadow_vertices_
        std::vector<KeptRange> ranges;
    };
    struct ShadowMapGeometry {
        std::span<const float> vertices;
        std::span<const KeptRange> ranges;
        bool uploaded{};
    };
    // Gives each of `kept`'s player pieces its partner in `older` (shadow_pairs_): the same model, the nearest once `motion`
    // brings it into `kept`'s eye space, no farther than `reach`.
    void pair_player_pieces(const ShadowKept &kept, const ShadowKept &older, const interpolation::Matrix &motion, float reach);
    // Consecutive passes over the same geometry share one upload to shadow_vbo_.
    // `fbo` overrides the target map. `moving_only` draws over cached scenery and skips its fixed pieces.
    void draw_shadow_map(const ShadowPass &p, ShadowMapGeometry &geometry, bool player, GLuint fbo = 0,
                         bool moving_only = false);
    // The low quality of a phone: cheaper shadows than a computer's. Without the mask of the see-through effects too, whose
    // target is as big as the picture and is changed to in the middle of the scene.
    bool shadow_light() const {
#if defined(MHF_GLES)
        return live_->shadow_quality.load(std::memory_order_relaxed) == 0;
#else
        return false;
#endif
    }
    void shadow_forget_scenery();
    void shadow_begin_draw(const gpu::DrawInfo &draw);
    void shadow_capture(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c);
    bool shadow_setup();
    void run_shadow(RenderTarget &rt);
    void apply_shadow(RenderTarget &rt, const ShadowPass &p, const float *eye_to_map);
    void apply_live_scale();
    void apply_live_fps();
    void set_factor(int factor);
    void build_blur(GLuint source, float uv_max_x, float uv_max_y);
    void draw_blurred_background(int window_w, int window_h);
    struct RenderTarget {
        std::uint32_t address{}; // VRAM offset
        std::uint32_t stride{};  // pixels per line
        std::uint32_t width{}, height{};
        std::uint32_t format{};
        GLuint fbo{}, color{}, depth{};
        std::uint64_t last_draw{}; // present count when last drawn by the GE
        std::uint64_t last_use{};
        std::uint64_t copied{}; // present count + 1 when last copied back to VRAM (copy_shown_to_vram), 0: never
        [[nodiscard]] std::uint32_t bytes_per_pixel() const { return format == 3 ? 4u : 2u; }
        [[nodiscard]] std::uint32_t end() const { return address + stride * height * bytes_per_pixel(); }
    };
    struct CachedTexture {
        GLuint texture{};
        std::uint64_t hash{};
        std::uint64_t texels{}; // the hash of its bytes alone (Ge::texture_hash)
        std::uint64_t checked_frame{~0ull};
        std::uint64_t checked_clut{~0ull};
        std::uint64_t last_use{};
        // Texture pack: the image drawn instead of the game's (`shown`: its texture is then pack_images_'s, not this
        // slot's), the one being decoded for it (its name and files, and the loader generation last looked at), the
        // part of the texture it covers, its [filtering], and the lowest row drawn in through mode (512-tall textures
        // are hashed down to it).
        bool mips{};
        std::uint8_t filter{};
        float uv_scale[2]{1.0f, 1.0f};
        std::string pending, shown; // being decoded; on the GPU
        std::vector<std::filesystem::path> pending_files;
        std::uint64_t pending_generation{~0ull};
        std::uint16_t max_seen_v{}, keyed_max_v{};
        float holes{-1.0f}; // projected shadows: the share of texels clearly transparent (alpha < 128); < 0: not counted yet
        int zone{-1};       // projected shadows: the part of a map its pack image belongs to, by its folder (-1: none)
        std::uint64_t visit{};     // the last one it was counted in (TextureUse)
        std::uint64_t hd_sheets{}; // a page of HD text: sheets_generation_ when it was drawn
    };

    void prepare(const gpu::Ge &ge) {
        if (have_state_ && prepared_serial_ == draw_serial_) return; // the same draw: the same state
        prepared_serial_ = draw_serial_;
        DrawKey key{};
        for (std::size_t i = 0; i < kStateRegs.size(); ++i) key[i] = ge.reg(kStateRegs[i]);
        key[kStateRegs.size()] = static_cast<std::uint32_t>(ge.clut_generation());
        key[kStateRegs.size() + 1] = ge.reg(kMaskAlpha);
        if (have_state_ && key == state_key_) return;
        draw_batch();
        if (pacing_.active && mid_list_ < mid_list_most_) tick_mid_list();
        state_key_ = key;
        apply_state(ge);
        have_state_ = true;
    }

    void push(const gpu::Vertex &v, const gpu::Vertex *color_from) {
        const gpu::Vertex &c = color_from != nullptr ? *color_from : v;
        GpuVertex g{};
        g.x = v.x;
        g.y = v.y;
        g.z = v.z;
        g.inv_w = through_ ? 1.0f : (v.w > 0.0f ? v.w : 1.0f);
        g.u = through_ ? v.u / tex_width_ : v.u;
        g.v = through_ ? v.v / tex_height_ : v.v;
        // Texture packs hash 512-tall textures drawn in through mode only down to the lowest row drawn.
        if (seen_v_ != nullptr && through_ && v.v > static_cast<float>(*seen_v_)) *seen_v_ = static_cast<std::uint16_t>(std::min(512.0f, std::ceil(v.v)));
        gpu::Four::bytes(&c.r, g.color);
        const float second[4] = {c.sr, c.sg, c.sb, 0.0f};
        gpu::Four::bytes(second, g.spec);
        g.fog = v.fog;
        if (batch_.empty()) batch_layer_ = draw_layer_;
        batch_.push_back(g);
    }

    // Frame interpolation: the camera of the vertices being drawn (an index into cameras_), and where each recorded
    // vertex came from.
    std::uint16_t camera_for(const gpu::Ge &ge) {
        if (camera_ != kNoCamera && camera_generation_ == ge.camera_generation()) return camera_; // nothing was written
        camera_generation_ = ge.camera_generation();
        return find_camera(ge);
    }
    std::uint16_t find_camera(const gpu::Ge &ge) {
        Camera c;
        std::copy(ge.view_matrix().m.begin(), ge.view_matrix().m.end(), c.view.begin());
        std::copy(ge.proj_matrix().m.begin(), ge.proj_matrix().m.end(), c.proj.begin());
        c.viewport = {gpu::float24(ge.reg(kViewportXScale)), gpu::float24(ge.reg(kViewportYScale)),
                      gpu::float24(ge.reg(kViewportZScale)), gpu::float24(ge.reg(kViewportXCenter)),
                      gpu::float24(ge.reg(kViewportYCenter)), gpu::float24(ge.reg(kViewportZCenter)),
                      static_cast<float>(ge.reg(kOffsetX) & 0xFFFFu) / 16.0f,
                      static_cast<float>(ge.reg(kOffsetY) & 0xFFFFu) / 16.0f};
        if (camera_ < cameras_.size() && cameras_[camera_] == c) return camera_;
        for (std::size_t i = 0; i < cameras_.size(); ++i) {
            if (cameras_[i] == c) return camera_ = static_cast<std::uint16_t>(i);
        }
        if (cameras_.size() >= kNoCamera) return kNoCamera;
        cameras_.push_back(c);
        return camera_ = static_cast<std::uint16_t>(cameras_.size() - 1);
    }
    [[nodiscard]] std::uint64_t key_of(const gpu::Vertex &v) const {
        return v.source == 0 ? 0 : (static_cast<std::uint64_t>(draw_use_) << 32u) | v.source;
    }
    void record(const gpu::Vertex &x_from, const gpu::Vertex &y_from, std::uint16_t camera, bool sprite) {
        Origin o;
        std::copy(x_from.world, x_from.world + 3, o.x_world);
        std::copy(y_from.world, y_from.world + 3, o.y_world);
        o.x_key = key_of(x_from);
        o.y_key = key_of(y_from);
        o.camera = camera;
        o.sprite = sprite;
        batch_origins_.push_back(o);
    }
    void place_again(const TapeEntry &entry, const std::vector<Camera> &cameras, std::span<GpuVertex> vertices,
                     float t) const;

    void apply_state(const gpu::Ge &ge);
    void emit_state(const DrawSetup &setup, RenderTarget &rt);
    static void find_clear(DrawSetup &setup, const std::vector<GpuVertex> &batch);
    void clear_target(const DrawSetup &setup, const RenderTarget &rt);
    [[nodiscard]] bool clears_all(const DrawSetup &setup, const RenderTarget &rt) const;
    // A run of batches drawn in a row only sends the driver what changes from one to the next: a phone's driver takes
    // longer over the some forty calls of a batch's whole state than the GPU over its few triangles. `forget_state` before
    // the run and after anything else that uses OpenGL in the middle of it; batches that end up with the same state and
    // follow each other in the buffer are one draw call (`draw_range`, sent by `finish_run`).
    enum Sent : std::size_t {
        kSentProgram, kSentTexture, kSentTarget, kSentScissorTest, kSentScissor, kSentColorMask, kSentDepthTest, kSentDepthFunc,
        kSentDepthMask, kSentBlend, kSentBlendColor, kSentBlendMode, kSentSampler,
        // From here on, the uniforms: each of the two programs keeps its own (kept past kSentCount for the second).
        kSentUniforms, kSentTargetSize = kSentUniforms, kSentUvXform, kSentClear, kSentTexEnable, kSentAlphaFunc, kSentAlphaRef,
        kSentZRangeEnable, kSentZRange, kSentTexFunc, kSentEnv, kSentFogEnable, kSentFogColor, kSentCount,
        kSentSlots = kSentCount + (kSentCount - kSentUniforms)
    };
    using SentValue = std::array<std::uint32_t, 4>;
    std::array<SentValue, kSentSlots> sent_{};
    std::array<bool, kSentSlots> sent_known_{};
    bool plain_{}; // the program in use
    std::unordered_map<GLuint, std::uint32_t> sent_params_; // per texture, the parameters emit_state last gave it
    std::size_t run_first_{}, run_count_{};
    void forget_state() {
        finish_run();
        sent_known_.fill(false);
        if (sampler_on_) gl_.BindSampler(0, 0);
        sampler_on_ = false;
    }
    // How a texture is read is kept in the texture, which both contexts share: the one of the window thread, which draws other
    // pictures at the same time, says it apart.
    std::map<std::uint32_t, GLuint> samplers_; // by emit_state's `params`
    bool sampler_on_{};
    void bind_sampler(std::uint32_t params, bool linear, bool clamp_s, bool clamp_t, bool mips, bool strict_nearest);
    template <typename Call>
    void send(std::size_t what, const SentValue &value, Call &&call) {
        if (plain_ && what >= kSentUniforms) what += kSentCount - kSentUniforms;
        if (sent_known_[what] && sent_[what] == value) return;
        finish_run(); // with the state it was collected under
        call();
        sent_[what] = value;
        sent_known_[what] = true;
    }
    void draw_range(std::size_t first, std::size_t count) {
        if (run_count_ != 0 && first == run_first_ + run_count_) {
            run_count_ += count;
            return;
        }
        finish_run();
        run_first_ = first;
        run_count_ = count;
    }
    void finish_run() {
        if (run_count_ == 0) return;
        gl_.DrawArrays(GL_TRIANGLES, static_cast<GLint>(run_first_), static_cast<GLsizei>(run_count_));
        run_count_ = 0;
    }
    // A texture's name, from a stock of them: asking a driver that works on a thread of its own for one makes it finish
    // everything it was sent first, and a scene whose textures move takes dozens in a flip.
    GLuint new_texture() {
        if (texture_names_.empty()) {
            texture_names_.resize(256);
            gl_.GenTextures(static_cast<GLsizei>(texture_names_.size()), texture_names_.data());
        }
        const GLuint name = texture_names_.back();
        texture_names_.pop_back();
        return name;
    }
    void submit();
    void show(GLuint texture, float uv_max_x, float uv_max_y, bool interpolated = false);
    void finish_flip();
    void copy_shown_to_vram(RenderTarget *shown);
    bool present_interpolated(RenderTarget &shown, const float uv_max[2]);
    [[nodiscard]] float phase_at(std::chrono::steady_clock::time_point when) const;
    void show_between(float phase);
    void show_final();
    void flush_pictures();
    void ensure_slot(Slot &slot, GLsizei w, GLsizei h);
    struct Range {
        std::size_t first{}, count{};
    };
    // An in-between picture worked out and not drawn yet: its vertices in one buffer, uploaded once and drawn batch by batch
    // from ranges of it, and how the camera and the ground moved, for the shadows.
    struct Placed {
        enum State : std::uint8_t { Waiting, Working, Ready } state = Waiting;
        std::vector<GpuVertex> vertices;
        std::vector<Range> ranges;
        interpolation::Matrix camera_at{};    // the camera's motion up to its moment
        interpolation::Matrix scene_motion{}; // how the scenery itself moved, from the flip to its moment
        interpolation::Matrix scene_whole{};  // and over the whole flip, from the one before
        bool scene_moved{};
        double calc_us{};
    };
    void place_between(const std::vector<TapeEntry> &now, const std::vector<TapeEntry> &before, float t, Placed &out);
    void placing_main();
    void start_placing(int factor);
    void stop_placing();
    [[nodiscard]] std::size_t picture_index(float phase) const;
    [[nodiscard]] const Placed *placed_picture(std::size_t index, bool wait);
    void render_between(const RenderTarget &shown, const std::vector<TapeEntry> &now, const Slot &before_slot, const Placed &placed, float t);
    void draw_batch();
    bool ensure_smaa(GLsizei w, GLsizei h);
    void drop_smaa_targets();
    void apply_smaa(RenderTarget &rt);
    bool shadow_effect(const DrawSetup &setup, const GpuVertex *vertices, std::size_t count);
    // The game's layers 8 and on (its weather: a swamp's mist coming down, a sandstorm) are drawn over the shadows, as a haze is:
    // they veil them as they veil the rest of the picture.
    static bool weather_sheet(const DrawSetup &setup) {
        return setup.layer != gpu::DrawInfo::kNoLayer && setup.layer >= 8u && !setup.through &&
               (key_reg(setup.key, kZWriteDisable) & 1u) != 0 && (key_reg(setup.key, kAlphaBlendEnable) & 1u) != 0;
    }
    // The textures drawn in the effects' layers in a zone's first flips: the map's own (the jungle sorts its plants there,
    // swaying, so they move every flip too), not effects, which come later.
    std::unordered_set<std::uint64_t> fx_map_textures_;
    int fx_zone_ = -2;
    std::uint64_t fx_zone_frame_{};
    // The layer of the batch shadow_mask_wanted last took, and whether it was one of the map's own textures.
    std::uint32_t shadow_mask_layer_ = 0xFFFFu;
    bool shadow_mask_moving_ = true;
    void size_hud();
    void finish_hud_flip();
    [[nodiscard]] bool shown_target(std::uint32_t address) const {
        return std::find(shown_targets_.begin(), shown_targets_.end(), address) != shown_targets_.end();
    }
    void read_back();
    RenderTarget &target_for(std::uint32_t address, std::uint32_t stride, std::uint32_t format,
                             std::uint32_t needed_height);
    RenderTarget *find_target(std::uint32_t vram_offset, bool drawn_only);
    void allocate(RenderTarget &rt, std::uint32_t height);
    GLuint texture_for(const gpu::Ge &ge, float uv_xform[4]);
    void upload_rect(RenderTarget &rt, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h);
    void copy_to_ram(RenderTarget &from, std::uint32_t src, std::uint32_t sx, std::uint32_t sy, std::uint32_t dst,
                     std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy, std::uint32_t width, std::uint32_t height);
    GLuint compile(const char *vertex, const char *fragment);
    // Where a program keeps a uniform, asked of the driver once: the shadows alone set some sixty of them in every picture. The
    // names are literals, so the pointer is enough to tell them apart.
    GLint uniform(GLuint program, const char *name) {
        auto &places = uniforms_[program];
        for (const auto &[known, place] : places) {
            if (known == name) return place;
        }
        const GLint place = gl_.GetUniformLocation(program, name);
        places.emplace_back(name, place);
        return place;
    }
    std::unordered_map<GLuint, std::vector<std::pair<const char *, GLint>>> uniforms_;
    void set_texture_params(bool linear, bool clamp_s, bool clamp_t, bool mips = false, bool strict_nearest = false);
    // Texture packs (frontend/texture_pack.hpp, texture_images.hpp): opening the pack, its key for the current texture
    // and the image for it, putting a decoded image on the GPU, dumping the game's textures for pack makers, and
    // keeping pack images within their memory budget.
    void open_texture_pack();
    void look_up_pack(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info, CachedTexture &t);
    void upload_pack_image(CachedTexture &t, const std::string &name, const textures::Image &image);
    void use_pack_image(CachedTexture &t, const std::string &name);
    void release_texture(CachedTexture &t);
    void dump_texture(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info, const std::uint32_t *pixels);
    void drop_textures();
    void trim_pack_memory();
    // Debugging: MHF_GL_DUMP=<folder> writes every MHF_GL_DUMP_EVERY-th (default 60) presented frame as a PPM image,
    // starting at presented frame MHF_GL_DUMP_FROM (default 0).
    void dump_window(int w, int h);
    void draw_overlay();
    void draw_fps(int window_w, int window_h);
    void draw_over(GLuint texture, float alpha);

    SDL_Window *window_;
    SDL_GLContext context_{};
#if defined(__ANDROID__)
    void *bound_surface_{}; // the window's surface the context was last made current with
    // Whether the app is in the background, from the thread that handles events, and whether it has just come back.
    std::atomic<bool> in_background_{false}, came_back_{false};
    static bool SDLCALL watch_app(void *self, SDL_Event *event) {
        auto *const backend = static_cast<GlBackend *>(self);
        if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND) backend->in_background_ = true;
        if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
            backend->came_back_ = true;
            backend->in_background_ = false;
        }
        return true;
    }
#endif
    int scale_;
    psprecomp::GuestMemory &memory_;
    LiveSettings own_live_;
    LiveSettings *live_;
    OverlayImage *overlay_ = nullptr;
    // The blurred background of the in-game menu (made once per menu, from the picture the game was paused on).
    static constexpr GLsizei kBlurW = 320, kBlurH = 180;
    GLuint blur_program_{}, blur_texture_[2]{}, blur_fbo_[2]{};
    GLint blur_uv_off_{}, blur_uv_scale_{}, blur_tex_{}, blur_dir_{}, blur_dim_{};
    GLuint blur_source_{}; // the picture the blur was made from
    bool blur_ready_ = false;
    bool redraw_only_ = false; // show() draws the same picture again (tick with nothing new): the blur can be kept
    GLuint last_texture_{}; // the picture shown last, kept on screen while the game is paused behind an overlay
    float last_uv_[2] = {1.0f, 1.0f};
    // Widescreen (LiveSettings::wide_aspect): this flip's stretch (the window's shape over the PSP's 480:272, 1: none),
    // whether 3D was drawn on a shown screen yet this flip (2D drawn after it is narrowed, see size_hud), and the shape
    // the picture being shown is drawn at: stretched when it holds 3D, 480:272 otherwise (menus, movies, loading).
    float frame_stretch_ = 1.0f;
    bool frame_has_3d_ = false;
    bool last_flip_had_3d_ = false; // the flip before: 2D drawn before this flip's 3D (a title over a model) follows it
    // The skinned 3D of this flip on screen (hunters, Felynes, monsters), each draw's box in PSP pixels (a name tag sits
    // on a head), and the tags placed this flip: anchor, bottom, and the span of their pieces' middles.
    std::vector<std::array<float, 4>> figure_draws_;
    std::vector<std::array<float, 4>> tags_, last_tags_; // anchor, bottom, the span of the pieces' boxes; the last flip's
    std::vector<std::vector<float>> tag_pieces_, last_tag_pieces_; // each tag's pieces' left edges, by tags_' index
    std::vector<std::array<float, 4>> panels_; // this flip's big 2D draws (a window's background): text on them is no tag
    std::set<std::uint32_t> panel_layers_, last_panel_layers_; // the game's 2D layers that hold a window, this flip and the last
    std::vector<std::array<float, 3>> window_rows_, last_window_rows_; // lines of a window's text: bottom, left, right
    bool window_row(float x1, float y2, float x2) const;
    float tag_anchor(float x1, float y1, float x2, float y2);
    // In a quest the other hunters' names over their heads come in the clock's layer (see quest_tag_letter): this flip's
    // names as drawn so far and the last flip's widths, in the order they come.
    struct QuestTag {
        float x1, x2, y2, anchor;
    };
    std::vector<QuestTag> quest_tags_, last_quest_tags_;
    std::vector<std::array<float, 4>> name_plates_; // this flip's name plates on the left, whose letters are the HUD's
    float quest_tag_anchor(float x1, float x2, float y2);
    // Portable 3rd draws those names in the layer right before its HUD's: where the HUD was in the last flip.
    std::uint32_t third_hud_layer_ = 0xFFFFFFFFu, last_third_hud_layer_ = 0xFFFFFFFFu;
    std::optional<std::array<float, 2>> hud_icon_; // the middle of Portable 3rd's icon over the hunter, this flip
    float picture_aspect_ = 480.0f / 272.0f;
    void update_stretch() {
        const float aspect = live_->wide_aspect.load(std::memory_order_relaxed);
        frame_stretch_ = aspect > 480.0f / 272.0f ? aspect / (480.0f / 272.0f) : 1.0f;
    }
    std::chrono::steady_clock::time_point last_show_{};
    GLuint overlay_program_{}, overlay_texture_{};
    GLint overlay_tex_{}, overlay_alpha_{}, overlay_uv_max_{};
    std::uint64_t overlay_generation_{~0ull};
    bool overlay_visible_{};
    std::uint64_t overlay_shown_at_{}; // SDL ticks (ms) when it appeared, for the fade-in
    // The fps counter: its figure, and its picture, drawn again when the figure or the window's size changes.
    FpsCounter fps_;
    std::unique_ptr<overlay::Painter> fps_painter_;
    std::vector<std::uint32_t> fps_pixels_;
    GLuint fps_texture_{};
    int fps_drawn_{-1}, fps_w_{}, fps_h_{};
    float fps_scale_{};
    Gl gl_;
    // Batches wait here and are sent to the GPU together (submit): one upload of vertices for many of them, where one for
    // each took most of a phone's frame. What changes a texture or a target they draw with, or reads what they draw, sends
    // them first.
    struct PendingDraw {
        DrawSetup setup;
        std::uint32_t first{}, count{}; // of pending_vertices_
        bool effect{};                  // drawn without writing the depth (shadow_effect)
    };
    static constexpr std::size_t kPendingVertices = 1u << 17u; // sent by then, for a game that draws and never flips
    std::vector<PendingDraw> pending_;
    std::vector<GpuVertex> pending_vertices_;

    // The two programs of the game's draws: the one that can throw pixels away (the alpha test, the depth range) and the
    // plain one, which cannot and lets the GPU skip what is hidden. `u_` are the uniforms of the one in use.
    GLuint draw_program_{}, plain_program_{}, present_program_{}, vao_{}, vbo_{}, empty_vao_{};
    struct DrawUniforms {
        GLint target, uv_xform, tex_enable, tex_func, tex_rgba, tex_double, env, clear, fog_enable, fog_color,
            alpha_func, alpha_ref, alpha_mask, zrange_enable, zrange, tex;
    };
    DrawUniforms u_{}, program_uniforms_[2]{};
    GLint present_uv_max_{}, present_tex_{};

    // SMAA 1x anti-aliasing (third_party/smaa, smaa_shaders.hpp): lazily initialized on first use when LiveSettings::smaa
    // is enabled. Runs on the visible 480x272*scale region of the 3D scene before 2D HUD draws.
    GLuint smaa_edge_prog_{}, smaa_weight_prog_{}, smaa_blend_prog_{};
    GLint smaa_edge_metrics_{-1}, smaa_edge_color_{-1};
    GLint smaa_weight_metrics_{-1}, smaa_weight_edges_{-1}, smaa_weight_area_{-1}, smaa_weight_search_{-1};
    GLint smaa_blend_metrics_{-1}, smaa_blend_color_{-1}, smaa_blend_weights_{-1};
    GLuint smaa_area_tex_{}, smaa_search_tex_{};
    GLuint smaa_color_fbo_{}, smaa_color_tex_{};
    GLuint smaa_edges_fbo_{}, smaa_edges_tex_{};
    GLuint smaa_blend_fbo_{}, smaa_blend_tex_{};
    GLuint smaa_out_fbo_{}, smaa_out_tex_{};
    GLuint smaa_stencil_tex_{}; // the pixels with an edge: the only ones the weights are worked out for
    GLuint smaa_out_depth_{};   // the depth smaa_out_fbo_ has, once it takes turns with scratch_ (apply_smaa)
    GLsizei smaa_w_{}, smaa_h_{};
    bool smaa_ready_{}, smaa_failed_{};
    std::uint32_t smaa_scene_address_{};
    std::uint64_t smaa_scene_frame_{}, smaa_done_frame_{};

    std::map<std::uint32_t, RenderTarget> targets_; // by VRAM offset
    RenderTarget *current_{};
    std::unordered_map<std::uint64_t, CachedTexture> textures_;
    // A 4-bit or 8-bit texture drawn with several palettes has an entry in textures_ for each (Portable 3rd draws its
    // villages' people and walls so: decoded again at every change, they cost more than the rest of the drawing). Their
    // keys, by the texture's own; one whose palette changes all the time keeps only the last few.
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> palettes_;
    static constexpr std::size_t kPalettesKept = 16;
    void keep_palette(std::uint64_t texture, std::uint64_t key);
    std::unique_ptr<textures::Pack> pack_;     // the texture pack, when one was given and could be opened
    std::unique_ptr<textures::Pack> builtin_;  // the textures MHForever ships (LiveSettings::builtin_textures_folder)
    // HD text (font_glyphs.hpp): the pages the game draws its text from, drawn again at kScale times their size from
    // the glyphs sceLibFont put in them; the glyph sheets found so far by block (nullptr: none), and the buffers.
    // Each page has a texture of its own, kept and updated where the game's page changed (a menu or a dialog adds
    // letters every frame or so; drawing and uploading the whole page each time cost a third of a frame).
    struct HdTextPage {
        // A texture the page had before, for the next change once no picture shows it: when that was, and the part of the page
        // that has changed since (in the game's texels).
        struct Spare {
            GLuint texture{};
            std::uint64_t used{};
            int x0{}, y0{}, x1{}, y1{};
        };
        GLuint texture{};
        int width{}, height{};
        std::vector<std::uint32_t> source; // the game's page as last drawn (width x height)
        std::vector<std::uint32_t> pixels; // the HD page (kScale times each way)
        std::uint64_t last_use{}; // the flip it was last looked at in; its texture may have been drawn since (hd_text_used)
        std::uint64_t sheets_generation{};
        std::vector<Spare> spares;
    };
    using HdTextKey = std::pair<std::uint32_t, std::array<std::uint32_t, 16>>;
    static constexpr std::size_t kHdPalettesKept = 4, kHdPagesKept = 12;
    HdTextPage &hd_text_page(const HdTextKey &key);
    [[nodiscard]] std::uint64_t hd_text_used(const HdTextPage &page) const;
    void forget_hd_text(GLuint texture);
    void trim_hd_text();
    GLuint draw_hd_text(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info);
    // Glyph sheets (font_glyphs.hpp): decoded away from the drawing thread when a glyph of their block is first
    // wanted (the font draws it meanwhile), kept as one byte a texel, a few at a time; the glyphs taken from them are
    // kept on their own, cut to their boxes at the HD page's scale.
    struct GlyphSheet {
        bool missing{};
        std::future<std::shared_ptr<const std::vector<std::uint8_t>>> pending;
        std::shared_ptr<const std::vector<std::uint8_t>> coverage; // width x width, or null when not decoded now
        int width{};
        std::uint64_t last_use{};
    };
    struct SheetGlyph {
        int width{}, height{};
        std::vector<std::uint8_t> values;
    };
    std::shared_ptr<const SheetGlyph> sheet_glyph(const font_glyphs::Glyph &g);
    void poll_glyph_sheets();
    std::map<std::uint32_t, GlyphSheet> glyph_sheets_;
    std::unordered_map<std::uint32_t, std::shared_ptr<const SheetGlyph>> sheet_glyphs_;
    std::uint64_t sheets_generation_ = 0; // a sheet arrived: the HD pages are drawn again with it
    std::map<HdTextKey, HdTextPage> hd_pages_; // by the page's guest address and its palette: text of two colours is two pages
    std::vector<std::uint8_t> hd_text_cover_;
    std::unique_ptr<textures::Loader> loader_; // decodes its images
    bool pack_on_ = false;                     // drawing it (the player can turn it off in the menu)
    bool pack_mips_ = false;                   // its images get mip levels made here (the player's Mipmaps choice)
    std::size_t pack_bytes_ = 0, pack_budget_ = std::size_t(1024) << 20; // pack images on the GPU, and their limit
    // Pack images on the GPU, one texture (with its mip levels) per image, shared by every cached texture drawn with it:
    // the game putting another texture at an address and back, or two keys naming one image, do not upload it again
    // (ibonplix's idea in pull request #39).
    struct PackImage {
        GLuint texture{};
        std::size_t bytes{};
        std::uint64_t last_use{};
    };
    std::unordered_map<std::string, PackImage> pack_images_;
    std::uint64_t pack_reused_ = 0;
    std::uint16_t *seen_v_ = nullptr;          // the lowest through-mode row drawn of the bound texture (packs)
    // Pack images put on the GPU this flip: a scene arriving with dozens of them spreads them over a few flips instead
    // of holding one up (each is an upload and its mip levels).
    // The time a flip may give to them: what is left waits for the next one.
    static constexpr std::chrono::milliseconds kPackUploadTime{12};
    static constexpr GLenum kAstc4x4 = 0x93B0; // GL_COMPRESSED_RGBA_ASTC_4x4_KHR
    bool astc_ = false;                        // the graphics card reads ASTC, and the pack's images are kept in it
    // Mip levels are made only of images kept in RGBA.
    [[nodiscard]] bool pack_astc(const std::string &name) const { return astc_ && !pack_mips_ && !name.starts_with(kBuiltinImage); }
    std::chrono::steady_clock::duration pack_upload_time_{};
    // The images the game is about to need, asked for while it loads (texture_use.hpp).
    std::unique_ptr<host::TextureUse> texture_use_;
    std::vector<std::pair<std::string, std::vector<std::filesystem::path>>> expected_images_;
    void expect_images();
    void make_pack_image(const std::string &name, const textures::Image &image);
    bool pack_log_ = false;                    // MHF_TEXTURE_LOG=1: each texture's key and what the pack does with it
    std::uint64_t pack_logged_at_ = 0, pack_replaced_ = 0, pack_missed_ = 0;
    std::filesystem::path dump_folder_;        // MHF_TEXTURE_DUMP=<folder>: the game's textures as a pack to edit
    std::unique_ptr<textures::Pack> dump_keys_;
    std::set<std::string> dumped_;
    // Textures replaced by new content while a recorded batch (frame interpolation) may still draw with them; they
    // are deleted a few flips later.
    std::uint64_t submits_{}, uploads_{}; // for the log
    std::vector<GLuint> texture_names_; // made and not used yet (new_texture)
    std::vector<std::pair<std::uint64_t, GLuint>> retired_textures_;
    GLuint copy_texture_{}, copy_fbo_{};               // for sampling the target being drawn
    std::uint32_t copy_width_{}, copy_height_{};
    GLuint upload_texture_{};                          // CPU pixels on their way to a target or the screen
    GLuint display_texture_{};
    // The shown picture on its way back to guest VRAM (copy_shown_to_vram): a 480x272 target and a pixel buffer read one
    // flip later.
    GLuint readback_texture_{}, readback_fbo_{}, readback_pbo_{};
    struct PendingReadback {
        bool active{};
        GLsync fence{};
        std::uint32_t address{}, stride{}, format{}, width{}, height{};
        std::uint64_t asked{}; // the flip it was copied at
    } pending_readback_;
    std::vector<std::uint32_t> pixels_;

    DrawKey state_key_{};
    DrawSetup setup_{}; // of the batch being collected

    // Frame interpolation (enhancement, off by default). The game flips at 30 fps and the output runs at
    // `factor_` times that: every flip is followed by factor_ - 1 pictures between it and the next one, each made by
    // drawing the flip's batches again through a camera between the two flips (3D), with things that moved on their
    // own placed between their two positions. Pictures are shown at even intervals on a timer the GE worker honours
    // only while it has no display list to run, and `picture_rate_` lowers `factor_` where they would still slow the game
    // down; a flip is shown (factor_ - 1)/factor_ of a frame late.
    int factor_ = 1;
    bool interpolate_ = false;
    PictureRate picture_rate_; // holds the rate the player chose
    int next_factor_ = 0;      // what it says from the next flip on; 0: no change
    std::vector<TapeEntry> tape_;           // batches since the last flip
    std::vector<TapeEntry> spare_entries_;  // done with: their memory is for the next ones
    TapeEntry spare_entry() {
        if (spare_entries_.empty()) return {};
        TapeEntry entry = std::move(spare_entries_.back());
        spare_entries_.pop_back();
        return entry;
    }
    void recycle(std::vector<TapeEntry> &entries) {
        for (TapeEntry &e : entries) {
            if (spare_entries_.size() >= 2048) break;
            if (e.vertices.capacity() == 0 && e.raw.capacity() == 0) continue; // moved from
            e.vertices.clear();
            e.origins.clear();
            e.raw.clear();
            e.runs.clear();
            spare_entries_.push_back(std::move(e));
        }
        entries.clear();
    }
    std::vector<TapeEntry> previous_;       // the last flip's batches that drew to the picture it showed
    std::vector<Camera> cameras_;           // cameras used since the last flip (Origin::camera indexes them)
    std::vector<Camera> previous_cameras_;  // the last flip's
    std::uint16_t camera_{kNoCamera};       // the last one found
    std::uint64_t camera_generation_{};     // Ge::camera_generation() when it was found
    KeyCounts draw_uses_; // drawing commands per vertex address since the flip
    // The second design of frame interpolation (frame_matching.hpp): the draws of the flip being drawn and of the one
    // before, and how they match (MHF_INTERP_V2_LOG=1 reports it).
    float world_scale_ = 1.0f; // LiveSettings::world_scale: the draws and points kept for interpolation are in centimetres
    std::vector<interpolation::DrawSummary> recording_, summaries_before_;
    interpolation::Matcher matcher_;
    interpolation::CutThresholds cut_thresholds_ = [] {
        interpolation::CutThresholds t;
        t.diagnose = std::getenv("MHF_INTERP_V2_LOG") != nullptr; // the log tells whether the camera follows the crowd
        return t;
    }();
    void match_v2(std::uint32_t shown);
    // Interpolation v2 (the default; MHF_INTERP_V1=1 goes back to placing the recorded points again for every batch):
    // the batch's triangles before clipping, the viewports of the draws,
    // and for the flip being shown: the previous flip's draws, how they match, the camera's motion, and per draw of
    // this flip its partner in the previous one (-1 none).
    const bool v2_enabled_ = std::getenv("MHF_INTERP_V1") == nullptr;
    std::vector<RawTriangle> raw_batch_;
    std::vector<RawVertex> corner_raw_; // triangles(): the command's vertices, ready to copy
    std::vector<GpuVertex> corner_gpu_;
    std::vector<std::uint8_t> corner_known_; // 1: used, 2: and by a triangle that is drawn
    std::vector<RawRun> raw_runs_;
    bool raw_complete_ = true;
    std::uint32_t draw_triangles_ = 0; // of the draw going on
    std::uint64_t draw_serial_ = 0, prepared_serial_ = ~0ull;
    // Where each recorded vertex came from (Origin) is for the first design's placing again: with v2, only the 2D
    // batches and the 3D ones v2 cannot make again need it.
    bool needs_origins() const { return interpolate_ && (!v2_enabled_ || through_ || !raw_complete_); }
    void raw_incomplete() {
        if (!raw_complete_) return;
        raw_complete_ = false;
        if (interpolate_ && v2_enabled_) batch_origins_.resize(batch_.size()); // drawn where they were recorded
    }
    std::vector<std::array<float, 8>> recording_viewports_, viewports_now_;
    std::vector<interpolation::DrawSummary> v2_older_;
    std::vector<std::int32_t> v2_older_of_;
    interpolation::RigidMotion v2_camera_;
    bool v2_ready_ = false; // the flip being shown matched the one before, without a cut
    // What of each draw's transform does not depend on the moment, worked out once a flip (prepare_v2): a point in
    // the world goes back to the model (back), then to eye space at the moment (blended from older_eye to own, kept
    // at own, or following the camera), then through the projection. Fixed draws keep the transform they were drawn
    // with.
    struct V2Draw {
        enum Kind : std::uint8_t { kFixed, kStill, kBlend, kFollow } kind = kFixed;
        interpolation::Matrix fixed, older_eye, own, back, projection_old, projection_new;
        // An animated (skinned) draw whose partner drew as many triangles: each point is blended between where it was
        // in the model then (back_old) and now, its triangles found again by their order in the draw.
        bool deform = false;
        std::size_t old_first = 0, new_first = 0;
        interpolation::Matrix back_old;
        // A pair whose eye transform moved rigidly (scenery that stood still while the camera moved, or a piece that
        // moved as one): it follows its own motion's arc, so a wrong camera vote cannot pull it off its path.
        bool rigid = false;
        interpolation::RigidMotion motion;
    };
    // A share of a batch's triangles, placed by one thread into its own vertices.
    struct V2Chunk {
        std::size_t batch, from, to;
    };
    bool v2_prepared_ = false;
    std::vector<V2Draw> v2_draws_;
    std::vector<std::uint32_t> v2_needed_; // the draws the shown picture's 3D batches come from
    // Each needed draw's motion in eye space (newer times older's inverse), as a key, and how many objects moved alike:
    // scenery that stood still all moved as the camera did, a monster or a hunter moved its own way.
    std::vector<std::uint64_t> v2_motion_key_;
    std::vector<std::uint64_t> v2_object_;
    KeyCounts v2_key_draws_[2]; // how many eligible skinned draws of each key: this flip's, the one before's
    KeyCounts v2_objects_, v2_motion_count_;
    std::vector<V2Chunk> v2_chunks_;
    std::vector<std::size_t> v2_first_chunk_; // per batch
    std::vector<std::vector<GpuVertex>> v2_chunk_out_;
    std::vector<std::size_t> v2_chunk_at_; // where each share's vertices go in the picture's
    Crew crew_;
    std::vector<interpolation::Matrix> v2_transforms_; // per draw: world point to clip space at the picture's moment
    void prepare_v2(const std::vector<TapeEntry> &now, const std::vector<TapeEntry> &before);
    // The triangles of the previous flip in drawing order, and per draw of either flip where its triangles start and
    // how many there are; per batch of this flip, the order of its first triangle.
    std::vector<const RawTriangle *> v2_old_tris_;
    std::vector<const RawTriangle *> v2_new_tris_; // the shown flip's 3D triangles in the same order as v2_new_first_ counts
    std::vector<std::size_t> v2_old_first_, v2_old_count_, v2_new_first_, v2_new_count_, v2_batch_ordinal_;
    std::vector<interpolation::Matrix> v2_view_t_; // per deforming draw: eye space to clip space at the moment
    float v2_t_ = 1.0f;
    void prepare_v2_draw(std::uint32_t n);
    [[nodiscard]] bool same_points(const V2Draw &d, std::size_t count) const;
    void turn_about(V2Draw &out, const interpolation::DrawSummary &now, const interpolation::DrawSummary &then,
                    std::size_t count) const;
    void place_v2(std::size_t batch, const TapeEntry &entry, std::size_t from, std::size_t to, std::vector<GpuVertex> &out) const;
    std::uint32_t draw_use_{};              // of the current drawing command: tells repeated draws of a model apart
    struct PointSlot {
        std::uint64_t key{};
        const float *position{};
    };
    std::vector<PointSlot> point_table_; // scratch: the previous flip's points by key (open addressing, reused)
    std::set<std::uint32_t> touched_;       // render targets written by something other than batches (copies)
    bool previous_valid_ = false;
    Slot slots_[3]; // in turn: the window thread may still be showing the last one while the next is made
    int fill_slot_ = 0, last_slot_ = 2;
    RenderTarget scratch_;                  // where in-between pictures are drawn
    // The flip being shown: what later pictures are made from.
    struct {
        const std::vector<TapeEntry> *now{}; // this flip's batches: previous_ once the flip has been recorded
        std::vector<TapeEntry> before;
        std::vector<Camera> cameras;        // of `now`
        std::vector<Camera> cameras_before; // the camera of `before` each one continues (or the same one)
        std::vector<int> partner;           // per batch of `now`: the 2D batch of `before` it continues, or -1
        std::vector<std::uint32_t> sampled; // the render targets its batches read as textures (reflections, effects)
        std::uint32_t address{}, width{}, height{}, stride{}, format{};
        int before_slot{};
        GLuint final_texture{};
        ShadowPass shadow; // the shadows of this flip's picture, for the in-between ones
        float uv_max[2]{1, 1};
        float aspect = 480.0f / 272.0f; // the shape its pictures are shown at (widescreen)
    } flip_;
    // The flip being shown, in time: in-between pictures go out as often as the drawing thread can, at most one per
    // step (the chosen rate), each one placed where things are at the moment it is drawn; there is no fixed slot a
    // late picture could miss, so the output rate is free between the game's 30 and the chosen one.
    struct {
        bool active{};
        std::chrono::steady_clock::time_point start{}, next_due{};
        std::chrono::steady_clock::duration interval{}, step{};
    } pacing_;
    // In-between pictures also go out in the middle of a display list, or a long one would hide the moments of several:
    // as many per flip as leave the drawing thread some time with nothing to do (pace_mid_list).
    int mid_list_{}, mid_list_most_{};      // this flip's so far, and at most
    int mid_list_hold_{}, mid_list_penalty_{30}; // flips to wait before trying one more; what that is after the next late flip
    int mid_list_calm_{};                   // flips since it was last lowered
    int mid_list_late_{};                   // how many flips came late lately
    std::chrono::steady_clock::duration spare_usual_{}; // spare_, averaged over the last flips
    std::chrono::steady_clock::duration spare_{};         // since the last flip
    std::chrono::steady_clock::duration mid_list_time_{}; // Backend::tick_time
    std::chrono::steady_clock::time_point mid_list_flip_{};
    void tick_mid_list();
    void pace_mid_list();
    GpuClock gpu_clock_;
    std::uint64_t log_shown_{};                       // shown_ at the last log line
    std::chrono::steady_clock::time_point log_time_{}; // and when
    // The shown flip's in-between pictures and the thread that works them out. While it is on it, what they are made from
    // (flip_, previous_, the v2_ members and the summaries) does not change: stop_placing() comes first.
    // The window thread: a second one of these with a thread and an OpenGL context of its own, which draws the shown flip's in-between
    // pictures and puts every picture on the window (each at its moment, whatever the game's lists are doing), so that none of it
    // takes time from the game's drawing. This one only draws what the game asks for and hands each flip over. Without it (Android;
    // no second context; fewer than four processors), or for a flip it cannot take, everything is done here as time allows.
    struct Ask {
        // A flip, from what this context keeps still until end_handed_flip().
        const std::vector<TapeEntry> *now{};
        std::uint32_t address{}, width{}, height{}, stride{}, format{};
        GLuint before_texture{}, final_texture{};
        std::chrono::steady_clock::time_point start{};
        std::chrono::steady_clock::duration interval{}, step{};
        // Or one picture as it is.
        bool single{}, interpolated{}, redraw_only{};
        GLuint texture{};
        float uv_max[2]{1, 1}, aspect{};
        int scale{};
        GLsync drawn{};    // its picture has been drawn
        GLsync textures{}; // what the pictures in between read has: its textures, which came before the draws of the flip itself
        FramePacingTotals totals; // the owner's
    };
    GlBackend *owner_{}; // of the window thread's: the one it works for
    std::unique_ptr<GlBackend> window_backend_;
    std::thread window_thread_;
    bool window_failed_{}, handed_{}, handed_last_{}; // handed_: the shown flip is the window thread's
    int handed_flips_{};
    double late_us_{}; // between a flip and its first picture, for the log
    std::chrono::steady_clock::time_point window_until_{}; // when its last picture is due
    std::chrono::steady_clock::time_point window_start_{}; // when the pictures of the last flip handed over began (hand_flip)
    bool start_window();
    void stop_window();
    void hand_flip();
    void hand_picture(GLuint texture, bool interpolated);
    void end_handed_flip();
    void wait_for_window();
    GLsync textures_ready_{}; // after the last textures made, before the draws that followed
    bool textures_changed_{};
    int slot_shown_ = -1; // the window thread's: the last in-between picture of the flip
    void window_costs();
    void settle_window();
    [[nodiscard]] FramePacingTotals all_totals() const;
    // The window thread's own, under ask_mutex_ (the owner reads and writes them through window_backend_).
    std::mutex ask_mutex_;
    std::condition_variable ask_wake_, ask_done_;
    Ask next_, ask_;                 // the one asked for, and the one under way
    bool asked_{}, ending_{}, ask_quit_{};
    bool using_{};                   // it may still read what the ask is made of
    bool context_ok_{}, context_tried_{};
    GLsync picture_fence_{};         // after the last picture that read the owner's textures
    GLuint before_fbo_{};
    std::unique_ptr<DxWindow> dx_window_; // its way to the window, where there is one
    bool dx_tried_{};
    GLuint window_fbo_{}; // what stands for the window while a picture is drawn on it (0: the window)
    void window_main();
    void picture_drawn();
    void take_ask();
    bool gpu_full();
    std::deque<GLsync> in_flight_; // the pictures sent, until the GPU has drawn them
    void drop_scratch();
    bool showing_{}; // the thread is at work, without the lock
    void wait_for(GLsync &fence);
    std::array<Placed, 5> placed_;
    std::thread placing_thread_;
    std::mutex placing_mutex_;
    std::condition_variable placing_wake_, placing_ready_;
    std::size_t placing_count_{}, placing_wanted_{}; // how many pictures this flip has; the last one asked for
    bool placing_on_{}, placing_busy_{}, placing_quit_{}, placing_alone_{};
    std::atomic<bool> placing_cancelled_{};
    // What an in-between picture costs the drawing thread (MHF_INTERP_LOG=1): calculating the vertices, uploading them,
    // setting the state of each batch, and the draw calls.
    struct PictureCost {
        std::uint64_t pictures{}, batches{}, vertices{}, shows{};
        double calc_us{}, upload_us{}, state_us{}, draw_us{};
        double show_us{}, swap_us{}; // putting a picture on the window, and the buffer swap inside it (waits for the GPU)
    } cost_, cost_seen_; // cost_seen_: the window thread's, for the owner to read
    std::uint64_t shown_seen_{};
    bool cost_told_{}; // and it has: from none again
    // Whether each draw is taken as an effect (1; 2: worked out) for the in-between pictures of flip between_flip_: they draw the same
    // batches, so it holds for all of them.
    std::vector<std::uint8_t> between_checks_;
    bool between_effect(std::size_t i, const std::vector<TapeEntry> &now, const Placed &placed) {
        std::uint8_t &checked = between_checks_[i];
        if ((checked & 2u) == 0u) {
            checked = 2u;
            if (shadow_effect(now[i].setup, placed.vertices.data() + placed.ranges[i].first, placed.ranges[i].count)) checked |= 1u;
        }
        return (checked & 1u) != 0u;
    }
    std::uint64_t between_flip_ = 0, between_checks_flip_ = ~std::uint64_t{0};
    std::chrono::steady_clock::time_point last_flip_{};
    std::uint64_t shown_{1};                // pictures put on screen
    FramePacingTotals pacing_totals_;
    bool have_state_{};
    bool through_{};
    float tex_width_{1}, tex_height_{1};
    bool tex_mips_ = false;          // the texture texture_for() gave is a pack image (texture_mips)
    float anisotropy_ = 1.0f;        // the most anisotropic filtering the GPU offers, up to 16 (1: none, it lacks it)
    std::uint8_t tex_filter_ = 0;    // and its pack [filtering]
    bool tex_hd_text_ = false;       // and whether it is an HD text texture (kHdTextImage or kBuiltinImage)
    float tex_holes_{-1.0f};         // the share of transparent texels of the texture texture_for() gave
    float shadow_texture_holes_{-1.0f}; // the same for the draw being captured
    std::uint64_t tex_hash_{}, shadow_texture_hash_{}; // the game's texture, as the content hash the cache keys it by
    int tex_zone_{-1}, shadow_texture_zone_{-1}; // the zone of the texture texture_for() gave; of the draw being captured
    std::unordered_map<std::uint32_t, int> shadow_zone_by_texture_; // LiveSettings::shadow_zone_textures
    std::unique_ptr<textures::Pack> shadow_zone_keys_;
    std::vector<std::string> shadow_zone_names_;
    int shadow_zone_{-1}, shadow_zone_next_{-1}, shadow_zone_votes_{}; // the zone the game is in, and the one that may follow it
    std::chrono::steady_clock::time_point shadow_last_scene_{}; // when the last 3D scene was mapped
    int shadow_floor_zone_{-1};        // the zone shadow_floor_ was taken in
    float shadow_floor_{};             // the height of the ground in it, from the world's origin: the hunter's feet on arrival
    std::vector<std::uint32_t> shadow_zone_triangles_; // how many textures of each zone are on the screen
    std::vector<int> shadow_zone_totals_;              // and how many it has
    std::vector<std::pair<int, std::uint64_t>> shadow_zone_seen_;
    std::vector<GpuVertex> batch_;
    std::vector<Origin> batch_origins_; // frame interpolation: one per vertex of batch_
    // Projected shadows (LiveSettings says what the player can change). Two maps: the picture being drawn must not overwrite the one the in-between pictures of the last flip use.
    bool shadow_draw_ok_{}, shadow_tried_{}, shadow_ready_{}, shadow_first_triangle_{}, shadow_light_ok_{};
    std::uint32_t shadow_group_{}, shadow_scene_address_{};
    std::uint64_t shadow_capture_frame_{}, shadow_scene_frame_{}, shadow_done_frame_{}, shadow_generation_{};
    std::vector<ShadowGroup> shadow_groups_;
    std::vector<ShadowDraw> shadow_draws_;
    std::vector<float> shadow_vertices_; // eye x, y, z and u, v
    std::vector<ShadowRange> shadow_ranges_;
    std::unordered_set<std::uint64_t> shadow_list_air_, shadow_list_solid_, shadow_list_cave_, shadow_list_haze_; // LiveSettings::shadow_*_textures
    bool shadow_sliders_in_cave_{};    // the size limits were last set for a cave
    std::vector<float> shadow_depths_;          // the depth (0..1) each captured vertex was drawn with; < 0: not known
    float shadow_scene_view_[12]{};             // projection, viewport depth and viewport of the last draw of the scene itself
    float shadow_draw_vz_[2]{};                 // the viewport depth of the draw being captured
    std::uint32_t shadow_draw_vertices_{};      // and where its vertices are
    std::uint32_t shadow_light_colours_[4]{};
    bool shadow_night_{};                       // the zones' suns are for the day: at night the game's own light stays
    int shadow_night_pictures_{};
    bool shadow_night_settled_{};
    std::uint32_t shadow_skipped_{};            // draws of the picture left out for not writing the depth
    // Scenery that is not looked at again: picking its triangles up is the dearest part of the shadows, and between two rounds of
    // the side shade nothing needs them once its shadows are kept. By its vertices, texture and place among the objects.
    struct KnownPiece {
        float low[3]{}, high[3]{};
        std::uint32_t triangles{};
    };
    std::unordered_map<std::uint64_t, KnownPiece> shadow_known_;
    // Zone 6 of the fortress: the textures taken for air there, drawn without depth (their clear parts hid the shade behind them).
    std::unordered_set<std::uint64_t> shadow_air_textures_;
    int shadow_air_zone_{-1}; // the zone they were gathered in: they stay for it, the kept scenery leaving pieces out
    bool shadow_leave_known_{};
    std::uint32_t shadow_left_known_{};
    int shadow_known_zone_{-2};
    float shadow_fog_[2]{};                 // the game's fog end and scale, from the scene's last draw with fog
    std::uint64_t shadow_fog_frame_{~0ull}; // the picture it was taken in
    std::vector<std::uint32_t> shadow_sources_; // for each captured vertex, its point (shared points, for smooth normals)
    std::vector<float> shadow_normals_, shadow_facing_; // eye x, y, z and how much sun the surface faces
    std::unordered_map<std::uint64_t, std::uint32_t> shadow_points_;
    std::vector<std::int8_t> shadow_draw_sides_; // by draw: 1 or -1, the side its corners' order makes the outside; 0: none
    std::unordered_map<std::uint64_t, std::int8_t> shadow_piece_sides_; // an upright piece's, kept by its known key for the zone
    int shadow_piece_sides_zone_ = -2;
    std::uint64_t shadow_piece_sides_since_ = 0; // the flip the zone came at: nothing is kept for a moment after it
    bool shadow_sides_built_settling_ = false;    // the side shade in use was worked out within that moment
    static constexpr std::uint64_t kShadowSidesSettle = 20; // flips, two thirds of a second
    GLuint shadow_facing_program_{}, shadow_facing_vao_[2]{}, shadow_facing_vbo_[2]{};
    // Where the shadows' time goes, written to the log. On the graphics card, in order: map, hunter's map, factor, facing, applying.
    GLsizei shadow_facing_count_[2]{}; // by buffer: a picture keeps its own triangles while the next ones are made
    int shadow_facing_held_{}, shadow_facing_age_{};  // the buffer in use, and for how many flips it has been reused
    // How many flips the side shade is reused for at most. Worked out again it costs a few ms, and each time an in-between picture
    // came late (a small jolt, several a second at 3). Each piece keeps its side wherever the camera is, so it may last longer.
    static constexpr int kShadowFacingFlips = 90;
    bool shadow_facing_reusable_{};
    int shadow_facing_zone_ = -2; // the zone it was worked out in
    interpolation::Matrix shadow_facing_eye_{};       // the eye space it was worked out in, seen from the scenery's model
    float shadow_facing_dir_[3]{};
    GLsizei shadow_clear_count_[2]{};  // and after them, the listed pieces of the air: no shadow falls on those
    float shadow_light_[3]{}, shadow_proj_[6]{}, shadow_vz_[2]{}, shadow_vp_[4]{};
    float shadow_reach_{16000.0f}, shadow_bias_{12.0f}, shadow_drop_{8000.0f}, shadow_soft_{1.0f}, shadow_min_elevation_{35.0f};
    GLsizei shadow_size_{4096}, shadow_w_{}, shadow_h_{};
    int shadow_quality_used_{2};
    GLuint shadow_map_program_{}, shadow_factor_program_{}, shadow_apply_program_{}, shadow_vao_{},
        shadow_vbo_{}, shadow_fbo_[2]{}, shadow_depth_[2]{}, shadow_color_[2]{}, shadow_factor_fbo_{}, shadow_factor_tex_{};
    // How much see-through effects cover each pixel of the scene this frame (see shadow_mask_effect), and the frame it was
    // drawn for. The in-between pictures of frame interpolation use their flip's: one of their own, made of particles moved to a
    // moment of their own (the ash of the volcano's zone 6), came out different from picture to picture, and the shadows
    // came and went.
    GLuint shadow_mask_fbo_{}, shadow_mask_tex_{}, shadow_mask_depth_{};
    GLsizei shadow_mask_w_{}, shadow_mask_h_{};
    std::uint64_t shadow_mask_frame_{};
    bool shadow_mask_wanted(const DrawSetup &setup, const GpuVertex *vertices, std::size_t count, bool effect);
    // How much of the scene's solid ground and models (triangles that keep their depth) is drawn so far in this picture, and in
    // all of the last one: the mask takes no effect drawn before most of it. The backdrop (sky, far mountains, the night's
    // haze) is drawn first, often close to the camera, and would lighten the shade of whatever stands in front of it later.
    std::size_t shadow_solid_now_{}, shadow_solid_last_{};
    bool shadow_solid_before_{true};
    std::uint64_t shadow_solid_frame_{};
    static bool keeps_depth(const DrawSetup &setup, bool effect) {
        return !effect && !setup.through && (key_reg(setup.key, kZWriteDisable) & 1u) == 0 && (key_reg(setup.key, kZTestEnable) & 1u) != 0;
    }
    DrawKey shadow_mask_key_{}; // the state of the batch shadow_mask_wanted last took
    void shadow_mask_effect(RenderTarget &rt, GLint first, GLsizei count);
    int shadow_cur_{};
    ShadowPass shadow_pass_;
    std::vector<std::size_t> shadow_between_order_; // scratch: the player's pieces of an in-between picture
    std::vector<KeptRange> shadow_calls_; // scratch of draw_shadow_map
    ShadowKept shadow_kept_[3];        // by generation: the flip shown, the one before it, and the one being drawn
    std::vector<float> shadow_between_;  // an in-between picture's player pieces (their vertices, moved to this moment)
    std::vector<KeptRange> shadow_between_ranges_; // offsets into shadow_between_
    // Each kept piece's partner in the flip before (an index into its ranges, or -1), for the flip of generation shadow_pairs_generation_.
    std::vector<std::int32_t> shadow_pairs_;
    std::uint64_t shadow_pairs_generation_{~0ull};
    std::unordered_multimap<std::uint64_t, std::uint32_t> shadow_pair_index_; // the flip before's pieces by model
    std::vector<std::array<float, 3>> shadow_pair_centres_;                   // and where each is, in the newer eye space
    std::vector<std::uint8_t> shadow_pair_state_;                             // 0 not worked out, 1 free, 2 taken
    // The scenery seen so far in this zone, in the frame of one of its pieces (the game only draws what the camera sees, and
    // keeps the camera in every matrix), and its map, drawn again only when it has to be.
    std::vector<float> shadow_seen_vertices_;              // x, y, z and u, v in that frame
    std::vector<KeptRange> shadow_seen_ranges_;
    std::unordered_set<std::uint64_t> shadow_seen_keys_;
    std::unordered_set<std::uint32_t> shadow_seen_anchor_; // the vertices of the pieces that give the frame
    std::vector<float> shadow_seen_eye_vertices_; // the same vertices in the current eye space, for rebuilding the map
    GLuint shadow_seen_fbo_{}, shadow_seen_depth_{}, shadow_seen_color_{};
    bool shadow_seen_built_{}, shadow_seen_grew_{};
    int shadow_seen_age_{}, shadow_seen_doubts_{};
    float shadow_seen_center_[3]{}, shadow_seen_right_[3]{}, shadow_seen_up_[3]{}, shadow_seen_dir_[3]{};
    std::vector<std::uint32_t> v2_scene_votes_; // the draws that say how the ground moved in an in-between picture
    // The player moves fastest and is seen closest: a small map of its own, drawn again for every in-between picture.
    static constexpr GLsizei kShadowPlayerSize = 1024;
    GLuint shadow_player_fbo_{}, shadow_player_depth_{}, shadow_player_color_{};
    std::vector<std::uint32_t> shadow_player_groups_;
    std::uint64_t frame_{1};

    // HUD size (LiveSettings::hud_size). Each 2D draw of a shown screen is placed as it comes, from this flip's draws
    // only (see size_hud): the game draws its 2D in layers, and the quest HUD has two of its own, so nothing carries
    // over from one flip to the next and nothing jumps when a menu opens. MHF_HUD_LOG=1 describes the 2D draws of
    // every 300th flip (MHF_HUD_LOG_EVERY=<n>: of every n-th).
    struct HudBox {
        float x1, y1, x2, y2;
    };
    enum class HudRight { unknown, map, items, menu };
    std::uint32_t hud_layer_ = kNoLayer;        // this flip's layer with the clock, the bars and the name plates
    std::uint32_t hud_seen_layer_ = kNoLayer;   // the layer of the last 2D draw placed
    HudRight hud_right_ = HudRight::unknown;    // where the layer after it is: in the minimap, in the item panel, or a menu
    HudBox hud_items_{1e9f, 1e9f, -1e9f, -1e9f}; // this flip's item panel so far
    static constexpr std::uint32_t kNoLayer = 0xFFFFFFFFu;
    std::vector<HudBox> hud_flip_boxes_;                     // MHF_HUD_LOG: this flip's 2D draws and where they went
    std::vector<const char *> hud_flip_kinds_;
    bool hud_corner_seen_ = false;
    std::uint64_t hud_missed_logged_ = 0;
    std::array<std::uint32_t, 4> shown_targets_{~0u, ~0u, ~0u, ~0u}; // the screens presented lately
    std::size_t shown_next_ = 0;
    bool hud_log_ = false, hud_log_flip_ = false;
    std::uint64_t hud_log_every_ = 300;
    std::uint32_t draw_layer_ = 0, batch_layer_ = 0; // the layer of the draw under way, and of the batch's draws
    std::size_t hud_drawn_ = 0, hud_3d_after_ = 0; // in the logged flip: 2D draws sized, 3D draws on a screen after them

    // The sharpness gauge on the game's blade (sharpness_blade.hpp, LiveSettings::sharpness_left). The size of each
    // texture as it went to the GPU (the game's own and the packs' images), the blade's columns as last measured in its
    // texture, and the pieces to draw over the blade once its batch is sent (with their own state: see sharpness_overlay).
    void sharpness_overlay(const HudBox &box);
    std::unordered_map<GLuint, std::array<int, 2>> texture_sizes_;
    struct BladeTexels {
        GLuint texture{};
        std::array<int, 4> rect{}; // the sprite's texels: x, y, width, height
        std::optional<std::array<float, 2>> columns; // the blade's, as fractions of the texture's width (blade_columns)
    };
    std::optional<BladeTexels> blade_texels_;
    std::vector<GpuVertex> sharpness_vertices_;
    DrawSetup sharpness_setup_;
    bool sharpness_pass_ = false; // drawing those pieces: they are placed already
};

bool GlBackend::init() {
    {
        if (const char *on = std::getenv("MHF_SHADOW"); on != nullptr && on[0] != '0') live_->shadow = true;
        shadow_list_air_.insert(live_->shadow_air_textures.begin(), live_->shadow_air_textures.end());
        shadow_list_solid_.insert(live_->shadow_solid_textures.begin(), live_->shadow_solid_textures.end());
        shadow_list_cave_.insert(live_->shadow_cave_textures.begin(), live_->shadow_cave_textures.end());
        shadow_list_haze_.insert(live_->shadow_haze_textures.begin(), live_->shadow_haze_textures.end());
        shadow_zone_names_ = live_->shadow_zone_names;
        shadow_zone_totals_.assign(shadow_zone_names_.size(), 0);
        for (const auto &[hash, zone] : live_->shadow_zone_textures) {
            shadow_zone_by_texture_.emplace(hash, zone);
            ++shadow_zone_totals_[static_cast<std::size_t>(zone)];
        }
    }
    context_ = SDL_GL_CreateContext(window_);
    if (context_ == nullptr) {
        std::fprintf(stderr, "[gl] cannot create an OpenGL 3.3 context: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window_, context_);
#if defined(__ANDROID__)
    bound_surface_ = SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_ANDROID_SURFACE_POINTER, nullptr);
    SDL_AddEventWatch(&GlBackend::watch_app, this);
#endif
    return init_context();
}

// What a context needs: its functions, programs and buffers.
bool GlBackend::init_context() {
    SDL_GL_SetSwapInterval(0); // pacing comes from the emulated vblank
    if (!gl_.load()) return false;
    if (owner_ == nullptr) std::fprintf(stderr, "[gl] %s, %s, internal resolution %dx%d\n",
                 reinterpret_cast<const char *>(gl_.GetString(GL_RENDERER)),
                 reinterpret_cast<const char *>(gl_.GetString(GL_VERSION)), 480 * scale_, 272 * scale_);
    // Anisotropic filtering (core in OpenGL 4.6, an extension everywhere else): pack images seen at a slant, such as the
    // ground, stay sharp instead of blurring into their smaller mip levels. Up to 16x, as PPSSPP, or what the player chose.
    {
        GLint count = 0;
        gl_.GetIntegerv(GL_NUM_EXTENSIONS, &count);
        bool found = false;
        for (GLint i = 0; i < count && !found; ++i) {
            const auto *name = reinterpret_cast<const char *>(gl_.GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
            found = name != nullptr && (std::strcmp(name, "GL_ARB_texture_filter_anisotropic") == 0 ||
                                        std::strcmp(name, "GL_EXT_texture_filter_anisotropic") == 0);
        }
        if (found) {
            GLfloat most = 1.0f;
            gl_.GetFloatv(kGlMaxTextureMaxAnisotropy, &most);
            anisotropy_ = std::clamp(most, 1.0f, 16.0f);
        }
        while (gl_.GetError() != GL_NO_ERROR) {
        }
        pack_mips_ = live_->texture_pack_mipmaps.load() || std::getenv("MHF_TEXTURE_PACK_MIPMAPS") != nullptr;
        if (owner_ == nullptr) std::fprintf(stderr, "[gl] anisotropic filtering %gx (up to %gx), texture pack mipmaps %s\n",
                     static_cast<double>(std::clamp(static_cast<float>(live_->texture_pack_anisotropy.load()), 1.0f, anisotropy_)),
                     static_cast<double>(anisotropy_), pack_mips_ ? "made" : "the pack's own");
    }
    if (std::getenv("MHF_GPU_LOG") != nullptr) gpu_clock_.start(); // apart: its queries make the driver wait
    draw_program_ = compile(kDrawVertex, kDrawFragment);
    plain_program_ = compile(kDrawVertex, plain_draw_fragment().c_str());
    present_program_ = compile(kPresentVertex, kPresentFragment);
    overlay_program_ = compile(kPresentVertex, kOverlayFragment);
    blur_program_ = compile(kBlurVertex, kBlurFragment);
    if (draw_program_ == 0 || plain_program_ == 0 || present_program_ == 0 || overlay_program_ == 0 || blur_program_ == 0) return false;
    blur_uv_off_ = uniform(blur_program_, "u_uv_off");
    blur_uv_scale_ = uniform(blur_program_, "u_uv_scale");
    blur_tex_ = uniform(blur_program_, "u_tex");
    blur_dir_ = uniform(blur_program_, "u_dir");
    blur_dim_ = uniform(blur_program_, "u_dim");
    overlay_tex_ = uniform(overlay_program_, "u_tex");
    overlay_alpha_ = uniform(overlay_program_, "u_alpha");
    overlay_uv_max_ = uniform(overlay_program_, "u_uv_max");
    gl_.GenTextures(1, &overlay_texture_);
    gl_.GenTextures(1, &fps_texture_);
    for (std::size_t i = 0; i < 2; ++i) {
        const GLuint program = i == 0 ? draw_program_ : plain_program_;
        DrawUniforms &u = program_uniforms_[i];
        u.target = uniform(program, "u_target");
        u.uv_xform = uniform(program, "u_uv_xform");
        u.tex_enable = uniform(program, "u_tex_enable");
        u.tex_func = uniform(program, "u_tex_func");
        u.tex_rgba = uniform(program, "u_tex_rgba");
        u.tex_double = uniform(program, "u_tex_double");
        u.env = uniform(program, "u_env");
        u.clear = uniform(program, "u_clear");
        u.fog_enable = uniform(program, "u_fog_enable");
        u.fog_color = uniform(program, "u_fog_color");
        u.alpha_func = uniform(program, "u_alpha_func");
        u.alpha_ref = uniform(program, "u_alpha_ref");
        u.alpha_mask = uniform(program, "u_alpha_mask");
        u.zrange_enable = uniform(program, "u_zrange_enable");
        u.zrange = uniform(program, "u_zrange");
        u.tex = uniform(program, "u_tex");
        gl_.UseProgram(program);
        gl_.Uniform1i(u.tex, 0);
    }
    present_uv_max_ = uniform(present_program_, "u_uv_max");
    present_tex_ = uniform(present_program_, "u_tex");

    gl_.GenVertexArrays(1, &vao_);
    gl_.GenVertexArrays(1, &empty_vao_);
    gl_.GenBuffers(1, &vbo_);
    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
    const auto stride = static_cast<GLsizei>(sizeof(GpuVertex));
    gl_.VertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void *>(offsetof(GpuVertex, x)));
    gl_.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void *>(offsetof(GpuVertex, u)));
    gl_.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void *>(offsetof(GpuVertex, color)));
    gl_.VertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void *>(offsetof(GpuVertex, spec)));
    gl_.VertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void *>(offsetof(GpuVertex, fog)));
    for (GLuint i = 0; i < 5; ++i) gl_.EnableVertexAttribArray(i);

    GLuint textures[4];
    gl_.GenTextures(4, textures);
    copy_texture_ = textures[0];
    upload_texture_ = textures[1];
    display_texture_ = textures[2];
    gl_.GenFramebuffers(1, &copy_fbo_);
#if !defined(MHF_GLES)
    gl_.Enable(GL_DEPTH_CLAMP); // OpenGL ES has none
#endif
    gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    batch_.reserve(65536);
    return true;
}

GLuint GlBackend::compile(const char *vertex, const char *fragment) {
    auto stage = [&](GLenum type, const char *source) -> GLuint {
        const GLuint s = gl_.CreateShader(type);
#if defined(MHF_GLES)
        const std::string es = gles_shader(source);
        source = es.c_str();
#endif
        gl_.ShaderSource(s, 1, &source, nullptr);
        gl_.CompileShader(s);
        GLint ok = 0;
        gl_.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048];
            gl_.GetShaderInfoLog(s, sizeof log, nullptr, log);
            std::fprintf(stderr, "[gl] shader error: %s\n", log);
            return 0;
        }
        return s;
    };
    const GLuint vs = stage(GL_VERTEX_SHADER, vertex), fs = stage(GL_FRAGMENT_SHADER, fragment);
    if (vs == 0 || fs == 0) return 0;
    const GLuint p = gl_.CreateProgram();
    uniforms_.erase(p); // a deleted program's number comes back
    gl_.AttachShader(p, vs);
    gl_.AttachShader(p, fs);
    gl_.LinkProgram(p);
    GLint ok = 0;
    gl_.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        gl_.GetProgramInfoLog(p, sizeof log, nullptr, log);
        std::fprintf(stderr, "[gl] link error: %s\n", log);
        return 0;
    }
    return p;
}

// An RGBA8 pixel read from a render target, written in the target's own format (2 or 4 bytes).
void pack_pixel(const std::uint8_t *p, std::uint32_t format, std::uint8_t *out) {
    if (format == 3) {
        std::memcpy(out, p, 4);
        return;
    }
    std::uint16_t v;
    if (format == 0) v = static_cast<std::uint16_t>((p[0] >> 3) | ((p[1] >> 2) << 5) | ((p[2] >> 3) << 11));
    else if (format == 1) v = static_cast<std::uint16_t>((p[0] >> 3) | ((p[1] >> 3) << 5) | ((p[2] >> 3) << 10) | ((p[3] >> 7) << 15));
    else v = static_cast<std::uint16_t>((p[0] >> 4) | ((p[1] >> 4) << 4) | ((p[2] >> 4) << 8) | ((p[3] >> 4) << 12));
    std::memcpy(out, &v, 2);
}

// ---------------------------------------------------------------- render targets

void GlBackend::allocate(RenderTarget &rt, std::uint32_t height) {
    submit();
    const GLsizei w = static_cast<GLsizei>(rt.width) * scale_, h = static_cast<GLsizei>(height) * scale_;
    GLuint color = 0, depth = 0, fbo = 0;
    gl_.GenTextures(1, &color);
    gl_.BindTexture(GL_TEXTURE_2D, color);
    gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    set_texture_params(true, true, true);
    // The depth is a texture (not a renderbuffer) so that the projected shadows can read it.
    gl_.GenTextures(1, &depth);
    gl_.BindTexture(GL_TEXTURE_2D, depth);
    gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    set_texture_params(false, true, true);
    gl_.GenFramebuffers(1, &fbo);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.DepthMask(GL_TRUE);
    gl_.ClearColor(0, 0, 0, 0);
    gl_.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (rt.fbo != 0) {
        // Keep what was drawn so far when a target grows.
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, rt.fbo);
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        const GLsizei old_h = static_cast<GLsizei>(rt.height) * scale_;
        gl_.BlitFramebuffer(0, 0, w, old_h, 0, 0, w, old_h, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        gl_.DeleteFramebuffers(1, &rt.fbo);
        gl_.DeleteTextures(1, &rt.color);
        gl_.DeleteTextures(1, &rt.depth);
    }
    rt.fbo = fbo;
    rt.color = color;
    rt.depth = depth;
    rt.height = height;
}

GlBackend::RenderTarget &GlBackend::target_for(std::uint32_t address, std::uint32_t stride, std::uint32_t format,
                                              std::uint32_t needed_height) {
    stride = std::clamp<std::uint32_t>(stride, 1u, 1024u);
    needed_height = std::clamp<std::uint32_t>(needed_height, 1u, 1024u);
    auto it = targets_.find(address);
    if (it != targets_.end() && (it->second.stride != stride || it->second.format != format)) {
        submit();
        auto &old = it->second;
        gl_.DeleteFramebuffers(1, &old.fbo);
        gl_.DeleteTextures(1, &old.color);
        gl_.DeleteTextures(1, &old.depth);
        targets_.erase(it);
        it = targets_.end();
    }
    if (it == targets_.end()) {
        RenderTarget rt;
        rt.address = address;
        rt.stride = stride;
        rt.width = stride;
        rt.format = format;
        allocate(rt, std::max(needed_height, stride >= 480u ? 272u : std::min(stride, 512u)));
        it = targets_.emplace(address, rt).first;
        // Bound the number of live targets: drop the least recently used ones.
        while (targets_.size() > 48) {
            auto victim = targets_.end();
            for (auto i = targets_.begin(); i != targets_.end(); ++i) {
                if (i != it && (victim == targets_.end() || i->second.last_use < victim->second.last_use)) victim = i;
            }
            if (victim == targets_.end()) break;
            gl_.DeleteFramebuffers(1, &victim->second.fbo);
            gl_.DeleteTextures(1, &victim->second.color);
            gl_.DeleteTextures(1, &victim->second.depth);
            targets_.erase(victim);
        }
    } else if (needed_height > it->second.height) {
        allocate(it->second, needed_height);
    }
    it->second.last_use = frame_;
    return it->second;
}

GlBackend::RenderTarget *GlBackend::find_target(std::uint32_t vram_offset, bool drawn_only) {
    RenderTarget *best = nullptr;
    for (auto &[address, rt] : targets_) {
        if (vram_offset >= rt.address && vram_offset < rt.end() && (!drawn_only || rt.last_draw != 0)) {
            if (best == nullptr || rt.last_draw > best->last_draw) best = &rt;
        }
    }
    return best;
}

// ---------------------------------------------------------------- state

void GlBackend::bind_sampler(std::uint32_t params, bool linear, bool clamp_s, bool clamp_t, bool mips, bool strict_nearest) {
    GLuint &sampler = samplers_[params];
    if (sampler == 0) { // as set_texture_params
        gl_.GenSamplers(1, &sampler);
        const GLint min_filter = mips
            ? (linear ? GL_LINEAR_MIPMAP_LINEAR : (strict_nearest ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_LINEAR))
            : (linear ? GL_LINEAR : GL_NEAREST);
        gl_.SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, min_filter);
        gl_.SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        gl_.SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, clamp_s ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        gl_.SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, clamp_t ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        const float level = std::clamp(static_cast<float>(params >> 8u), 1.0f, anisotropy_);
        if (anisotropy_ > 1.0f) gl_.SamplerParameterf(sampler, kGlTextureMaxAnisotropy, (mips && !strict_nearest) ? level : 1.0f);
    }
    gl_.BindSampler(0, sampler);
    sampler_on_ = true;
}

void GlBackend::set_texture_params(bool linear, bool clamp_s, bool clamp_t, bool mips, bool strict_nearest) {
    sent_params_.clear(); // whichever texture this is
    // Texture pack images: mipmapped filtering over the levels the pack gives (one level, as KHD: the full-size image;
    // upload_pack_image sets the last level), with anisotropic filtering unless strict Nearest filtering is active.
    const GLint min_filter = mips
        ? (linear ? GL_LINEAR_MIPMAP_LINEAR : (strict_nearest ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_LINEAR))
        : (linear ? GL_LINEAR : GL_NEAREST);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clamp_s ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp_t ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    // The player's level (the menu changes it while playing), up to what the GPU offers.
    const float level = std::clamp(static_cast<float>(live_->texture_pack_anisotropy.load(std::memory_order_relaxed)), 1.0f, anisotropy_);
    if (anisotropy_ > 1.0f) gl_.TexParameterf(GL_TEXTURE_2D, kGlTextureMaxAnisotropy, (mips && !strict_nearest) ? level : 1.0f);
}

textures::TextureFacts texture_facts(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info, std::uint16_t max_seen_v);

// Another entry of a texture drawn with several palettes: past kPalettesKept, the one unused for longest goes.
void GlBackend::keep_palette(std::uint64_t texture, std::uint64_t key) {
    std::vector<std::uint64_t> &keys = palettes_[texture];
    std::erase_if(keys, [&](std::uint64_t k) { return textures_.count(k) == 0; });
    if (keys.size() >= kPalettesKept) {
        const auto oldest = std::min_element(keys.begin(), keys.end(), [&](std::uint64_t a, std::uint64_t b) {
            return textures_.at(a).last_use < textures_.at(b).last_use;
        });
        CachedTexture &old = textures_.at(*oldest);
        if (old.last_use + 1 < frame_) { // all in use: one more
            submit();
            release_texture(old);
            textures_.erase(*oldest);
            keys.erase(oldest);
        }
    }
    keys.push_back(key);
}

GLuint GlBackend::texture_for(const gpu::Ge &ge, float uv_xform[4]) {
    tex_mips_ = false;
    tex_filter_ = 0;
    tex_hd_text_ = false;
    seen_v_ = nullptr;
    // The player turned the pack on or off: every texture is uploaded again, as the game's or as the pack's.
    if (const bool want = pack_ != nullptr && live_->texture_pack.load(std::memory_order_relaxed); want != pack_on_) {
        pack_on_ = want;
        drop_textures();
        if (!pack_on_) loader_->clear();
    }
    // The player turned the pack's mipmaps on or off: its images are uploaded again, with or without them.
    static const bool env_mips = std::getenv("MHF_TEXTURE_PACK_MIPMAPS") != nullptr;
    if (const bool want = env_mips || live_->texture_pack_mipmaps.load(std::memory_order_relaxed);
        pack_on_ && want != pack_mips_) {
        pack_mips_ = want;
        drop_textures();
        std::fprintf(stderr, "[gl] texture pack mipmaps %s\n", pack_mips_ ? "made" : "the pack's own");
    }
    const bool packs_on = pack_on_ || builtin_ != nullptr; // something may replace this texture
    const auto info = ge.texture_info();
    tex_width_ = static_cast<float>(info.width);
    tex_height_ = static_cast<float>(info.height);
    uv_xform[0] = 1.0f;
    uv_xform[1] = 1.0f;
    uv_xform[2] = 0.0f;
    uv_xform[3] = 0.0f;
    const bool indexed = info.format >= 4 && info.format <= 7;
    if (indexed && (info.address & 0x0F000000u) == 0x04000000u && find_target(info.address & 0x001FFFFFu, true) != nullptr) {
        // A palette texture over a framebuffer the GE drew is read from VRAM, which only holds the screen copy (late, and
        // at the PSP's resolution). Named once per address, so an effect that looks wrong can be traced to it.
        static std::set<std::uint32_t> reported;
        if (reported.insert(info.address).second) {
            std::fprintf(stderr, "[gl] palette texture read from a drawn framebuffer at %08X (format %u, %ux%u)\n", info.address,
                         info.format, info.width, info.height);
        }
    }
    // A texture inside a framebuffer the GE has drawn: sample the render target itself.
    if ((info.address & 0x0F000000u) == 0x04000000u && !indexed) {
        if (RenderTarget *rt = find_target(info.address & 0x001FFFFFu, true)) {
            const std::uint32_t offset_pixels = ((info.address & 0x001FFFFFu) - rt->address) / rt->bytes_per_pixel();
            const float ox = static_cast<float>(offset_pixels % rt->stride), oy = static_cast<float>(offset_pixels / rt->stride);
            uv_xform[0] = tex_width_ / static_cast<float>(rt->width);
            uv_xform[1] = tex_height_ / static_cast<float>(rt->height);
            uv_xform[2] = ox / static_cast<float>(rt->width);
            uv_xform[3] = oy / static_cast<float>(rt->height);
            if (rt != current_) return rt->color;
            // Reading the target being drawn: sample a copy.
            submit();
            const GLsizei w = static_cast<GLsizei>(rt->width) * scale_, h = static_cast<GLsizei>(rt->height) * scale_;
            gl_.BindTexture(GL_TEXTURE_2D, copy_texture_);
            if (copy_width_ != static_cast<std::uint32_t>(w) || copy_height_ != static_cast<std::uint32_t>(h)) {
                gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                copy_width_ = static_cast<std::uint32_t>(w);
                copy_height_ = static_cast<std::uint32_t>(h);
            }
            gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, copy_fbo_);
            gl_.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copy_texture_, 0);
            gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, rt->fbo);
            gl_.Disable(GL_SCISSOR_TEST);
            gl_.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            gl_.BindFramebuffer(GL_FRAMEBUFFER, rt->fbo);
            return copy_texture_;
        }
    }
    // Decoded textures, cached by parameters and checked against their content once per frame.
    std::uint64_t key = info.address;
    key = key * 1315423911u ^ (static_cast<std::uint64_t>(info.format) << 40u) ^ (static_cast<std::uint64_t>(info.width) << 20u) ^
          info.height ^ (static_cast<std::uint64_t>(info.stride) << 48u) ^ (info.swizzled ? 0x8000000000000000ull : 0u);
    if (indexed) key ^= static_cast<std::uint64_t>(ge.reg(kClutFormat)) * 0x9E3779B97F4A7C15ull;
    const std::uint64_t palette = ge.palette_hash();
    if (palette != 0) {
        const std::uint64_t texture = key;
        key ^= palette * 0xC2B2AE3D27D4EB4Full;
        if (textures_.find(key) == textures_.end()) keep_palette(texture, key);
    }
    CachedTexture &t = textures_[key];
    t.last_use = frame_;
    const bool stale = t.texture == 0 || t.checked_frame != frame_ || (indexed && t.checked_clut != ge.clut_generation());
    if (stale) {
        std::uint64_t texels = 0;
        const std::uint64_t hash = ge.texture_hash(&texels);
        // The palette is in the key: only the bytes can have changed. (A pack's images can go by the rest of the palette's
        // memory too, which is in the hash.)
        const bool changed = palette != 0 && !pack_on_ ? texels != t.texels : hash != t.hash;
        t.checked_frame = frame_;
        t.checked_clut = ge.clut_generation();
        // A 512-tall texture drawn lower than before has another pack key.
        const bool rekey = packs_on && info.height == 512 && t.max_seen_v != t.keyed_max_v;
        // A text page drawn before a glyph sheet arrived: drawn again with it.
        const bool hd_outdated = t.shown == kHdTextImage && t.hd_sheets != sheets_generation_;
        t.hash = hash;
        t.texels = texels;
        if (t.texture == 0 || changed || rekey || hd_outdated) {
            // The new content goes to a texture of its own while pictures in between may draw the old one again: what is
            // waiting to be drawn can go on waiting.
            if (!interpolate_) submit();
            ++uploads_;
            textures_changed_ = true;
            t.holes = -1.0f; // the content changed: counted again below
            t.keyed_max_v = t.max_seen_v;
            std::shared_ptr<const textures::Image> image;
            bool kept = false;
            if (packs_on) {
                look_up_pack(ge, info, t);
                if (!t.pending.empty() && pack_images_.count(t.pending) != 0) {
                    use_pack_image(t, t.pending); // on the GPU already: no decoding, no upload
                    t.pending.clear();
                    kept = true;
                } else if (!t.pending.empty() && (pack_upload_time_ >= kPackUploadTime ||
                                                  loader_->get(t.pending, t.pending_files, image, pack_astc(t.pending)) != textures::Loader::State::Ready)) {
                    image.reset();
                }
            }
            if (kept) {
            } else if (image) {
                upload_pack_image(t, t.pending, *image);
                loader_->forget(t.pending);
                t.pending.clear();
            } else {
                // The game's own texture: until the pack's image is decoded, or for good.
                pixels_.resize(static_cast<std::size_t>(info.width) * info.height);
                ge.decode_texture(pixels_.data());
                if (!dump_folder_.empty()) dump_texture(ge, info, pixels_.data());
                if (const GLuint hd = draw_hd_text(ge, info); hd != 0) {
                    // A text page: its HD page's texture, which stays with the page (as a pack image's does).
                    if (t.shown != kHdTextImage) release_texture(t);
                    t.texture = hd;
                    t.shown = kHdTextImage;
                    t.hd_sheets = sheets_generation_;
                    t.mips = true;
                } else {
                    if (!t.shown.empty() || interpolate_) release_texture(t); // a pack image's, or one a batch may replay
                    if (t.texture == 0) t.texture = new_texture();
                    sent_params_.clear(); // the name may have been another texture's
                    t.mips = false;
                    gl_.BindTexture(GL_TEXTURE_2D, t.texture);
                    gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(info.width), static_cast<GLsizei>(info.height),
                                   0, GL_RGBA, GL_UNSIGNED_BYTE, pixels_.data());
                    texture_sizes_[t.texture] = {static_cast<int>(info.width), static_cast<int>(info.height)};
                    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                }
            }
        }
    }
    // The pack's image arrived (the loader moves on only when one finished): it takes the game's texture's place.
    if (!t.pending.empty() && packs_on && loader_->generation() != t.pending_generation && pack_upload_time_ < kPackUploadTime) {
        t.pending_generation = loader_->generation();
        std::shared_ptr<const textures::Image> image;
        const auto state = pack_images_.count(t.pending) != 0 ? textures::Loader::State::Ready : loader_->get(t.pending, t.pending_files, image, pack_astc(t.pending));
        if (state == textures::Loader::State::Ready) {
            submit();
            if (image) upload_pack_image(t, t.pending, *image);
            else use_pack_image(t, t.pending); // another texture brought it to the GPU meanwhile
            loader_->forget(t.pending);
            t.pending.clear();
        } else if (state == textures::Loader::State::Failed) {
            t.pending.clear(); // the game's texture stays
        }
    }
    if (texture_use_ && t.visit != texture_use_->visit()) {
        const std::string &image = t.pending.empty() ? t.shown : t.pending;
        if (!image.empty()) {
            t.visit = texture_use_->visit();
            if (!image.starts_with(kBuiltinImage) && image != kHdTextImage) texture_use_->drawn(image);
        }
    }
    uv_xform[0] = t.uv_scale[0];
    uv_xform[1] = t.uv_scale[1];
    tex_mips_ = t.mips;
    tex_filter_ = t.filter;
    tex_hd_text_ = t.shown == kHdTextImage || t.shown.starts_with(kBuiltinImage);
    if (packs_on && info.height == 512) seen_v_ = &t.max_seen_v;
    if (t.holes < 0.0f && live_->shadow.load(std::memory_order_relaxed)) {
        // Which textures really have holes (leaves, fronds): the game leaves the alpha test on for plain rock and ground too.
        if (info.format == 0) {
            t.holes = 0.0f; // 5650: no alpha
        } else {
            pixels_.resize(static_cast<std::size_t>(info.width) * info.height);
            ge.decode_texture(pixels_.data());
            std::size_t clear = 0;
            for (const std::uint32_t px : pixels_) clear += (px >> 24u) < 128u ? 1u : 0u;
            t.holes = pixels_.empty() ? 0.0f : static_cast<float>(clear) / static_cast<float>(pixels_.size());
        }
        // Which zone of which map it belongs to, by the game's own texture: no pack is needed for this.
        t.zone = -1;
        if (!shadow_zone_by_texture_.empty()) {
            if (!shadow_zone_keys_) shadow_zone_keys_ = textures::Pack::keys_only();
            textures::Key zone_key;
            std::uint32_t covered_w = info.width, covered_h = info.height;
            const auto memory = [&ge](std::uint32_t address, std::uint32_t size) { return ge.guest_bytes(address, size); };
            if (shadow_zone_keys_->key_of(texture_facts(ge, info, t.max_seen_v), memory, zone_key, covered_w, covered_h)) {
                if (const auto zone = shadow_zone_by_texture_.find(zone_key.data); zone != shadow_zone_by_texture_.end()) t.zone = zone->second;
            }
        }
    }
    tex_holes_ = t.holes;
    tex_hash_ = t.hash;
    tex_zone_ = t.zone;
    return t.texture;
}

// ---------------------------------------------------------------- HD text

// A glyph sheet (font_glyphs.hpp) of the block from `block`: the player's pack's first, then MHForever's own. Read once.
namespace {
// A glyph sheet's coverage, one byte a texel: its alpha, or its grey when it has none (sheets saved as greyscale).
std::shared_ptr<const std::vector<std::uint8_t>> decode_glyph_sheet(const std::filesystem::path &path, int &width) {
    auto out = std::make_shared<std::vector<std::uint8_t>>();
    std::uint32_t w = 0, h = 0;
    std::string error;
    if (!textures::decode_coverage(path, w, h, *out, error) || w != h || w % font_glyphs::kSheetSize != 0) {
        std::fprintf(stderr, "[textures] glyph sheet %s not used: %s\n", textures::utf8(path).c_str(),
                     error.empty() ? "not square, or not a multiple of 512 wide" : error.c_str());
        return nullptr;
    }
    width = static_cast<int>(w);
    return out;
}
constexpr std::size_t kGlyphSheetsKept = 3;    // decoded sheets kept at once (16 MB each at 8x)
constexpr std::size_t kGlyphSheetsDecoding = 1; // and decoding at once
} // namespace

// Sheets that finished decoding take their place (once per flip); the oldest beyond kGlyphSheetsKept let go.
void GlBackend::poll_glyph_sheets() {
    bool arrived = false;
    for (auto &[block, sheet] : glyph_sheets_) {
        if (!sheet.pending.valid() || sheet.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
        sheet.coverage = sheet.pending.get();
        if (!sheet.coverage) sheet.missing = true;
        else if (pack_log_) std::fprintf(stderr, "[textures] glyph sheet U+%04X.. (%dx) in use\n", static_cast<unsigned>(block), sheet.width / font_glyphs::kSheetSize);
        sheet.last_use = frame_;
        arrived = arrived || sheet.coverage != nullptr;
    }
    if (!arrived) return;
    ++sheets_generation_;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> held;
    for (const auto &[block, sheet] : glyph_sheets_) {
        if (sheet.coverage) held.emplace_back(sheet.last_use, block);
    }
    if (held.size() <= kGlyphSheetsKept) return;
    std::sort(held.begin(), held.end());
    for (std::size_t i = 0; i + kGlyphSheetsKept < held.size(); ++i) glyph_sheets_[held[i].second].coverage.reset();
}

// The glyph from its sheet, cut to its box at the HD page's scale; null when there is no sheet for its block, or it
// is not decoded yet (asked for, the font draws the glyph meanwhile). The player's pack is looked in first.
std::shared_ptr<const GlBackend::SheetGlyph> GlBackend::sheet_glyph(const font_glyphs::Glyph &g) {
    if (g.box_width <= 0 || g.box_height <= 0) return nullptr;
    if (const auto it = sheet_glyphs_.find(g.code); it != sheet_glyphs_.end()) return it->second;
    const std::uint32_t block = g.code & ~0xFFu;
    GlyphSheet &sheet = glyph_sheets_[block];
    if (sheet.missing) return nullptr;
    sheet.last_use = frame_;
    if (!sheet.coverage) {
        if (sheet.pending.valid()) return nullptr; // on its way
        std::size_t decoding = 0;
        for (const auto &[b, other] : glyph_sheets_) decoding += other.pending.valid() ? 1u : 0u;
        if (decoding >= kGlyphSheetsDecoding) return nullptr; // asked again when a page is drawn again
        char name[32];
        std::snprintf(name, sizeof name, "glyphs-%04X.png", static_cast<unsigned>(block));
        std::filesystem::path path;
        std::error_code ec;
        if (pack_on_ && std::filesystem::exists(pack_->folder() / name, ec)) path = pack_->folder() / name;
        else if (!live_->builtin_textures_folder.empty() &&
                 std::filesystem::exists(textures::from_utf8(live_->builtin_textures_folder) / name, ec)) {
            path = textures::from_utf8(live_->builtin_textures_folder) / name;
        }
        if (path.empty()) {
            sheet.missing = true;
            return nullptr;
        }
        sheet.pending = std::async(std::launch::async, [path, &width = sheet.width]() { return decode_glyph_sheet(path, width); });
        return nullptr;
    }
    // The box from the cell's pen, at the sheet's scale, resampled to the page's (copied when they are the same).
    constexpr int s = font_glyphs::kScale;
    const int n = sheet.width / font_glyphs::kSheetSize;
    const int cell = static_cast<int>(g.code & 0xFFu);
    const int sx0 = ((cell % 16) * font_glyphs::kSheetCell + font_glyphs::kSheetPenX + g.box_x) * n;
    const int sy0 = ((cell / 16) * font_glyphs::kSheetCell + font_glyphs::kSheetPenY + g.box_y) * n;
    const std::uint8_t *src = sheet.coverage->data();
    const int sw = sheet.width;
    const auto at = [&](int x, int y) -> float {
        return src[static_cast<std::size_t>(std::clamp(y, 0, sw - 1)) * static_cast<std::size_t>(sw) + static_cast<std::size_t>(std::clamp(x, 0, sw - 1))];
    };
    auto glyph = std::make_shared<SheetGlyph>();
    glyph->width = g.box_width * s;
    glyph->height = g.box_height * s;
    glyph->values.resize(static_cast<std::size_t>(glyph->width) * static_cast<std::size_t>(glyph->height));
    const float step = static_cast<float>(n) / static_cast<float>(s);
    for (int y = 0; y < glyph->height; ++y) {
        for (int x = 0; x < glyph->width; ++x) {
            float v;
            if (n == s) {
                v = at(sx0 + x, sy0 + y);
            } else {
                const float fx = static_cast<float>(sx0) + (static_cast<float>(x) + 0.5f) * step - 0.5f;
                const float fy = static_cast<float>(sy0) + (static_cast<float>(y) + 0.5f) * step - 0.5f;
                const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
                const float tx = fx - static_cast<float>(ix), ty = fy - static_cast<float>(iy);
                const float top = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * tx;
                const float bottom = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * tx;
                v = top + (bottom - top) * ty;
            }
            glyph->values[static_cast<std::size_t>(y) * static_cast<std::size_t>(glyph->width) + static_cast<std::size_t>(x)] =
                static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f));
        }
    }
    if (sheet_glyphs_.size() > 8192) sheet_glyphs_.clear(); // a long session of Japanese text: start over
    sheet_glyphs_[g.code] = glyph;
    return glyph;
}

// The flip in which a page of HD text was last drawn with.
std::uint64_t GlBackend::hd_text_used(const HdTextPage &page) const {
    std::uint64_t used = page.last_use;
    for (const auto &[key, t] : textures_) {
        if (t.texture == page.texture && t.shown == kHdTextImage) used = std::max(used, t.last_use);
    }
    return used;
}

// The page has another texture now, or none: whatever is drawn with it asks for it again.
void GlBackend::forget_hd_text(GLuint texture) {
    for (auto &[key, t] : textures_) {
        if (t.texture == texture && t.shown == kHdTextImage) release_texture(t);
    }
}

// The page of an address in a palette. A text that fades has a new palette in every flip: past kHdPalettesKept, a new one takes the
// place (and the textures) of the one unused for longest.
GlBackend::HdTextPage &GlBackend::hd_text_page(const HdTextKey &key) {
    if (const auto it = hd_pages_.find(key); it != hd_pages_.end()) return it->second;
    std::size_t palettes = 0;
    auto oldest = hd_pages_.end();
    std::uint64_t oldest_use = ~0ull;
    for (auto it = hd_pages_.lower_bound({key.first, {}}); it != hd_pages_.end() && it->first.first == key.first; ++it) {
        ++palettes;
        if (const std::uint64_t used = hd_text_used(it->second); used < oldest_use) {
            oldest_use = used;
            oldest = it;
        }
    }
    if (palettes < kHdPalettesKept || oldest_use + 2 >= frame_) return hd_pages_[key];
    forget_hd_text(oldest->second.texture);
    auto node = hd_pages_.extract(oldest);
    node.key() = key;
    node.mapped().source.clear(); // all of it is drawn again
    return hd_pages_.insert(std::move(node)).position->second;
}

// Now and then: textures no longer needed for text that is changing, and pages not drawn for a long while (another screen's), give
// their memory back.
void GlBackend::trim_hd_text() {
    if (frame_ % 64 != 0) return;
    for (auto it = hd_pages_.begin(); it != hd_pages_.end();) {
        HdTextPage &hp = it->second;
        std::erase_if(hp.spares, [this](const HdTextPage::Spare &spare) {
            if (spare.used + 120 > frame_) return false;
            gl_.DeleteTextures(1, &spare.texture);
            return true;
        });
        if (hd_pages_.size() > kHdPagesKept && hp.spares.empty() && hd_text_used(hp) + 600 < frame_) {
            forget_hd_text(hp.texture);
            gl_.DeleteTextures(1, &hp.texture);
            it = hd_pages_.erase(it);
        } else {
            ++it;
        }
    }
}

// The game's text pages (4-bit, palette) drawn at kScale times their size: the texture as the game has it, scaled up,
// with every glyph still in it drawn again sharp, from a glyph sheet when there is one for its block, else from the
// font at that size (the runtime drew it already). A glyph is still in the page when something other than the
// background is in its box (the game clears a cell before it reuses it). False: not a text page.
GLuint GlBackend::draw_hd_text(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info) {
    if (info.format != 4 || info.width == 0 || info.height == 0 || info.width > 512 || info.height > 512) return 0;
    font_glyphs::Page page;
    if (!font_glyphs::page(info.address, page)) return 0;
    if (page.width != static_cast<int>(info.width) || page.height != static_cast<int>(info.height)) return 0; // not that page
    constexpr int s = font_glyphs::kScale;
    const int w = static_cast<int>(info.width), h = static_cast<int>(info.height), hw = w * s, hh = h * s;
    std::array<std::uint32_t, 16> clut{};
    for (std::uint32_t i = 0; i < 16; ++i) clut[i] = ge.clut_lookup(i);
    const std::uint32_t background = clut[0];

    HdTextPage &hp = hd_text_page({info.address & 0x1FFFFFFFu, clut});
    hp.last_use = frame_;
    // Where the game's page changed: all of it for a new page, else the box of the texels that differ (a letter or a
    // line), one texel wider for the filter.
    int rx0 = 0, ry0 = 0, rx1 = w, ry1 = h;
    const bool resized = hp.texture == 0 || hp.width != w || hp.height != h;
    const bool whole = resized || hp.source.size() != pixels_.size() ||
                       hp.sheets_generation != sheets_generation_;
    if (!whole) {
        rx0 = w;
        ry0 = h;
        rx1 = 0;
        ry1 = 0;
        for (int y = 0; y < h; ++y) {
            const std::uint32_t *a = pixels_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
            const std::uint32_t *b = hp.source.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
            for (int x = 0; x < w; ++x) {
                if (a[x] == b[x]) continue;
                rx0 = std::min(rx0, x);
                rx1 = std::max(rx1, x + 1);
                ry0 = std::min(ry0, y);
                ry1 = y + 1;
            }
        }
        if (rx1 <= rx0) return hp.texture; // the same page
        rx0 = std::max(0, rx0 - 1);
        ry0 = std::max(0, ry0 - 1);
        rx1 = std::min(w, rx1 + 1);
        ry1 = std::min(h, ry1 + 1);
    }
    if (resized) { // of another size, so no use
        for (const HdTextPage::Spare &spare : hp.spares) retired_textures_.emplace_back(frame_, spare.texture);
        hp.spares.clear();
    }
    if (whole) {
        hp.width = w;
        hp.height = h;
        hp.sheets_generation = sheets_generation_;
        hp.pixels.assign(static_cast<std::size_t>(hw) * static_cast<std::size_t>(hh), background);
    }
    hp.source = pixels_;
    // The region in the HD page, drawn again: the game's texels scaled up, then every glyph still there over them.
    const int hx0 = rx0 * s, hy0 = ry0 * s, hx1 = rx1 * s, hy1 = ry1 * s, rw = hx1 - hx0, rh = hy1 - hy0;
    hd_text_cover_.assign(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh), 0);
    for (int y = hy0; y < hy1; ++y) {
        const std::uint32_t *row = pixels_.data() + static_cast<std::size_t>(y / s) * static_cast<std::size_t>(w);
        std::uint32_t *out = hp.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(hw);
        for (int x = hx0; x < hx1; ++x) out[x] = row[x / s];
    }
    std::vector<const font_glyphs::Glyph *> kept;
    for (const font_glyphs::Glyph &g : page.glyphs) {
        const int x0 = std::max({0, g.x, g.clip_x0}), y0 = std::max({0, g.y, g.clip_y0});
        const int x1 = std::min({w, g.x + g.width, g.clip_x1}), y1 = std::min({h, g.y + g.height, g.clip_y1});
        if (x1 <= rx0 || x0 >= rx1 || y1 <= ry0 || y0 >= ry1) continue; // not in the region
        bool there = false;
        for (int y = y0; y < y1 && !there; ++y) {
            for (int x = x0; x < x1; ++x) {
                if (pixels_[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] != background) {
                    there = true;
                    break;
                }
            }
        }
        if (!there) continue;
        kept.push_back(&g);
        // Its box goes back to the background (inside the region) before it is drawn again.
        const int bx0 = std::max(x0, rx0) * s, bx1 = std::min(x1, rx1) * s;
        for (int y = std::max(y0, ry0) * s; y < std::min(y1, ry1) * s; ++y) {
            std::fill_n(hp.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(hw) + static_cast<std::size_t>(bx0),
                        static_cast<std::size_t>(bx1 - bx0), background);
        }
    }
    for (const font_glyphs::Glyph *g : kept) {
        const int cx0 = std::max(std::max(0, g->clip_x0) * s, hx0), cy0 = std::max(std::max(0, g->clip_y0) * s, hy0);
        const int cx1 = std::min(std::min(w, g->clip_x1) * s, hx1), cy1 = std::min(std::min(h, g->clip_y1) * s, hy1);
        const auto put = [&](int x, int y, std::uint8_t v) {
            if (v == 0 || x < cx0 || y < cy0 || x >= cx1 || y >= cy1) return;
            std::uint8_t &c = hd_text_cover_[static_cast<std::size_t>(y - hy0) * static_cast<std::size_t>(rw) + static_cast<std::size_t>(x - hx0)];
            c = std::max(c, v);
        };
        if (const auto glyph = sheet_glyph(*g)) {
            // The artist's glyph, cut to its box, placed by the pen.
            const int dx0 = static_cast<int>(std::lround(static_cast<double>(g->pen_x64) * s / 64.0)) + g->box_x * s;
            const int dy0 = static_cast<int>(std::lround(static_cast<double>(g->pen_y64) * s / 64.0)) + g->box_y * s;
            for (int y = std::max(0, cy0 - dy0); y < std::min(glyph->height, cy1 - dy0); ++y) {
                for (int x = std::max(0, cx0 - dx0); x < std::min(glyph->width, cx1 - dx0); ++x) {
                    put(dx0 + x, dy0 + y, glyph->values[static_cast<std::size_t>(y) * static_cast<std::size_t>(glyph->width) + static_cast<std::size_t>(x)]);
                }
            }
        } else if (g->hd) {
            for (int y = std::max(0, cy0 - g->hd_y); y < std::min(g->hd->height, cy1 - g->hd_y); ++y) {
                for (int x = std::max(0, cx0 - g->hd_x); x < std::min(g->hd->width, cx1 - g->hd_x); ++x) {
                    put(g->hd_x + x, g->hd_y + y, g->hd->values[static_cast<std::size_t>(y) * static_cast<std::size_t>(g->hd->width) + static_cast<std::size_t>(x)]);
                }
            }
        }
    }
    // Coverage to colour through the palette, as the game's 16 levels are, in between them too.
    for (int y = 0; y < rh; ++y) {
        const std::uint8_t *cov = hd_text_cover_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rw);
        std::uint32_t *out = hp.pixels.data() + static_cast<std::size_t>(y + hy0) * static_cast<std::size_t>(hw) + static_cast<std::size_t>(hx0);
        for (int x = 0; x < rw; ++x) {
            const std::uint8_t c = cov[x];
            if (c == 0) continue;
            const float f = static_cast<float>(c) * 15.0f / 255.0f;
            const int i0 = std::min(14, static_cast<int>(f));
            const float tf = f - static_cast<float>(i0);
            std::uint32_t colour = 0;
            for (int shift = 0; shift < 32; shift += 8) {
                const float a = static_cast<float>((clut[static_cast<std::size_t>(i0)] >> shift) & 0xFFu);
                const float b = static_cast<float>((clut[static_cast<std::size_t>(i0) + 1u] >> shift) & 0xFFu);
                colour |= static_cast<std::uint32_t>(std::lround(a + (b - a) * tf)) << shift;
            }
            out[x] = colour;
        }
    }
    textures_changed_ = true;
    // With the window thread, the pictures it is showing read the page as it was: the new one goes to another texture, one the page
    // had a few flips ago if there is one, brought up to date. Without it, in place.
    int ux0 = rx0, uy0 = ry0, ux1 = rx1, uy1 = ry1; // what the texture lacks
    bool all = resized;
    if (hp.texture == 0) {
        hp.texture = new_texture();
    } else if (window_backend_ == nullptr) {
        submit(); // what is waiting to be drawn reads the page as it was
    } else {
        for (HdTextPage::Spare &spare : hp.spares) {
            spare.x0 = std::min(spare.x0, rx0);
            spare.y0 = std::min(spare.y0, ry0);
            spare.x1 = std::max(spare.x1, rx1);
            spare.y1 = std::max(spare.y1, ry1);
        }
        const GLuint before = hp.texture;
        const auto free = std::find_if(hp.spares.begin(), hp.spares.end(), [this](const HdTextPage::Spare &spare) { return spare.used + 2 < frame_; });
        if (free != hp.spares.end()) {
            hp.texture = free->texture;
            ux0 = free->x0;
            uy0 = free->y0;
            ux1 = free->x1;
            uy1 = free->y1;
            hp.spares.erase(free);
        } else {
            hp.texture = new_texture();
            all = true;
        }
        hp.spares.push_back({before, frame_, rx0, ry0, rx1, ry1});
        forget_hd_text(before);
    }
    sent_params_.clear(); // the name may have been another texture's
    gl_.BindTexture(GL_TEXTURE_2D, hp.texture);
    if (all) {
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, hw, hh, 0, GL_RGBA, GL_UNSIGNED_BYTE, hp.pixels.data());
    } else {
        gl_.PixelStorei(GL_UNPACK_ROW_LENGTH, hw);
        gl_.TexSubImage2D(GL_TEXTURE_2D, 0, ux0 * s, uy0 * s, (ux1 - ux0) * s, (uy1 - uy0) * s, GL_RGBA, GL_UNSIGNED_BYTE,
                          hp.pixels.data() + static_cast<std::size_t>(uy0 * s) * static_cast<std::size_t>(hw) + static_cast<std::size_t>(ux0 * s));
        gl_.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    gl_.GenerateMipmap(GL_TEXTURE_2D);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1000);
    return hp.texture;
}

// ---------------------------------------------------------------- texture packs

void GlBackend::open_texture_pack() {
    pack_log_ = std::getenv("MHF_TEXTURE_LOG") != nullptr || std::getenv("MHF_TEXTURE_DEBUG") != nullptr; // the latter: PR #39's name
#if defined(MHF_GLES)
    // A phone's graphics card has no memory of its own: the images are kept as ASTC (a quarter of the size) where it reads
    // it, and fewer of them, or the system closes the game.
    astc_ = SDL_GL_ExtensionSupported("GL_KHR_texture_compression_astc_ldr");
    pack_budget_ = std::size_t(384) << 20;
    std::fprintf(stderr, "[textures] ASTC: %s\n", astc_ ? "yes" : "no");
#endif
    if (const char *mb = std::getenv("MHF_TEXTURE_PACK_MEMORY")) pack_budget_ = std::size_t(std::max(64L, std::atol(mb))) << 20;
    std::string folder = live_->texture_pack_folder;
    if (folder.empty()) {
        if (const char *env = std::getenv("MHF_TEXTURE_PACK")) folder = env;
    }
    if (const char *dump = std::getenv("MHF_TEXTURE_DUMP")) {
        dump_folder_ = textures::from_utf8(dump);
        std::error_code ec;
        std::filesystem::create_directories(dump_folder_, ec);
    }
    if (!folder.empty()) {
        std::string error;
        const std::filesystem::path chosen = textures::from_utf8(folder);
        std::filesystem::path located = textures::Pack::locate(chosen, live_->texture_pack_game);
        pack_ = textures::Pack::open(located.empty() ? chosen : located, live_->texture_pack_game, error);
        if (!pack_) {
            std::fprintf(stderr, "[textures] no texture pack: %s\n", error.c_str());
        } else {
            std::fprintf(stderr, "[textures] texture pack: %zu textures from %s\n", pack_->size(), textures::utf8(pack_->ini()).c_str());
            for (const std::string &w : pack_->warnings()) std::fprintf(stderr, "[textures] %s\n", w.c_str());
        }
    }
    if (!live_->builtin_textures_folder.empty()) {
        std::error_code ec;
        const std::filesystem::path builtin = textures::from_utf8(live_->builtin_textures_folder);
        std::string error;
        if (std::filesystem::exists(builtin / "textures.ini", ec)) builtin_ = textures::Pack::open(builtin, {}, error);
        if (builtin_) std::fprintf(stderr, "[textures] built-in textures: %zu from %s\n", builtin_->size(), textures::utf8(builtin).c_str());
    }
    if (pack_ || builtin_) {
        // An area's images come all at once: most of the processor, behind the game's threads (Loader::run).
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
#if defined(MHF_GLES)
        const unsigned threads = std::clamp(cores / 3u, 1u, 3u);
#else
        const unsigned threads = std::clamp(cores * 2u / 3u, 1u, 8u);
#endif
        loader_ = std::make_unique<textures::Loader>(threads, pack_budget_ / 2u);
    }
    if (pack_) {
        const std::string ini = textures::utf8(pack_->ini());
        std::filesystem::path file;
        if (!live_->texture_use_folder.empty()) {
            std::uint32_t hash = 2166136261u; // FNV-1a: one file for each pack
            for (const char c : ini) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
            char name[32];
            std::snprintf(name, sizeof name, "-%08x.txt", hash);
            file = live_->texture_use_folder / (live_->texture_pack_game + name);
        }
        texture_use_ = std::make_unique<host::TextureUse>(std::move(file), std::to_string(pack_->size()) + ' ' + ini);
        host::disc_reads().listen(true);
    }
    // Dumps take their keys from the pack's options when there is a pack (so edited images fit in it), else from a
    // new pack's: the quick hash, as PPSSPP writes them.
    if (!dump_folder_.empty() && !pack_) {
        std::error_code ec;
        const std::filesystem::path ini = dump_folder_ / "textures.ini";
        if (!std::filesystem::exists(ini, ec)) {
            std::ofstream(ini, std::ios::binary) << "# Textures dumped by MHForever (MHF_TEXTURE_DUMP). Edit the images: their names are\n"
                                                    "# their keys, so the folder is a texture pack as it is.\n"
                                                    "[options]\nversion = 1\nhash = quick\n\n[hashes]\n";
        }
        dump_keys_ = textures::Pack::keys_only();
    }
}

// The facts of the current texture a pack's key is made of.
textures::TextureFacts texture_facts(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info, std::uint16_t max_seen_v) {
    textures::TextureFacts f;
    f.address = info.address;
    f.buffer_width = info.stride;
    f.format = info.format;
    f.width = info.width;
    f.height = info.height;
    f.dimension = static_cast<std::uint16_t>(ge.reg(kTexSize0) & 0x0F0Fu);
    f.max_seen_v = max_seen_v;
    f.clut_format_word = (kClutFormat << 24u) | (ge.reg(kClutFormat) & 0xFFFFFFu);
    f.clut = ge.clut_bytes();
    f.clut_last_bytes = ge.clut_last_bytes();
    f.clut_max_bytes = ge.clut_max_bytes();
    return f;
}

void GlBackend::look_up_pack(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info, CachedTexture &t) {
    t.pending.clear();
    t.pending_files.clear();
    t.pending_generation = ~0ull;
    t.filter = 0;
    t.uv_scale[0] = t.uv_scale[1] = 1.0f;
    textures::Key key;
    std::uint32_t covered_w = info.width, covered_h = info.height;
    const auto memory = [&ge](std::uint32_t address, std::uint32_t size) { return ge.guest_bytes(address, size); };
    const textures::Pack *from = nullptr;
    textures::Match m;
    if (pack_on_ && pack_->key_of(texture_facts(ge, info, t.max_seen_v), memory, key, covered_w, covered_h)) {
        m = pack_->find(key);
        from = pack_.get();
    }
    // The textures MHForever ships, for one the player's pack leaves to the game. Their images are named apart from
    // the pack's, which may use the same file names.
    if ((m.entry == nullptr || m.entry->keeps_original()) && builtin_) {
        textures::Key builtin_key;
        std::uint32_t builtin_w = info.width, builtin_h = info.height;
        if (builtin_->key_of(texture_facts(ge, info, t.max_seen_v), memory, builtin_key, builtin_w, builtin_h)) {
            if (const textures::Match b = builtin_->find(builtin_key); b.entry != nullptr && !b.entry->keeps_original()) {
                m = b;
                key = builtin_key;
                covered_w = builtin_w;
                covered_h = builtin_h;
                from = builtin_.get();
            }
        }
    }
    if (pack_log_ && from != nullptr) {
        std::fprintf(stderr, "[textures] %s %ux%u format %u: %s\n", textures::format_key(key).c_str(), info.width, info.height,
                     info.format, m.entry == nullptr ? "not in the pack" : m.entry->keeps_original() ? "kept" : m.entry->image().c_str());
    }
    if (m.entry == nullptr || m.entry->keeps_original()) {
        ++pack_missed_;
        return;
    }
    t.filter = m.filter == textures::Filter::Nearest ? 1 : m.filter == textures::Filter::Linear ? 2 : 0;
    // A [hashranges] image covers only part of the texture: coordinates reach past it in the same proportion.
    t.uv_scale[0] = static_cast<float>(info.width) / static_cast<float>(std::max(1u, covered_w));
    t.uv_scale[1] = static_cast<float>(info.height) / static_cast<float>(std::max(1u, covered_h));
    t.pending = (from == builtin_.get() ? kBuiltinImage : std::string()) + m.entry->image_id();
    for (const auto &[level, name] : m.entry->levels) t.pending_files.push_back(from->path_of(name));
}

// The cached texture lets go of its texture: its own is deleted (or retired, when a recorded batch may replay with it);
// a pack image's stays with the image.
void GlBackend::release_texture(CachedTexture &t) {
    if (t.texture != 0 && t.shown.empty()) {
        if (interpolate_) retired_textures_.emplace_back(frame_, t.texture);
        else gl_.DeleteTextures(1, &t.texture);
    }
    t.texture = 0;
    t.shown.clear();
    t.mips = false;
}

void GlBackend::use_pack_image(CachedTexture &t, const std::string &name) {
    PackImage &image = pack_images_.at(name);
    if (t.shown != name) release_texture(t);
    t.texture = image.texture;
    t.shown = name;
    t.mips = true;
    image.last_use = frame_;
    ++pack_reused_;
}

// Puts a decoded image on the GPU, with the mip levels it brings.
void GlBackend::make_pack_image(const std::string &name, const textures::Image &image) {
    const auto start = std::chrono::steady_clock::now();
    const GLuint texture = new_texture();
    sent_params_.clear(); // the name may have been another texture's
    gl_.BindTexture(GL_TEXTURE_2D, texture);
    gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (std::size_t level = 0; level < image.levels.size(); ++level) {
        const auto w = static_cast<GLsizei>(std::max(1u, image.width >> level)), h = static_cast<GLsizei>(std::max(1u, image.height >> level));
        const auto &data = image.levels[level];
        if (image.astc) {
            gl_.CompressedTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), kAstc4x4, w, h, 0, static_cast<GLsizei>(data.size()), data.data());
        } else {
            gl_.TexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data.data());
        }
    }
    texture_sizes_[texture] = {static_cast<int>(image.width), static_cast<int>(image.height)};
    // The pack's own mip levels only, as PPSSPP: an image without them is sampled at full size (with anisotropic
    // filtering), sharp at a distance as its author saw it. Packs such as KHD ship a single level. With the player's
    // mipmaps setting (or MHF_TEXTURE_PACK_MIPMAPS=1) the levels are made here instead (softer far away, no shimmer).
    // The built-in images always get them: the HD text is drawn much smaller than its image.
    const bool made = (pack_mips_ || name.starts_with(kBuiltinImage)) && image.levels.size() == 1 && !image.astc;
    if (made) gl_.GenerateMipmap(GL_TEXTURE_2D);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, made ? 1000 : static_cast<GLint>(image.levels.size() - 1));
    const std::size_t bytes = std::size_t(image.width) * image.height * (image.astc ? 1u : 4u) * (made || image.levels.size() > 1 ? 4u : 3u) / 3u;
    pack_images_[name] = PackImage{texture, bytes, frame_};
    pack_bytes_ += bytes;
    ++pack_replaced_;
    textures_changed_ = true;
    pack_upload_time_ += std::chrono::steady_clock::now() - start;
}

// The same, once, and draws the cached texture with it.
void GlBackend::upload_pack_image(CachedTexture &t, const std::string &name, const textures::Image &image) {
    textures_changed_ = true;
    if (pack_images_.count(name) == 0) make_pack_image(name, image);
    use_pack_image(t, name);
    --pack_reused_; // counted as an upload, not a reuse
}

// At every flip: what the game has begun to load since the last one says which images it will draw with. They are decoded and sent
// to the GPU during the loading screen, so that its first picture has them.
void GlBackend::expect_images() {
    const auto reads = host::disc_reads().take();
    if (!pack_on_) {
        expected_images_.clear();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    for (const std::uint32_t sector : reads) {
        for (const std::string &name : texture_use_->reading(sector, now)) {
            if (const auto have = pack_images_.find(name); have != pack_images_.end()) {
                have->second.last_use = frame_; // it stays
                continue;
            }
            if (std::any_of(expected_images_.begin(), expected_images_.end(), [&](const auto &e) { return e.first == name; })) continue;
            std::vector<std::filesystem::path> files;
            for (const std::string &file : textures::files_of(name)) files.push_back(pack_->path_of(file));
            if (!files.empty()) expected_images_.emplace_back(name, std::move(files));
        }
    }
    texture_use_->tick(now);
    std::erase_if(expected_images_, [this](const auto &e) {
        if (pack_images_.count(e.first) != 0) return true; // drawn already
        std::shared_ptr<const textures::Image> image;
        const auto state = loader_->get(e.first, e.second, image, pack_astc(e.first), true);
        if (state == textures::Loader::State::Failed) return true;
        if (state != textures::Loader::State::Ready || pack_upload_time_ >= kPackUploadTime) return false;
        make_pack_image(e.first, *image);
        loader_->forget(e.first);
        return true;
    });
}

// The game's texture as a PNG named by its key, once: with a textures.ini next to them the folder is a pack (named
// images are found without being listed), so editing an image replaces the texture.
void GlBackend::dump_texture(const gpu::Ge &ge, const gpu::Ge::TextureInfo &info, const std::uint32_t *pixels) {
    const textures::Pack *keys = pack_ ? pack_.get() : dump_keys_.get();
    if (keys == nullptr) return;
    textures::Key key;
    std::uint32_t covered_w = 0, covered_h = 0;
    const auto memory = [&ge](std::uint32_t address, std::uint32_t size) { return ge.guest_bytes(address, size); };
    if (!keys->key_of(texture_facts(ge, info, 0), memory, key, covered_w, covered_h)) return;
    const std::string name = textures::format_key(key);
    if (!dumped_.insert(name).second) return;
    std::error_code ec;
    const std::filesystem::path file = dump_folder_ / (name + ".png");
    if (std::filesystem::exists(file, ec)) return; // an image already edited is never written over
    textures::write_png(file, info.width, info.height, pixels);
}

// Every cached texture uploaded again at its next use (the pack was turned on or off).
void GlBackend::drop_textures() {
    submit();
    for (auto &[key, t] : textures_) release_texture(t);
    textures_.clear();
    palettes_.clear();
    for (auto &[name, image] : pack_images_) {
        if (interpolate_) retired_textures_.emplace_back(frame_, image.texture);
        else gl_.DeleteTextures(1, &image.texture);
    }
    pack_images_.clear();
    pack_bytes_ = 0;
    seen_v_ = nullptr;
}

// Pack images go when nothing drew with them for a while, or, past the budget, those drawn least recently (not in this
// flip or the one before); the cached textures drawn with them are made again, as the game's first, when next drawn.
void GlBackend::trim_pack_memory() {
    const bool over = pack_bytes_ > pack_budget_;
    if (!over && (frame_ & 255u) != 0) return;
    for (const auto &[key, t] : textures_) { // an image is in use while a cached texture draws with it
        if (!t.shown.empty()) {
            if (const auto it = pack_images_.find(t.shown); it != pack_images_.end()) it->second.last_use = std::max(it->second.last_use, t.last_use);
        }
    }
    std::vector<std::pair<std::uint64_t, std::string>> by_age;
    for (const auto &[name, image] : pack_images_) {
        if (image.last_use + 600 < frame_ || (over && image.last_use + 1 < frame_)) by_age.emplace_back(image.last_use, name);
    }
    std::sort(by_age.begin(), by_age.end());
    const std::size_t goal = pack_budget_ / 10u * 9u;
    std::set<std::string> gone;
    for (const auto &[use, name] : by_age) {
        if (use + 600 >= frame_ && pack_bytes_ <= goal) break;
        const auto it = pack_images_.find(name);
        pack_bytes_ -= std::min(pack_bytes_, it->second.bytes);
        if (interpolate_) retired_textures_.emplace_back(frame_, it->second.texture);
        else gl_.DeleteTextures(1, &it->second.texture);
        pack_images_.erase(it);
        gone.insert(name);
    }
    if (gone.empty()) return;
    for (auto i = textures_.begin(); i != textures_.end();) {
        if (gone.count(i->second.shown) != 0) i = textures_.erase(i);
        else ++i;
    }
}

GLenum blend_factor(std::uint32_t f, bool source_side, std::uint32_t fixed, bool &uses_constant) {
    switch (f) {
    case 0: return source_side ? GL_DST_COLOR : GL_SRC_COLOR;
    case 1: return source_side ? GL_ONE_MINUS_DST_COLOR : GL_ONE_MINUS_SRC_COLOR;
    case 2: return GL_SRC_ALPHA;
    case 3: return GL_ONE_MINUS_SRC_ALPHA;
    case 4: return GL_DST_ALPHA;
    case 5: return GL_ONE_MINUS_DST_ALPHA;
    case 6: return GL_SRC_ALPHA;           // 2 * src alpha: approximated
    case 7: return GL_ONE_MINUS_SRC_ALPHA; // 1 - 2 * src alpha: approximated
    case 8: return GL_DST_ALPHA;
    case 9: return GL_ONE_MINUS_DST_ALPHA;
    default:
        if ((fixed & 0xFFFFFFu) == 0xFFFFFFu) return GL_ONE;
        if ((fixed & 0xFFFFFFu) == 0) return GL_ZERO;
        uses_constant = true;
        return GL_CONSTANT_COLOR;
    }
}

void GlBackend::apply_state(const gpu::Ge &ge) {
    DrawSetup setup;
    setup.key = state_key_;
    const std::uint32_t fb = ge.reg(kFramebufPtr) & 0x1FFFF0u;
    const std::uint32_t stride = ge.reg(kFramebufWidth) & 0x7FCu;
    const std::uint32_t format = ge.reg(kFramebufPixFormat) & 3u;
    const std::uint32_t sy2 = (ge.reg(kScissor2) >> 10u) & 0x3FFu;
    RenderTarget &rt = target_for(fb, stride == 0 ? 512u : stride, format, sy2 + 1u);
    current_ = &rt;
    rt.last_draw = frame_;
    through_ = (ge.reg(kVertexType) & (1u << 23u)) != 0;
    setup.through = through_;
    setup.target = rt.address;

    // Texture (may blit, so before the target is bound).
    const bool clear = (ge.reg(kClearMode) & 1u) != 0;
    const bool textured = !clear && (ge.reg(kTextureMapEnable) & 1u) != 0;
    tex_width_ = tex_height_ = 1.0f;
    seen_v_ = nullptr; // untextured draws say nothing of the last texture's rows
    tex_mips_ = false;
    tex_filter_ = 0;
    tex_hd_text_ = false;
    tex_holes_ = -1.0f;
    tex_hash_ = 0;
    tex_zone_ = -1;
    if (textured) {
        gl_.ActiveTexture(GL_TEXTURE0);
        setup.texture = texture_for(ge, setup.uv_xform);
        setup.self_sampled = setup.texture == copy_texture_;
        setup.texture_mips = tex_mips_;
        setup.texture_filter = tex_filter_;
        setup.texture_hd_text = tex_hd_text_;
    }
    shadow_texture_holes_ = tex_holes_;
    shadow_texture_hash_ = tex_hash_;
    shadow_texture_zone_ = tex_zone_;
    // The tower's beams of light, in the maps looked at since: the older ones stay as they were.
    bool beam = false;
    if (tex_hash_ == 0x2bd4dc20a8ac9a3bull && shadow_zone_ >= 0) {
        const std::string &map = shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)];
        beam = map.rfind("areas/hunting/tower_1_2/", 0) == 0 || map.rfind("areas/hunting/great_forest/", 0) == 0 || map.rfind("areas/hunting/old_jungle/", 0) == 0;
    }
    setup.haze = textured && (shadow_list_haze_.count(tex_hash_) != 0 || beam);
    setup.tex_hash = textured ? tex_hash_ : 0;
    setup.listed = textured && (shadow_list_air_.count(tex_hash_) != 0 || shadow_list_solid_.count(tex_hash_) != 0 ||
                                shadow_list_cave_.count(tex_hash_) != 0 || shadow_list_haze_.count(tex_hash_) != 0);
    setup.tex_width = tex_width_;
    setup.tex_height = tex_height_;
    setup_ = setup;
    // Projected shadows: the opaque 3D drawn into the screen's target is the scene; when 2D drawing starts over it (the HUD),
    // the shadows are worked out and multiplied into what was drawn so far. Once per picture.
    if (live_->shadow.load(std::memory_order_relaxed) && !clear && rt.width >= 480u && rt.width <= 512u &&
        rt.height >= 272u && rt.height <= 274u) {
        if (!through_) {
            if ((ge.reg(kZTestEnable) & 1u) != 0 && (ge.reg(kZWriteDisable) & 1u) == 0) {
                const auto &p = ge.proj_matrix().m;
                shadow_proj_[0] = p[0], shadow_proj_[1] = p[5], shadow_proj_[2] = p[10], shadow_proj_[3] = p[11],
                shadow_proj_[4] = p[14], shadow_proj_[5] = p[15];
                shadow_vz_[0] = gpu::float24(ge.reg(kViewportZScale));
                shadow_vz_[1] = gpu::float24(ge.reg(kViewportZCenter));
                if ((ge.reg(kFogEnable) & 1u) != 0) {
                    shadow_fog_[0] = gpu::float24(ge.reg(0xCDu));
                    shadow_fog_[1] = gpu::float24(ge.reg(0xCEu));
                    shadow_fog_frame_ = frame_;
                }
                shadow_vp_[0] = gpu::float24(ge.reg(kViewportXScale));
                shadow_vp_[1] = gpu::float24(ge.reg(kViewportYScale));
                shadow_vp_[2] = gpu::float24(ge.reg(kViewportXCenter)) - static_cast<float>(ge.reg(kOffsetX) & 0xFFFFu) / 16.0f;
                shadow_vp_[3] = gpu::float24(ge.reg(kViewportYCenter)) - static_cast<float>(ge.reg(kOffsetY) & 0xFFFFu) / 16.0f;
                shadow_scene_address_ = rt.address;
                shadow_scene_frame_ = frame_;
            }
        } else if (shadow_scene_frame_ == frame_ && shadow_done_frame_ != frame_ && shadow_scene_address_ == rt.address) {
            shadow_done_frame_ = frame_;
            run_shadow(rt);
        }
    }
    // SMAA 1x anti-aliasing: runs once per 3D frame on the 3D -> 2D boundary (after projected shadows, before 2D HUD/text).
    if (!clear && rt.width >= 480u && rt.width <= 512u && rt.height >= 272u && rt.height <= 274u) {
        if (!through_) {
            smaa_scene_address_ = rt.address;
            smaa_scene_frame_ = frame_;
        } else if (live_->smaa.load(std::memory_order_relaxed) && smaa_scene_frame_ == frame_ &&
                   smaa_done_frame_ != frame_ && smaa_scene_address_ == rt.address) {
            smaa_done_frame_ = frame_;
            apply_smaa(rt);
        }
    }
}

void GlBackend::shadow_begin_draw(const gpu::DrawInfo &draw) {
    shadow_draw_ok_ = false;
    if (!live_->shadow.load(std::memory_order_relaxed) || draw.through || draw.clear) return;
    if (shadow_capture_frame_ != frame_) {
        shadow_capture_frame_ = frame_;
        shadow_groups_.clear();
        shadow_draws_.clear();
        shadow_vertices_.clear();
        shadow_sources_.clear();
        shadow_depths_.clear();
        shadow_skipped_ = 0;
        // Only while the side shade will not be worked out again, and with the scenery's shadows kept.
        shadow_left_known_ = 0u;
        shadow_leave_known_ = !shadow_known_.empty() && shadow_seen_built_ && shadow_facing_reusable_ && shadow_facing_age_ < kShadowFacingFlips;
        shadow_light_ok_ = false;
    }
    const bool skinned = ((draw.vertex_type >> 9u) & 3u) != 0;
    const auto same = [&](const ShadowGroup &g) { return g.skinned == skinned && g.world == draw.world && g.view == draw.view; };
    if (shadow_group_ >= shadow_groups_.size() || !same(shadow_groups_[shadow_group_])) {
        std::size_t i = 0;
        while (i < shadow_groups_.size() && !same(shadow_groups_[i])) ++i;
        if (i == shadow_groups_.size()) {
            if (i >= 1024u) return;
            ShadowGroup &g = shadow_groups_.emplace_back();
            g.world = draw.world;
            g.view = draw.view;
            g.skinned = skinned;
            if (i != 0u) {
                const auto &first = shadow_groups_.front().world;
                const float dx = g.world[9] - first[9], dy = g.world[10] - first[10], dz = g.world[11] - first[11];
                g.place = static_cast<std::uint64_t>(std::sqrt(dx * dx + dy * dy + dz * dz) / 16.0f + 0.5f);
            }
            for (int c = 0; c < 3; ++c) {
                const float *m = draw.world.data() + 3 * c;
                const float length = std::max(std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]), 1e-6f);
                for (int k = 0; k < 3; ++k) g.axis[c][k] = m[k] / length;
            }
        }
        shadow_group_ = static_cast<std::uint32_t>(i);
    }
    shadow_draw_vertices_ = draw.vertex_address;
    shadow_draw_vz_[0] = draw.viewport[2];
    shadow_draw_vz_[1] = draw.viewport[5];
    shadow_draw_ok_ = true;
    shadow_first_triangle_ = true;
}

void GlBackend::shadow_capture(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) {
    if (!a.has_world || !b.has_world || !c.has_world) return;
    if (shadow_first_triangle_) {
        shadow_first_triangle_ = false;
        // What is not in the depth (effects, glows) casts nothing, and neither does anything drawn somewhere else.
        if ((ge.reg(kZTestEnable) & 1u) == 0 || (ge.reg(kZWriteDisable) & 1u) != 0 || shadow_vertices_.size() > 7500000u) {
            shadow_draw_ok_ = false;
            ++shadow_skipped_;
            return;
        }
        prepare(ge);
        std::uint64_t known_key = 1469598103934665603ull;
        // Many pieces share their buffer of vertices: the first one read tells them apart. None if the camera cut that corner off.
        for (const std::uint64_t v : {static_cast<std::uint64_t>(shadow_draw_vertices_), static_cast<std::uint64_t>(a.source), shadow_texture_hash_, shadow_groups_[shadow_group_].place}) known_key = (known_key ^ v) * 1099511628211ull;
        if (a.source == 0u) known_key = 0u;
        // One in eight stays: they say where the scenery is now.
        if (shadow_leave_known_ && (known_key >> 40u & 7u) != 0u) {
            const auto found = shadow_known_.find(known_key);
            if (found != shadow_known_.end()) {
                ShadowGroup &g = shadow_groups_[shadow_group_];
                for (int k = 0; k < 3; ++k) {
                    g.low[k] = std::min(g.low[k], found->second.low[k]);
                    g.high[k] = std::max(g.high[k], found->second.high[k]);
                }
                g.triangles += found->second.triangles;
                ++shadow_left_known_;
                shadow_draw_ok_ = false;
                return;
            }
        }
        ShadowDraw d;
        d.known_key = known_key;
        d.group = shadow_group_;
        d.first = static_cast<std::uint32_t>(shadow_vertices_.size() / 5u);
        d.target = setup_.target;
        d.texture = setup_.texture;
        std::copy(setup_.uv_xform, setup_.uv_xform + 4, d.xform);
        // Cut-outs: the map keeps the shape the game's alpha test gives.
        const std::uint32_t tex_func = ge.reg(kTexFunc), wrap = ge.reg(kTexWrap);
        const bool texture_alpha = d.texture != 0 && (tex_func & 0x100u) != 0 && (tex_func & 7u) != 1u;
        if (texture_alpha && (ge.reg(kAlphaTestEnable) & 1u) != 0) {
            const std::uint32_t at = ge.reg(kAlphaTest);
            d.func = static_cast<std::int32_t>(at & 7u);
            d.ref = static_cast<std::int32_t>((at >> 8u) & 0xFFu);
            d.mask = static_cast<std::int32_t>((at >> 16u) & 0xFFu);
        }
        d.clamp_s = (wrap & 1u) != 0 ? 1 : 0;
        d.clamp_t = (wrap & 0x100u) != 0 ? 1 : 0;
        constexpr float min_holes = 0.02f;
        // Plants are tested against a high reference and blended too. Layers of the ground fade with blending alone, and the
        // game leaves a low alpha test on for plain surfaces, so neither of those counts, whatever their texture looks like.
        d.blended = (ge.reg(kAlphaBlendEnable) & 1u) != 0;
        d.fog_color = ge.reg(kFogColor);
        d.paint[0] = ge.reg(kBlendMode);
        d.paint[1] = ge.reg(kBlendFixedA);
        d.paint[2] = ge.reg(kBlendFixedB);
        d.paint[3] = ge.reg(kMaskRgb);
        d.paint[4] = (ge.reg(kAlphaTestEnable) & 1u) != 0 ? ge.reg(kAlphaTest) : 0xFFFFFFFFu;
        d.paint[5] = ge.reg(kTexFunc);
        d.paint[6] = (ge.reg(kTextureMapEnable) & 1u) | (ge.reg(kFogEnable) & 1u) << 1u | (ge.reg(kStencilTestEnable) & 1u) << 2u;
        // Much of the rock is blended too, with a few clear texels along its edges: only a texture that is mostly clear is air.
        d.translucent = d.blended && shadow_texture_holes_ >= 0.25f;
        d.has_holes = shadow_texture_holes_ >= min_holes;
        d.texture_hash = shadow_texture_hash_;
        d.zone = shadow_texture_zone_;
        d.vertices = shadow_draw_vertices_;
        if (shadow_list_air_.count(d.texture_hash) != 0) d.listed = 1;
        else if (shadow_list_solid_.count(d.texture_hash) != 0) d.listed = 2;
        else if (shadow_list_cave_.count(d.texture_hash) != 0) d.listed = 3;
        d.holes = shadow_texture_holes_;
        d.cutout = (d.func == 6 || d.func == 7) && d.ref >= 64 && (ge.reg(kAlphaBlendEnable) & 1u) != 0 &&
                   shadow_texture_holes_ >= min_holes;
        shadow_draws_.push_back(d);
        // The game's light while it draws lit things: a directional light's position registers hold the direction towards
        // it, in the space the world matrix leads to.
        constexpr std::uint32_t light = 0;
        if ((ge.reg(0x17) & 1u) != 0 && (ge.reg(0x18u + light) & 1u) != 0) {
            const std::uint32_t r = 0x63u + 3u * light;
            const float x = gpu::float24(ge.reg(r)), y = gpu::float24(ge.reg(r + 1u)), z = gpu::float24(ge.reg(r + 2u));
            const auto &m = shadow_groups_[shadow_group_].view;
            shadow_light_[0] = m[0] * x + m[3] * y + m[6] * z;
            shadow_light_[1] = m[1] * x + m[4] * y + m[7] * z;
            shadow_light_[2] = m[2] * x + m[5] * y + m[8] * z;
            shadow_light_ok_ = true;
            // Its colours, and the fog's: they tell day from night.
            shadow_light_colours_[0] = ge.reg(0x5Cu);                 // the scene's ambient
            shadow_light_colours_[1] = ge.reg(0x8Fu + 3u * light);    // the light's ambient
            shadow_light_colours_[2] = ge.reg(0x90u + 3u * light);    // and diffuse
            shadow_light_colours_[3] = ge.reg(kFogColor);
        }
    }
    ShadowGroup &g = shadow_groups_[shadow_group_];
    ShadowDraw &draw = shadow_draws_.back();
    const auto &m = g.view;
    const auto &w = g.world;
    for (const gpu::Vertex *p : {&a, &b, &c}) {
        const float *q = p->world;
        const float eye[3] = {m[0] * q[0] + m[3] * q[1] + m[6] * q[2] + m[9], m[1] * q[0] + m[4] * q[1] + m[7] * q[2] + m[10],
                              m[2] * q[0] + m[5] * q[1] + m[8] * q[2] + m[11]};
        const float d[3] = {q[0] - w[9], q[1] - w[10], q[2] - w[11]};
        for (int k = 0; k < 3; ++k) {
            g.eye_low[k] = std::min(g.eye_low[k], eye[k]);
            g.eye_high[k] = std::max(g.eye_high[k], eye[k]);
            const float along = g.axis[k][0] * d[0] + g.axis[k][1] * d[1] + g.axis[k][2] * d[2];
            g.low[k] = std::min(g.low[k], along);
            g.high[k] = std::max(g.high[k], along);
            draw.low[k] = std::min(draw.low[k], along);
            draw.high[k] = std::max(draw.high[k], along);
        }
        for (const float value : {eye[0], eye[1], eye[2], p->u, p->v}) shadow_vertices_.push_back(value);
        draw.fog_low = std::min(draw.fog_low, p->fog);
        draw.fog_high = std::max(draw.fog_high, p->fog);
        draw.alpha_low = std::min(draw.alpha_low, p->a);
        draw.alpha_high = std::max(draw.alpha_high, p->a);
        shadow_depths_.push_back(p->w > 0.0f ? (p->z / p->w * shadow_draw_vz_[0] + shadow_draw_vz_[1]) / 65535.0f : -1.0f);
    }
    g.triangles += 1u;
    draw.count += 3u;
}

bool GlBackend::shadow_setup() {
    if (shadow_tried_) return shadow_ready_;
    shadow_tried_ = true;
    // The maps are made at the chosen quality (0 low 2048, 1 medium 4096, 2 high 8192); run_shadow resizes them on a change.
    shadow_quality_used_ = std::clamp(live_->shadow_quality.load(std::memory_order_relaxed), 0, 2);
    shadow_size_ = 2048 << shadow_quality_used_;
    shadow_map_program_ = compile(kShadowMapVertex, kShadowMapFragment);
    shadow_factor_program_ = compile(kShadowQuadVertex, kShadowFactorFragment);
    shadow_apply_program_ = compile(kShadowQuadVertex, kShadowApplyFragment);
    shadow_facing_program_ = compile(kShadowFacingVertex, kShadowFacingFragment);
    shadow_ready_ = shadow_facing_program_ != 0 && shadow_map_program_ != 0 && shadow_factor_program_ != 0 && shadow_apply_program_ != 0;
    if (shadow_ready_) {
        gl_.ActiveTexture(GL_TEXTURE0);
        for (int i = 0; i < 2; ++i) {
            gl_.GenTextures(1, &shadow_color_[i]);
            gl_.BindTexture(GL_TEXTURE_2D, shadow_color_[i]);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, shadow_size_, shadow_size_, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
            set_texture_params(false, true, true);
            gl_.GenTextures(1, &shadow_depth_[i]);
            gl_.BindTexture(GL_TEXTURE_2D, shadow_depth_[i]);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shadow_size_, shadow_size_, 0, GL_DEPTH_COMPONENT,
                           GL_UNSIGNED_INT, nullptr);
            set_texture_params(false, true, true);
            gl_.GenFramebuffers(1, &shadow_fbo_[i]);
            gl_.BindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_[i]);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shadow_color_[i], 0);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadow_depth_[i], 0);
            if (gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) shadow_ready_ = false;
        }
        gl_.GenTextures(1, &shadow_player_color_);
        gl_.BindTexture(GL_TEXTURE_2D, shadow_player_color_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, kShadowPlayerSize, kShadowPlayerSize, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
        set_texture_params(false, true, true);
        gl_.GenTextures(1, &shadow_player_depth_);
        gl_.BindTexture(GL_TEXTURE_2D, shadow_player_depth_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, kShadowPlayerSize, kShadowPlayerSize, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        set_texture_params(false, true, true);
        gl_.GenFramebuffers(1, &shadow_player_fbo_);
        gl_.BindFramebuffer(GL_FRAMEBUFFER, shadow_player_fbo_);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shadow_player_color_, 0);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadow_player_depth_, 0);
        if (gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) shadow_ready_ = false;
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        gl_.GenVertexArrays(1, &shadow_vao_);
        gl_.GenBuffers(1, &shadow_vbo_);
        gl_.BindVertexArray(shadow_vao_);
        gl_.BindBuffer(GL_ARRAY_BUFFER, shadow_vbo_);
        gl_.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
        gl_.EnableVertexAttribArray(0);
        gl_.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void *>(3 * sizeof(float)));
        gl_.EnableVertexAttribArray(1);
        for (int i = 0; i < 2; ++i) {
            gl_.GenVertexArrays(1, &shadow_facing_vao_[i]);
            gl_.GenBuffers(1, &shadow_facing_vbo_[i]);
            gl_.BindVertexArray(shadow_facing_vao_[i]);
            gl_.BindBuffer(GL_ARRAY_BUFFER, shadow_facing_vbo_[i]);
            gl_.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
            gl_.EnableVertexAttribArray(0);
            gl_.VertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void *>(3 * sizeof(float)));
            gl_.EnableVertexAttribArray(1);
            gl_.VertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void *>(4 * sizeof(float)));
            gl_.EnableVertexAttribArray(2);
        }
        gl_.BindVertexArray(empty_vao_);
    }
    std::fprintf(stderr, "[shadow] %s: map %d, reach %g\n", shadow_ready_ ? "on" : "failed", static_cast<int>(shadow_size_), shadow_reach_);
    return shadow_ready_;
}

void GlBackend::shadow_forget_scenery() {
    shadow_seen_vertices_.clear();
    shadow_seen_ranges_.clear();
    shadow_seen_keys_.clear();
    shadow_seen_anchor_.clear();
    shadow_seen_built_ = false;
    shadow_seen_grew_ = false;
    shadow_seen_doubts_ = 0;
    shadow_known_.clear();
}

void GlBackend::run_shadow(RenderTarget &rt) {
    submit();
    // The size of the maps, when the menu changes it. The kept scenery's map changes too, and is drawn again.
    if (const int quality = live_->shadow_quality.load(std::memory_order_relaxed); quality != shadow_quality_used_ && shadow_ready_) {
        shadow_quality_used_ = quality;
        shadow_size_ = 2048 << std::clamp(quality, 0, 2);
        gl_.ActiveTexture(GL_TEXTURE0);
        const auto resize = [&](GLuint color, GLuint depth) {
            gl_.BindTexture(GL_TEXTURE_2D, color);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, shadow_size_, shadow_size_, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
            gl_.BindTexture(GL_TEXTURE_2D, depth);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shadow_size_, shadow_size_, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        };
        for (int i = 0; i < 2; ++i) resize(shadow_color_[i], shadow_depth_[i]);
        if (shadow_seen_fbo_ != 0) resize(shadow_seen_color_, shadow_seen_depth_);
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        shadow_seen_built_ = false;
    }
    if (shadow_capture_frame_ != frame_ || shadow_draws_.empty() || !shadow_setup() || shadow_vz_[0] == 0.0f) {
        shadow_pass_.valid = false;
        return;
    }
    // The limits go up to the whole map, but past this the scenery would pass for one object and skip every rule made for it.
    const float largest = std::min(live_->shadow_max_object.load(std::memory_order_relaxed), 1000.0f);
    const float largest_piece = std::min(live_->shadow_max_piece.load(std::memory_order_relaxed), 1000.0f);
    bool whole_map = live_->shadow_whole_map.load(std::memory_order_relaxed);
    const auto casts = [&](const ShadowGroup &g) { return g.skinned || g.size() <= largest; };

    // The scenery is the biggest group that is not skinned: its Y axis is the world's up. The hunter is the nearest skinned
    // group: the map is centred on it, so the sharpest shadows are where the player looks.
    const ShadowGroup *stage = nullptr, *hunter = nullptr, *fallback = nullptr;
    float hunter_distance = 1e30f;
    const auto centre_of = [](const ShadowGroup &g, float *out) {
        for (int k = 0; k < 3; ++k) out[k] = 0.5f * (g.eye_low[k] + g.eye_high[k]);
    };
    for (const ShadowGroup &g : shadow_groups_) {
        if (g.triangles == 0) continue;
        if (!g.skinned && (stage == nullptr || g.triangles > stage->triangles)) stage = &g;
        float c[3];
        centre_of(g, c);
        const float distance = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
        // The player's model is the most detailed of the people on screen (monsters are bigger; villagers, even close to the
        // camera, have about half its triangles).
        if (g.skinned && g.size() <= 300.0f && (hunter == nullptr || g.triangles > hunter->triangles)) hunter = &g;
        if (g.skinned && distance < hunter_distance) {
            hunter_distance = distance;
            if (fallback == nullptr || distance <= hunter_distance) fallback = &g;
        }
    }
    if (hunter == nullptr) hunter = fallback; // only something big is around: the nearest
    float center[3] = {0.0f, 0.0f, -shadow_reach_ * 0.5f};
    if (hunter != nullptr) centre_of(*hunter, center);

    // The sun: the game's light, kept above the horizon so that shadows do not stretch across the whole map.
    const auto normalize = [](float *v) {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l < 1e-6f) return false;
        for (int k = 0; k < 3; ++k) v[k] /= l;
        return true;
    };
    const auto cross = [](const float *x, const float *y, float *out) {
        out[0] = x[1] * y[2] - x[2] * y[1];
        out[1] = x[2] * y[0] - x[0] * y[2];
        out[2] = x[0] * y[1] - x[1] * y[0];
    };
    float up_axis[3] = {0.0f, 1.0f, 0.0f};
    if (stage != nullptr) {
        const auto &v = stage->view;
        const float *a = stage->axis[1];
        up_axis[0] = v[0] * a[0] + v[3] * a[1] + v[6] * a[2];
        up_axis[1] = v[1] * a[0] + v[4] * a[1] + v[7] * a[2];
        up_axis[2] = v[2] * a[0] + v[5] * a[1] + v[8] * a[2];
        normalize(up_axis);
    }
    float dir[3] = {up_axis[0] * 0.8f + 0.6f, up_axis[1] * 0.8f, up_axis[2] * 0.8f};
    if (shadow_light_ok_) std::copy(shadow_light_, shadow_light_ + 3, dir);
    if (!normalize(dir)) return;
    // Night: the fog goes dark on the hunting grounds. Indoors in the village it is dark too, by day as well.
    if (shadow_light_ok_ && shadow_zone_ >= 0) {
        const std::uint32_t fog = shadow_light_colours_[3];
        const bool dark_fog = std::max({fog & 0xFFu, fog >> 8u & 0xFFu, fog >> 16u & 0xFFu}) <= 0x44u;
        const std::string &zone_name = shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)];
        // Closed zones have the same fog by day and by night: the time stays what it was in the zone before.
        const bool says_nothing = zone_name == "areas/hunting/desert/area4" || zone_name == "areas/hunting/desert/area6" || zone_name == "areas/hunting/desert/area10" || zone_name == "areas/hunting/jungle/area6" || zone_name == "areas/hunting/jungle/area7" || zone_name == "areas/hunting/jungle/area8" || zone_name == "areas/hunting/jungle/area9";
        // A new zone's fog comes a moment before the zone is known, while the old one is still named: it has to last.
        const bool hunting = zone_name.rfind("areas/hunting/", 0) == 0;
        const bool camp = zone_name.size() >= 5u && zone_name.compare(zone_name.size() - 5u, 5u, "/base") == 0;
        if (!hunting) shadow_night_settled_ = false;
        const bool night_now = dark_fog && hunting;
        shadow_night_pictures_ = !says_nothing && !(shadow_night_settled_ && !camp) && night_now != shadow_night_ ? shadow_night_pictures_ + 1 : 0;
        if (shadow_night_pictures_ >= 60) {
            shadow_night_ = night_now;
            shadow_night_pictures_ = 0;
        }
        // The camp's fog says for the whole map; elsewhere only until the camp has been seen, as when a hunt starts away from it.
        if (camp && shadow_night_pictures_ == 0) shadow_night_settled_ = true;
    }
    // The zones where the game's own light stands straight up: a bearing of their own, in the scenery's frame.
    if (stage != nullptr) {
        const auto &v = stage->view;
        const float *c = stage->axis[2];
        const float south[3] = {v[0] * c[0] + v[3] * c[1] + v[6] * c[2], v[1] * c[0] + v[4] * c[1] + v[7] * c[2], v[2] * c[0] + v[5] * c[1] + v[8] * c[2]};
        // The fortress's zone 6, the old swamp's zones 5 and 10 (its zone 6 is taken for 10) and most of the old volcano: the game's light
        // stands straight up, or straight down, its bearing shakes from picture to picture and the map with it. A bearing of their own
        // there, a hair off straight up, that holds still.
        static constexpr const char *kStraightUp[] = {"areas/hunting/fortress/area6",    "areas/hunting/old_swamp/area5",
                                                      "areas/hunting/old_swamp/area10",  "areas/hunting/old_volcano/base",
                                                      "areas/hunting/old_volcano/area1", "areas/hunting/old_volcano/area3",
                                                      "areas/hunting/old_volcano/area4", "areas/hunting/old_volcano/area5",
                                                      "areas/hunting/old_volcano/area8"};
        if (shadow_zone_ >= 0 && std::find(std::begin(kStraightUp), std::end(kStraightUp), shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)]) != std::end(kStraightUp)) {
            const float along = south[0] * up_axis[0] + south[1] * up_axis[1] + south[2] * up_axis[2];
            float flat[3] = {south[0] - along * up_axis[0], south[1] - along * up_axis[1], south[2] - along * up_axis[2]};
            if (normalize(flat)) {
                const float lift = std::sin(89.0f * 0.0174533f), across = std::cos(89.0f * 0.0174533f);
                for (int k = 0; k < 3; ++k) dir[k] = flat[k] * across + up_axis[k] * lift;
            }
        }
    }
    const float height = dir[0] * up_axis[0] + dir[1] * up_axis[1] + dir[2] * up_axis[2];
    // What the game's list says for the zone: the sun's height and turn, and how dark.
    float sun_height = -1.0f;
    float zone_darkness = -1.0f;
    float sun_turn = 0.0f;
    if (shadow_zone_ >= 0) {
        const std::string zone = (shadow_night_ ? "night:" : "") + shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)];
        for (const auto &[name, sun] : live_->shadow_zone_suns) {
            if (name != zone) continue;
            sun_height = sun[0];
            zone_darkness = sun[1];
            sun_turn = sun[2];
        }
    }
    // A height asked for is taken as it is, low or high. Otherwise the game's, kept from lying too low.
    const bool sun_placed = sun_height >= 0.0f;
    const float lowest = std::sin((sun_placed ? sun_height : shadow_min_elevation_) * 0.0174533f);
    if (sun_placed || height < lowest) {
        float flat[3] = {dir[0] - height * up_axis[0], dir[1] - height * up_axis[1], dir[2] - height * up_axis[2]};
        if (normalize(flat)) {
            const float across = std::sqrt(1.0f - lowest * lowest);
            for (int k = 0; k < 3; ++k) dir[k] = flat[k] * across + up_axis[k] * lowest;
        } else {
            std::copy(up_axis, up_axis + 3, dir);
        }
    }
    // Around the world's up: its height stays.
    if (sun_turn > 0.0f) {
        const float angle = sun_turn * 0.0174533f, c = std::cos(angle), s = std::sin(angle);
        const float along = dir[0] * up_axis[0] + dir[1] * up_axis[1] + dir[2] * up_axis[2];
        float side[3];
        cross(up_axis, dir, side);
        for (int k = 0; k < 3; ++k) dir[k] = dir[k] * c + side[k] * s + up_axis[k] * along * (1.0f - c);
        normalize(dir);
    }
    // The map's axes follow the world (its up and the sun), not the camera, so that shadows do not swim when the camera turns.
    float right[3], up[3];
    cross(up_axis, dir, right);
    if (!normalize(right)) {
        const float helper[3] = {std::fabs(dir[1]) < 0.9f ? 0.0f : 1.0f, std::fabs(dir[1]) < 0.9f ? 1.0f : 0.0f, 0.0f};
        cross(helper, dir, right);
        normalize(right);
    }
    cross(dir, right, up);
    // On whole texels of the map, so that shadows of still objects do not swim while the hunter walks.
    const float texel = 2.0f * shadow_reach_ / static_cast<float>(shadow_size_);
    float along_right = 0.0f, along_up = 0.0f, along_dir = 0.0f, world_right = 0.0f, world_up = 0.0f;
    float world_origin[3] = {};
    if (stage != nullptr) { // the point of the world that stays put: the grid of texels hangs from it
        const auto &v = stage->view;
        const auto &w = stage->world;
        for (int k = 0; k < 3; ++k) world_origin[k] = v[k] * w[9] + v[3 + k] * w[10] + v[6 + k] * w[11] + v[9 + k];
    }
    for (int k = 0; k < 3; ++k) {
        along_right += center[k] * right[k];
        along_up += center[k] * up[k];
        along_dir += center[k] * dir[k];
        world_right += world_origin[k] * right[k];
        world_up += world_origin[k] * up[k];
    }
    along_right = std::floor((along_right - world_right) / texel) * texel + world_right;
    along_up = std::floor((along_up - world_up) / texel) * texel + world_up;
    for (int k = 0; k < 3; ++k) center[k] = right[k] * along_right + up[k] * along_up + dir[k] * along_dir;

    // Plants and trees are often drawn with the scenery's own matrix, so the scenery's group is looked at piece by piece.
    // A solid draw counts when it is small and slender (a trunk, a post): the terrain is cut into small draws too, but those
    // are wide. A cut-out counts
    // triangle by triangle, because one draw can hold the plants of a whole area; huge or lying ones are overlays on the ground.
    // The sky and the backdrops are huge objects of very few triangles (measured: 40 to 480 over 65000 to 98000 units, when the
    // terrain has about 9000), so they neither cast nor shade. The mountains far around the map stay out of the map of shadows:
    // nothing farther from the hunter than the map is wide casts.
    const auto backdrop = [](const ShadowGroup &g) {
        return !g.skinned && g.size() > 5000.0f && static_cast<float>(g.triangles) < 0.02f * g.size();
    };
    // A draw that encloses the camera is a shell of the sky or of the air (a sandstorm): it does not depend on how many triangles
    // it has. The same goes for a single huge draw of very few triangles.
    const auto shell_by_shape = [&](const ShadowDraw &d) {
        if (d.size() <= 5000.0f) return false;
        if (static_cast<float>(d.count / 3u) < 0.01f * d.size()) return true;
        const float *x = shadow_vertices_.data() + static_cast<std::size_t>(d.first) * 5u;
        float low[3] = {x[0], x[1], x[2]}, high[3] = {x[0], x[1], x[2]};
        for (std::uint32_t v = 1; v < d.count; ++v) {
            const float *p = x + static_cast<std::size_t>(v) * 5u;
            for (int k = 0; k < 3; ++k) {
                low[k] = std::min(low[k], p[k]);
                high[k] = std::max(high[k], p[k]);
            }
        }
        return low[0] < 0.0f && high[0] > 0.0f && low[1] < 0.0f && high[1] > 0.0f && low[2] < 0.0f && high[2] > 0.0f;
    };
    // Mist and fog in the air: what the game's list names, and textures that are mostly clear. Rock can be a single opaque
    // triangle too, so no shape tells them apart.
    // Zones 6 and 8 of the volcano: what only adds light is mist, however opaque it comes near as it drifts, or the glow in the
    // sky around the peak, cut into pieces that do not look like a shell.
    const bool adding_light_is_air = shadow_zone_ >= 0 && (shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area6" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area8");
    // The jungle's camp: the mountain over its waterfall is drawn blended and tall, and the waterfall's water fades to nothing at
    // its edges. Air there: they neither cast nor take the shade. Not what adds light over the ground.
    if (shadow_zone_ >= 0 && shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/jungle/base") {
        for (ShadowDraw &d : shadow_draws_) {
            if (d.listed == 0 && d.blended && !d.cutout && !shadow_groups_[d.group].skinned && d.paint[0] != 0xA2u &&
                (d.height() >= 1500.0f || d.alpha_low < 16.0f)) {
                d.listed = 1;
            }
        }
    }
    const auto air = [adding_light_is_air](const ShadowDraw &d) {
        if (d.listed == 1 || (adding_light_is_air && d.paint[0] == 0xA2u)) return true;
        // Fading out along their own vertices is what shapes floating in the air do; rock stays opaque. Leaves are left to their cut-outs.
        const bool fades = d.blended && !d.cutout && d.holes >= 0.02f && d.alpha_low < 200.0f;
        // See-through all over, like the haze some maps hang right in front of the camera.
        const bool thin = d.blended && !d.cutout && d.alpha_high < 200.0f;
        return d.listed < 2 && (d.translucent || fades || thin);
    };
    // Zone 6 of the fortress: its sheets of mist in the air write their depth where they are clear, and the mountain seen through
    // them lost its shade. What is air there is drawn without depth from the next picture on, for as long as the zone lasts.
    if (shadow_air_zone_ != shadow_zone_) {
        shadow_air_textures_.clear();
        shadow_air_zone_ = shadow_zone_;
    }
    if (shadow_zone_ >= 0 && shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/fortress/area6") {
        for (const ShadowDraw &d : shadow_draws_) {
            if (d.count != 0 && d.blended && d.texture_hash != 0 && !shadow_groups_[d.group].skinned && air(d)) shadow_air_textures_.insert(d.texture_hash);
        }
    }
    // The ground: flat pieces overlap a little, with thin upright strips along their seams, and each would cast a thin line on
    // the next. So what lies low and is flat or a strip does not cast. High up the same shapes are ledges and tops of rock,
    // which must, or their shadows have holes. Low means up to a little above the hunter's feet.
    const auto height_of = [&](const float *p) { return p[0] * up_axis[0] + p[1] * up_axis[1] + p[2] * up_axis[2]; };
    float feet = height_of(center) - 200.0f;
    if (hunter != nullptr) {
        feet = 1e30f;
        for (int c = 0; c < 8; ++c) {
            const float corner[3] = {(c & 1) != 0 ? hunter->eye_low[0] : hunter->eye_high[0], (c & 2) != 0 ? hunter->eye_low[1] : hunter->eye_high[1],
                                     (c & 4) != 0 ? hunter->eye_low[2] : hunter->eye_high[2]};
            feet = std::min(feet, height_of(corner));
        }
    }
    // Fixed for the whole zone, as a height in the world: following the hunter, the same walls would change sides as he walks up
    // and down a slope, and buildings would change shade.
    if (shadow_zone_ >= 0) {
        const float origin_height = height_of(world_origin);
        // Zone 2 of the snowy mountains has two floors far apart: walking up to the other, its ground is taken again (and what
        // was kept of the scenery, measured from the old one, goes). A slope never comes near that much.
        const bool two_floors = shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/snowy_mountains/area2";
        const bool other_floor = two_floors && shadow_floor_zone_ == shadow_zone_ && hunter != nullptr &&
                                 std::fabs(feet - origin_height - shadow_floor_) > 500.0f;
        if (shadow_floor_zone_ != shadow_zone_ || other_floor) {
            if (other_floor) shadow_forget_scenery();
            shadow_floor_zone_ = shadow_zone_;
            shadow_floor_ = feet - origin_height;
        }
        feet = shadow_floor_ + origin_height;
    }
    // The sky is cut into pieces, and those too small to look like a shell have the texture of the ones that do. High up, that
    // says what they are: a single triangle of sky over a cave is otherwise just like one of rock.
    std::unordered_set<std::uint64_t> sky_textures;
    for (const ShadowDraw &d : shadow_draws_) {
        if (d.count != 0 && d.listed != 2 && !shadow_groups_[d.group].skinned && shell_by_shape(d)) sky_textures.insert(d.texture_hash);
    }
    // The painted background: where the scenery has fog, the game leaves it out here, the distance being in the picture already.
    // Water goes without too, but it is drawn with another alpha test. Pieces of the background match what is around them, and
    // only a shadow would give them away.
    std::uint32_t with_fog = 0u, without_fog = 0u;
    for (const ShadowDraw &d : shadow_draws_) {
        if (d.count == 0 || shadow_groups_[d.group].skinned) continue;
        ((d.paint[6] & 2u) != 0 ? with_fog : without_fog) += d.count / 3u;
    }
    const bool scenery_has_fog = with_fog > 4u * without_fog;
    const bool desert_walls = shadow_zone_ >= 0 && (shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area3" ||
                                                                     shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area7" ||
                                                                     shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area9");
    // The jungle's zone 7, by day and by night: its white walls.
    const bool jungle_walls = shadow_zone_ >= 0 && shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/jungle/area7";
    const bool walls_look_like_sky = desert_walls || jungle_walls || (shadow_zone_ >= 0 && (shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area3" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/tower_1_2/area1" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/old_jungle/area8" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area4" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area5" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area6" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/forestandhills/area6" ||
                                                           shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/fortress/area6"));
    const bool air_reaches_ground = shadow_zone_ >= 0 && (shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/jungle/area8" ||
                                                          shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/old_jungle/area7" ||
                                                          shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area8");
    const auto background = [&](const ShadowDraw &d) {
        if (!scenery_has_fog || (d.paint[6] & 3u) != 1u || (d.paint[4] & 0xFFFFu) != 0x8007u || d.listed == 2 || d.size() < 500.0f || shadow_groups_[d.group].skinned) return false;
        // The bed of the sea goes without fog as well, and that lies under the hunter's feet.
        for (std::uint32_t v = d.first; v < d.first + d.count; ++v) {
            if (height_of(shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u) >= feet) return true;
        }
        return false;
    };
    const auto shell = [&](const ShadowDraw &d) {
        if (walls_look_like_sky) return false; // walls, however big: they take the sun as any other
        if (shell_by_shape(d) || background(d)) return true;
        if (d.listed == 2 || sky_textures.count(d.texture_hash) == 0) return false;
        for (std::uint32_t v = d.first; v < d.first + d.count; ++v) {
            if (height_of(shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u) < feet + 1000.0f) return false;
        }
        return true;
    };
    const auto strip_or_flat = [&](const float *t) { // 0: neither, 1: a seam, 2: lying flat
        const float e0[3] = {t[5] - t[0], t[6] - t[1], t[7] - t[2]}, e1[3] = {t[10] - t[0], t[11] - t[1], t[12] - t[2]};
        float n[3];
        cross(e0, e1, n);
        const float twice_area = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!normalize(n)) return 0;
        const float upright = std::fabs(n[0] * up_axis[0] + n[1] * up_axis[1] + n[2] * up_axis[2]);
        if (upright > 0.85f) return 2;
        float longest = 0.0f;
        for (int i = 0; i < 3; ++i) {
            const float *p = t + 5 * i, *q = t + 5 * ((i + 1) % 3);
            longest = std::max(longest, (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]));
        }
        // A seam is thin whichever way it lies: measured across, not by how much it rises, which a row of a low wall shares. Or
        // long for how thin it is, like the strips along the sand: those of a wall are nowhere near that stretched.
        const float length = std::max(std::sqrt(longest), 1.0f), across = twice_area / length;
        return upright < 0.5f && (across < 40.0f || across < 0.12f * length) ? 1 : 0;
    };
    // The map's hidden walls: upright sheets that go down under the sand, seen only where the ground cuts them. Shading one would
    // draw a line along that cut. Rock stands on the ground: these reach well below the hunter's feet.
    // Only zones 2, 5 and 7 of the desert and zone 2 of the snowy mountains have them. Elsewhere a low upright wall seen from above is a cliff (the forest and hills' zone 6
    // has white ones), and takes the side shade.
    const bool buried_walls_here = shadow_zone_ >= 0 && (shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area2" ||
                                                         shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area5" ||
                                                         shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area7" ||
                                                         shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/snowy_mountains/area2");
    const auto buried_wall = [&](const float *t) {
        if (!buried_walls_here) return false;
        const float e0[3] = {t[5] - t[0], t[6] - t[1], t[7] - t[2]}, e1[3] = {t[10] - t[0], t[11] - t[1], t[12] - t[2]};
        float n[3];
        cross(e0, e1, n);
        return normalize(n) && std::fabs(n[0] * up_axis[0] + n[1] * up_axis[1] + n[2] * up_axis[2]) < 0.35f &&
               std::max({height_of(t), height_of(t + 5), height_of(t + 10)}) < feet + 400.0f &&
               std::min({height_of(t), height_of(t + 5), height_of(t + 10)}) < feet - 150.0f;
    };
    // Sand and gentle slopes low down: the game's own shading stays, and layers of ground over them would cut any shade drawn here.
    const auto low_ground = [&](const float *t) {
        return std::max({height_of(t), height_of(t + 5), height_of(t + 10)}) < feet + 400.0f;
    };
    const float cast_limit = 18000.0f; // a fixed distance: the backdrops around the map begin about here
    const auto near_enough = [&](const ShadowDraw &d) {
        const float *x = shadow_vertices_.data() + static_cast<std::size_t>(d.first) * 5u;
        float low[3] = {x[0], x[1], x[2]}, high[3] = {x[0], x[1], x[2]};
        for (std::uint32_t v = 1; v < d.count; ++v) {
            const float *p = x + static_cast<std::size_t>(v) * 5u;
            for (int k = 0; k < 3; ++k) {
                low[k] = std::min(low[k], p[k]);
                high[k] = std::max(high[k], p[k]);
            }
        }
        float gap = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float g = std::max({low[k] - center[k], center[k] - high[k], 0.0f});
            gap += g * g;
        }
        return gap <= cast_limit * cast_limit;
    };
    // Inside a cave the sun does not count, and only objects cast. The game's list of textures says where that is.
    bool cave_textures = false;
    for (const ShadowDraw &d : shadow_draws_) cave_textures = cave_textures || (d.listed == 3 && d.count != 0 && d.target == rt.address);
    const auto scene_now = std::chrono::steady_clock::now();
    const bool after_a_pause = scene_now - shadow_last_scene_ > std::chrono::milliseconds(150);
    shadow_last_scene_ = scene_now;
    if (after_a_pause) {
        blob_corners_.clear(); // a load: the texture where the round shadows are may be another map's now
        shadow_piece_sides_.clear(); // and the walls' sides start again, once the camera has settled
        shadow_piece_sides_since_ = frame_;
    }
    // Where the game is: the zone with the largest share of its own textures on the screen, once that has held for a while. Not
    // the one with the most triangles: a zone with few textures of its own loses to a neighbour it shares its pieces with.
    shadow_zone_seen_.clear();
    for (const ShadowDraw &d : shadow_draws_) {
        if (d.zone >= 0 && d.target == rt.address) shadow_zone_seen_.emplace_back(d.zone, d.texture_hash);
    }
    std::sort(shadow_zone_seen_.begin(), shadow_zone_seen_.end());
    shadow_zone_seen_.erase(std::unique(shadow_zone_seen_.begin(), shadow_zone_seen_.end()), shadow_zone_seen_.end());
    shadow_zone_triangles_.assign(shadow_zone_names_.size(), 0u);
    for (const auto &[zone, hash] : shadow_zone_seen_) ++shadow_zone_triangles_[static_cast<std::size_t>(zone)];
    // A map's "base" folder may also hold what its zones share, so it only counts when nothing of a numbered zone is on the screen.
    int zone_now = -1;
    float zone_share = 0.0f;
    for (int pass = 0; pass < 2 && zone_now < 0; ++pass) {
        for (std::size_t i = 0; i < shadow_zone_triangles_.size(); ++i) {
            const std::string &name = shadow_zone_names_[i];
            const bool base = name.size() > 5u && name.compare(name.size() - 5u, 5u, "/base") == 0;
            if (base != (pass == 1) || shadow_zone_triangles_[i] == 0u) continue;
            const float share = static_cast<float>(shadow_zone_triangles_[i]) / static_cast<float>(std::max(1, shadow_zone_totals_[i]));
            if (share > zone_share) {
                zone_share = share;
                zone_now = static_cast<int>(i);
            }
        }
    }
    // The camps' textures show in the zones around them, so a numbered zone comes first. Not a stray texture of another map, though:
    // the jungle's camp, with 23 of its 25, shows 2 of the desert's zone 1.
    if (zone_now >= 0 && zone_share < 0.3f) {
        for (std::size_t i = 0; i < shadow_zone_triangles_.size(); ++i) {
            const std::string &name = shadow_zone_names_[i];
            const bool base = name.size() > 5u && name.compare(name.size() - 5u, 5u, "/base") == 0;
            const float share = static_cast<float>(shadow_zone_triangles_[i]) / static_cast<float>(std::max(1, shadow_zone_totals_[i]));
            if (base && share >= 0.5f && share > zone_share) {
                zone_share = share;
                zone_now = static_cast<int>(i);
            }
        }
    }
    // Caves of one map share textures, and the pack keeps those with one of them, so a zone can look like a poor match for another:
    // the swamp's zone 7 shows 9 of 14 of zone 3's. It does show a good part of its own, though, which zone 3 itself never does.
    if (zone_now >= 0 && zone_share < 0.8f && shadow_zone_names_[static_cast<std::size_t>(zone_now)].find("/hunting/") != std::string::npos) {
        const std::string &best = shadow_zone_names_[static_cast<std::size_t>(zone_now)];
        const std::string map = best.substr(0, best.rfind('/') + 1u);
        float rival_share = 0.0f;
        int rival = -1;
        for (std::size_t i = 0; i < shadow_zone_triangles_.size(); ++i) {
            const std::string &name = shadow_zone_names_[i];
            if (static_cast<int>(i) == zone_now || name.compare(0, map.size(), map) != 0 || name.find("/base") != std::string::npos) continue;
            const float share = static_cast<float>(shadow_zone_triangles_[i]) / static_cast<float>(std::max(1, shadow_zone_totals_[i]));
            // Only a zone much smaller than the winner: those are the ones the pack left with few textures of their own.
            if (shadow_zone_triangles_[i] >= 2u && share >= 0.4f && share > rival_share &&
                2 * shadow_zone_totals_[i] <= shadow_zone_totals_[static_cast<std::size_t>(zone_now)]) {
                rival_share = share;
                rival = static_cast<int>(i);
            }
        }
        if (rival >= 0) {
            zone_now = rival;
            zone_share = rival_share;
        }
    }
    if (zone_now == shadow_zone_) {
        shadow_zone_votes_ = 0;
    } else if (zone_now >= 0) {
        shadow_zone_votes_ = zone_now == shadow_zone_next_ ? shadow_zone_votes_ + 1 : 1;
        shadow_zone_next_ = zone_now;
        // Zones load behind a moment with no 3D at all: what comes after it is a new zone, and showing the old one's shadows
        // until it is sure would flash. While the game plays on, it has to hold for a while.
        if (shadow_zone_votes_ >= 15 || after_a_pause) {
            blob_corners_.clear(); // each map has its own texture where the round shadows are
            shadow_zone_ = zone_now;
            shadow_zone_votes_ = 0;
        }
    }
    if (shadow_zone_ >= 0) {
        const auto &caves = live_->shadow_cave_zones;
        if (std::find(caves.begin(), caves.end(), shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)]) != caves.end()) cave_textures = true;
    }
    // The size limits follow: nothing but characters and monsters in a cave, everything out of one.
    const bool treat_as_cave = cave_textures;
    if (const bool in_cave = treat_as_cave; in_cave != shadow_sliders_in_cave_) {
        shadow_sliders_in_cave_ = in_cave;
        live_->shadow_max_object = in_cave ? 30.0f : 39450.0f;
        live_->shadow_max_piece = in_cave ? 0.0f : 39450.0f;
    }
    if (treat_as_cave) whole_map = false;
    shadow_ranges_.clear();
    const auto triangle_casts = [&](const float *t, bool listed) {
        float e[3][3], longest = 0.0f;
        for (int i = 0; i < 3; ++i) {
            const float *p = t + 5 * i, *q = t + 5 * ((i + 1) % 3);
            for (int k = 0; k < 3; ++k) e[i][k] = q[k] - p[k];
            longest = std::max(longest, e[i][0] * e[i][0] + e[i][1] * e[i][1] + e[i][2] * e[i][2]);
        }
        if (std::sqrt(longest) > largest) return false;
        float n[3];
        cross(e[0], e[1], n);
        // Lying flat is an overlay on the ground, unless the list says otherwise (leaves that float, like lily pads).
        return listed || !normalize(n) || std::fabs(n[0] * up_axis[0] + n[1] * up_axis[1] + n[2] * up_axis[2]) < 0.95f;
    };
    // Zones 4, 5 and 6 of the swamp: their lily pads lie flat, and their texture does not stay the same from one game to the next.
    bool lily_pads_float = false;
    if (shadow_zone_ >= 0) {
        const std::string &zone_name = shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)];
        lily_pads_float = zone_name == "areas/hunting/swamp/area4" || zone_name == "areas/hunting/swamp/area5" || zone_name == "areas/hunting/swamp/area6";
    }
    // The jungle's camp: its waterfall is see-through water fading to nothing at its edges, and it cast as if it were rock.
    const bool water_fades = shadow_zone_ >= 0 && shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/jungle/base";
    for (std::uint32_t i = 0; i < shadow_draws_.size(); ++i) {
        const ShadowDraw &d = shadow_draws_[i];
        if (d.count == 0 || d.target != rt.address) continue;
        // However small: nothing in the air casts. Cut-outs count as air by how clear they are, as leaves do, and those must.
        if (air(d) && !shadow_groups_[d.group].skinned && (!d.cutout || d.listed == 1)) continue;
        if (water_fades && d.blended && d.alpha_low < 16.0f && !shadow_groups_[d.group].skinned) continue;
        if (!whole_map) {
            // Characters and what the hunter carries, and nothing else: no plants, no objects.
            const ShadowGroup &g = shadow_groups_[d.group];
            bool carried = false;
            if (hunter != nullptr && !g.skinned && !d.cutout && g.size() <= 400.0f) {
                float a[3], b[3];
                centre_of(*hunter, a);
                centre_of(g, b);
                const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
                carried = dx * dx + dy * dy + dz * dz < 350.0f * 350.0f;
            }
            if (g.skinned || carried) shadow_ranges_.push_back({i, d.first, d.count});
            continue;
        }
        if (!d.cutout) {
            // Blended draws that stand up are scenery fading into the distance; flat ones are layers over the ground.
            const ShadowGroup &g = shadow_groups_[d.group];
            if (g.skinned || casts(g)) {
                shadow_ranges_.push_back({i, d.first, d.count});
            } else if (!backdrop(g) && !air(d) && !shell(d) && near_enough(d)) {
                const std::uint32_t start = static_cast<std::uint32_t>(shadow_vertices_.size() / 5u);
                for (std::uint32_t v = 0; v + 3u <= d.count; v += 3u) {
                    const std::size_t at = (static_cast<std::size_t>(d.first) + v) * 5u;
                    const float *t = shadow_vertices_.data() + at;
                    // Flat pieces and strips of ground, which overlap, would cast along their seams.
                    // Rock the game's list names is never ground, however low and flat. And what stands up, as a trunk's sides do, is
                    // no seam: those run along the ground.
                    if (d.listed != 2 && low_ground(t) && strip_or_flat(t) != 0 && !(d.size() <= largest_piece && d.height() >= 1.5f * d.width())) continue;
                    shadow_vertices_.resize(shadow_vertices_.size() + 15u);
                    std::copy_n(shadow_vertices_.begin() + static_cast<std::ptrdiff_t>(at), 15, shadow_vertices_.end() - 15);
                }
                const std::uint32_t added = static_cast<std::uint32_t>(shadow_vertices_.size() / 5u) - start;
                if (added != 0) shadow_ranges_.push_back({i, start, added});
            }
        } else if (casts(shadow_groups_[d.group]) || (!d.cutout && d.size() <= largest_piece && d.height() >= 1.5f * d.width())) {
            shadow_ranges_.push_back({i, d.first, d.count});
        } else if (d.cutout) {
            // The triangles that pass go after the picture's own vertices.
            const std::uint32_t start = static_cast<std::uint32_t>(shadow_vertices_.size() / 5u);
            for (std::uint32_t v = 0; v + 3u <= d.count; v += 3u) {
                const std::size_t at = (static_cast<std::size_t>(d.first) + v) * 5u;
                if (!triangle_casts(shadow_vertices_.data() + at, d.listed == 2 || lily_pads_float)) continue;
                shadow_vertices_.resize(shadow_vertices_.size() + 15u);
                std::copy_n(shadow_vertices_.begin() + static_cast<std::ptrdiff_t>(at), 15, shadow_vertices_.end() - 15);
            }
            const std::uint32_t added = static_cast<std::uint32_t>(shadow_vertices_.size() / 5u) - start;
            if (added != 0) shadow_ranges_.push_back({i, start, added});
        }
    }

    // The surfaces turned away from the sun, from the triangles the camera sees: each normal is turned towards the camera, and
    // points the triangles share average theirs, so that the shade follows the shape instead of showing every face.
    // Working this out is slow and what it finds hardly changes: for a few flips the same triangles just move with the camera.
    const auto four_by_four = [](const std::array<float, 12> &m) {
        return interpolation::Matrix{m[0], m[1], m[2], 0.0f, m[3], m[4], m[5], 0.0f, m[6], m[7], m[8], 0.0f, m[9], m[10], m[11], 1.0f};
    };
    const interpolation::Matrix stage_eye = stage != nullptr ? interpolation::multiply(four_by_four(stage->view), four_by_four(stage->world)) : interpolation::Matrix{};
    float facing_motion[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    bool facing_reused = false;
    interpolation::Matrix facing_inverse{};
    // Never another zone's: kept on into the next, the last zone's side shade lay over the new one until it was worked out
    // again (the farm coming from the village, its rocks shaded one way and then the other).
    if (after_a_pause || shadow_facing_zone_ != shadow_zone_) shadow_facing_reusable_ = false;
    if (whole_map && stage != nullptr && shadow_facing_reusable_ && shadow_facing_age_ < kShadowFacingFlips && interpolation::affine_inverse(shadow_facing_eye_, facing_inverse)) {
        const interpolation::Matrix m = interpolation::multiply(stage_eye, facing_inverse);
        const float moved = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
        float turned = 0.0f;
        for (std::size_t k = 0; k < 3; ++k) turned += (m[k] * shadow_facing_dir_[0] + m[4 + k] * shadow_facing_dir_[1] + m[8 + k] * shadow_facing_dir_[2]) * dir[k];
        // Which side of a piece is out was told partly by where the camera stood: once it has gone elsewhere (down a slope and
        // back up), the kept shade would sit on the wrong side of roofs for the seconds the buffer lasts.
        const float scale = std::max(std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]), 1e-6f);
        // And worked out again as soon as the moment after a zone came is over: from then on the walls keep their sides.
        const bool settled_since = shadow_sides_built_settling_ && frame_ - shadow_piece_sides_since_ >= kShadowSidesSettle;
        const bool still = moved < 500.0f && (m[0] + m[5] + m[10]) / scale > 1.0f + 2.0f * 0.985f && // and turned under 10 degrees
                           !settled_since;
        const bool fits = moved < 4000.0f && turned > 0.9999f && still;
        if (fits || shadow_left_known_ != 0u) {
            facing_reused = true;
            // Left out this flip's known pieces, so kept once more; worked out again on the next (the sun turned, as it does
            // a flip after a zone comes: kept on, the side shade was the last sun's until it was due).
            if (!fits) shadow_facing_age_ = kShadowFacingFlips;
            for (std::size_t c = 0; c < 4; ++c) {
                for (std::size_t k = 0; k < 3; ++k) facing_motion[3 * c + k] = m[4 * c + k];
            }
        }
    }
    if (facing_reused) ++shadow_facing_age_;
    const int next_map = facing_reused ? shadow_facing_held_ : 1 - shadow_facing_held_;
    if (!facing_reused) shadow_facing_.clear();
    if (whole_map && !facing_reused) {
        shadow_normals_.clear();
        shadow_points_.clear();
        std::vector<std::uint32_t> &points = shadow_sources_;
        points.resize(shadow_vertices_.size() / 5u);
        // Points are told apart by where they are in the world, not by their memory: the scenery is cut into pieces that do not
        // share vertices, and each piece would show its own edge otherwise.
        const auto point_of = [&](std::uint32_t vertex) {
            const float *p = shadow_vertices_.data() + static_cast<std::size_t>(vertex) * 5u;
            const float d[3] = {p[0] - world_origin[0], p[1] - world_origin[1], p[2] - world_origin[2]};
            const auto cell = [&](const float *axis) {
                const float along = d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2];
                return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(along / 6.0f + 0.5f)) & 0x1FFFFF);
            };
            const std::uint64_t key = (cell(right) << 42u) | (cell(up) << 21u) | cell(dir);
            const auto [it, added] = shadow_points_.try_emplace(key, static_cast<std::uint32_t>(shadow_normals_.size() / 3u));
            if (added) shadow_normals_.insert(shadow_normals_.end(), 3u, 0.0f);
            return it->second;
        };
        // Rock the game's list names is never a buried wall, and neither is a piece that rises well over the ground: a face of rock is
        // cut into triangles, and its lower one looks like a buried wall while its upper one shows what it is part of.
        // Thin strips along the seams of the ground. Up on a rock the same shape is a long triangle of its face, and must take the shade.
        const auto seam = [&](const ShadowDraw &d, const float *t) { return d.listed != 2 && low_ground(t) && strip_or_flat(t) == 1; };
        const auto may_be_buried = [&](const ShadowDraw &d) {
            if (d.listed == 2) return false;
            for (std::uint32_t v = d.first; v < d.first + d.count; ++v) {
                if (height_of(shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u) >= feet + 400.0f) return false;
            }
            return true;
        };
        const auto solid = [&](const ShadowDraw &d) {
            const ShadowGroup &g = shadow_groups_[d.group];
            // A shell on the list takes the shade too (it shows through gaps in a wall), but it still casts nothing.
            // A cut-out with few holes (rock with a ragged edge, as at the mouth of the volcano camp's cave) takes it too, only where
            // the piece itself shows: leaves and plants, mostly holes, stay out.
            return d.count != 0 && d.target == rt.address && (!d.cutout || (d.holes < 0.3f && !d.translucent)) && !air(d) && !g.skinned &&
                   !backdrop(g) && (!shell(d) || d.listed == 2);
        };
        // Which side of a triangle is the outside. A piece of the scenery keeps the order of its corners, so the same order means the
        // same side all over it. Turned to the camera triangle by triangle instead, the faces it cannot see (the back of a mound)
        // turned upside down and bent the light of their neighbours as it walked and turned (zone 8 of the forest and hills). A
        // piece that lies mostly flat is ground, its outside up, wherever the camera is; but for a roof or the underside of an arch:
        // hanging above the camera, and showing it clearly the side that faces down. A piece that is mostly upright: see below.
        const auto outside = [&](const ShadowDraw &d) {
            float facing_up = 0.0f, total = 0.0f, height = 0.0f, to_camera = 0.0f;
            for (std::uint32_t v = d.first; v + 3u <= d.first + d.count; v += 3u) {
                const float *a = shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u, *b = a + 5, *c = a + 10;
                const float e0[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e1[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                float n[3];
                cross(e0, e1, n);
                const float area = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                facing_up += n[0] * up_axis[0] + n[1] * up_axis[1] + n[2] * up_axis[2];
                total += area;
                height += area * (height_of(a) + height_of(b) + height_of(c)) / 3.0f; // from the camera, which is at 0
                const float m[3] = {(a[0] + b[0] + c[0]) / 3.0f, (a[1] + b[1] + c[1]) / 3.0f, (a[2] + b[2] + c[2]) / 3.0f};
                const float away = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
                if (away > 0.0f) to_camera -= (n[0] * m[0] + n[1] * m[1] + n[2] * m[2]) / away;
            }
            if (total <= 0.0f) return 0;
            // Just after a zone loads the camera may still be the last zone's, or moving into place: what it says then is taken
            // the same way, but anything it says later overrides it. (Facing the camera triangle by triangle until then, as
            // before, the walls changed their look all at once when it was over.)
            const bool settling = frame_ - shadow_piece_sides_since_ < kShadowSidesSettle;
            if (std::fabs(facing_up) < 0.5f * total) {
                // Upright (walls, faces of rock): the side most of it shows the camera, kept for the piece while the camera does not
                // clearly show it the other; one never seen clearly faces the camera triangle by triangle.
                int said = std::fabs(to_camera) >= 0.3f * total ? (to_camera > 0.0f ? 1 : -1) : 0;
                if (d.known_key != 0u) {
                    const auto [kept, added] = shadow_piece_sides_.try_emplace(d.known_key, static_cast<std::int8_t>(said));
                    if (!added) {
                        if (said != 0 && (settling || std::fabs(to_camera) >= 0.6f * total)) kept->second = static_cast<std::int8_t>(said);
                        else if (kept->second != 0) said = kept->second;
                        else kept->second = static_cast<std::int8_t>(said);
                    }
                }
                return said;
            }
            const int raw_up = facing_up > 0.0f ? 1 : -1;           // the order of the corners makes this side face up (1) or down
            // The side facing down, as the camera sees it: clearly towards it means a roof seen from under it.
            const float down_to_camera = raw_up > 0 ? -to_camera : to_camera;
            const bool roof = height > 0.0f && down_to_camera >= 0.3f * total;
            const int wanted = roof ? -1 : 1;
            return raw_up == wanted ? 1 : -1;
        };
        // 1: the order of the corners gives the outside; -1: the other side; 0: towards the camera.
        const auto turn_out = [&](const float *a, float *n, int side) {
            const bool flip = side > 0 ? false : side < 0 ? true : n[0] * a[0] + n[1] * a[1] + n[2] * a[2] > 0.0f;
            if (flip) {
                for (int k = 0; k < 3; ++k) n[k] = -n[k];
            }
        };
        if (shadow_piece_sides_zone_ != shadow_zone_) {
            shadow_piece_sides_.clear();
            shadow_piece_sides_zone_ = shadow_zone_;
            shadow_piece_sides_since_ = frame_;
        }
        shadow_sides_built_settling_ = frame_ - shadow_piece_sides_since_ < kShadowSidesSettle;
        shadow_draw_sides_.assign(shadow_draws_.size(), 0);
        for (std::size_t i = 0; i < shadow_draws_.size(); ++i) {
            if (solid(shadow_draws_[i])) shadow_draw_sides_[i] = static_cast<std::int8_t>(outside(shadow_draws_[i]));
        }
        for (const ShadowDraw &d : shadow_draws_) {
            if (!solid(d)) continue;
            const int side = shadow_draw_sides_[static_cast<std::size_t>(&d - shadow_draws_.data())];
            for (std::uint32_t v = d.first; v + 3u <= d.first + d.count; v += 3u) {
                const float *a = shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u, *b = a + 5, *c = a + 10;
                const float e0[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e1[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                float n[3];
                cross(e0, e1, n);
                if (seam(d, a) || (may_be_buried(d) && buried_wall(a))) { // neither must bend the ground around them
                    for (std::uint32_t k = 0; k < 3u; ++k) points[v + k] = point_of(v + k) * 3u;
                    continue;
                }
                turn_out(a, n, side);
                for (std::uint32_t k = 0; k < 3u; ++k) {
                    const std::uint32_t at = point_of(v + k) * 3u;
                    points[v + k] = at;
                    for (std::uint32_t j = 0; j < 3u; ++j) shadow_normals_[at + j] += n[j];
                }
            }
        }
        const auto reach = [&](std::uint32_t at) {
            float n[3] = {shadow_normals_[at], shadow_normals_[at + 1u], shadow_normals_[at + 2u]};
            if (!normalize(n)) return 1.0f;
            const float x = std::clamp((n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2] + 0.05f) / 0.25f, 0.0f, 1.0f);
            return x * x * (3.0f - 2.0f * x);
        };
        for (const ShadowDraw &d : shadow_draws_) {
            if (!solid(d)) continue;
            const int side = shadow_draw_sides_[static_cast<std::size_t>(&d - shadow_draws_.data())];
            for (std::uint32_t v = d.first; v + 3u <= d.first + d.count; v += 3u) {
                float r[3] = {reach(points[v]), reach(points[v + 1u]), reach(points[v + 2u])};
                // Thin upright strips between pieces of the ground are seams, not sides of anything.
                const float *t = shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u;
                if (seam(d, t) || (may_be_buried(d) && buried_wall(t))) continue;
                // Normals are shared at the corners, which keeps low polygons from showing, but where a face of rock meets the ground its
                // corners lean up with the ground and its lower triangles would take the sun. What clearly turns away from it stays dark.
                // Only steep faces that stand tall: the ground's slopes and its small steps (the jungle's camp showed them as dark lines)
                // keep the light of their corners.
                const float rise = std::max({height_of(t), height_of(t + 5), height_of(t + 10)}) -
                                   std::min({height_of(t), height_of(t + 5), height_of(t + 10)});
                if (rise >= 250.0f) {
                    const float e0[3] = {t[5] - t[0], t[6] - t[1], t[7] - t[2]}, e1[3] = {t[10] - t[0], t[11] - t[1], t[12] - t[2]};
                    float n[3];
                    cross(e0, e1, n);
                    if (normalize(n) && std::fabs(n[0] * up_axis[0] + n[1] * up_axis[1] + n[2] * up_axis[2]) < 0.7f) {
                        turn_out(t, n, side);
                        const float x = std::clamp((n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2] + 0.25f) / 0.2f, 0.0f, 1.0f);
                        const float own = x * x * (3.0f - 2.0f * x);
                        for (float &x : r) x = std::min(x, own);
                    }
                }
                // Far away the coarse mountains would show their polygons: the shade fades out, and the game's own light stays.
                for (int k = 0; k < 3; ++k) {
                    const float *p = t + 5 * k;
                    const float dx = p[0] - center[0], dy = p[1] - center[1], dz = p[2] - center[2];
                    const float x = std::clamp((std::sqrt(dx * dx + dy * dy + dz * dz) - 14000.0f) / 6000.0f, 0.0f, 1.0f);
                    r[k] += (1.0f - r[k]) * x * x * (3.0f - 2.0f * x);
                }
                if (r[0] >= 1.0f && r[1] >= 1.0f && r[2] >= 1.0f) continue; // all in the sun
                for (std::uint32_t k = 0; k < 3u; ++k) {
                    const float *p = shadow_vertices_.data() + static_cast<std::size_t>(v + k) * 5u;
                    const float real = shadow_depths_[v + k], w = shadow_proj_[3] * p[2] + shadow_proj_[5];
                    const float worked_out = ((shadow_proj_[2] * p[2] + shadow_proj_[4]) / w * shadow_vz_[0] + shadow_vz_[1]) / 65535.0f;
                    // A cut-out's corners carry 2 more: shaded only where the picture's depth is the piece's own (not through its holes).
                    shadow_facing_.insert(shadow_facing_.end(), {p[0], p[1], p[2], r[k] + (d.cutout ? 2.0f : 0.0f), real >= 0.0f ? real - worked_out : 0.0f});
                }
            }
        }
    }
    if (!facing_reused) {
    shadow_facing_count_[next_map] = static_cast<GLsizei>(shadow_facing_.size() / 5u);
    for (const ShadowDraw &d : shadow_draws_) {
        if (d.count == 0 || d.target != rt.address) continue;
        // What the list says is air, and whatever is taken for air or for a shell of the sky.
        // A veil that never gets near opaque, so what shows there is what lies behind it: the mouths of caves, foam on the sand.
        // That keeps its shade. The shapes in the sky do get near it, at the middle of their fades.
        // Not mist hanging far below the ground, as under the peak of zone 8 of the volcano: nothing lies behind it to keep any shade.
        bool far_below = shadow_zone_ >= 0 && shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/volcano/area8";
        for (std::uint32_t v = d.first; far_below && v < d.first + d.count; ++v) {
            far_below = height_of(shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u) < feet - 1000.0f;
        }
        const bool veil = d.listed != 1 && d.alpha_high < 200.0f && !far_below;
        // What is taken for air counts high up, away from the ground it could lie over. The jungle's cave hangs its beams of light
        // right down to the floor, so there it counts at any height.
        bool taken_for_air = air(d) && !d.cutout;
        for (std::uint32_t v = d.first; taken_for_air && !air_reaches_ground && !far_below && v < d.first + d.count; ++v) {
            taken_for_air = height_of(shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u) > feet + 600.0f;
        }
        // The tower's camp: its backdrop stands against the sky.
        const bool tower_backdrop = backdrop(shadow_groups_[d.group]) && shadow_zone_ >= 0 && shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/tower_1_2/base";
        const bool taken_for_sky = (shell(d) || tower_backdrop) && d.listed != 2;
        if (veil || (d.listed != 1 && !taken_for_air && !taken_for_sky)) continue;
        for (std::uint32_t v = d.first; v < d.first + d.count; ++v) {
            const float *q = shadow_vertices_.data() + static_cast<std::size_t>(v) * 5u;
            const float real = shadow_depths_[v], w = shadow_proj_[3] * q[2] + shadow_proj_[5];
            const float worked_out = ((shadow_proj_[2] * q[2] + shadow_proj_[4]) / w * shadow_vz_[0] + shadow_vz_[1]) / 65535.0f;
            shadow_facing_.insert(shadow_facing_.end(), {q[0], q[1], q[2], 1.0f, real >= 0.0f ? real - worked_out : 0.0f});
        }
    }
    shadow_clear_count_[next_map] = static_cast<GLsizei>(shadow_facing_.size() / 5u) - shadow_facing_count_[next_map];
    gl_.BindBuffer(GL_ARRAY_BUFFER, shadow_facing_vbo_[next_map]);
    gl_.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(shadow_facing_.size() * sizeof(float)), shadow_facing_.data(), GL_STREAM_DRAW);
    shadow_facing_held_ = next_map;
    shadow_facing_age_ = 0;
    // Worked out without the pieces left out of this flip (they were to come from the buffer kept, which another zone's or a
    // load made no good): worked out again whole on the next flip, not kept like this until it is due.
    if (shadow_left_known_ != 0u) shadow_facing_age_ = kShadowFacingFlips;
    shadow_facing_reusable_ = whole_map && stage != nullptr;
    shadow_facing_zone_ = shadow_zone_;
    shadow_facing_eye_ = stage_eye;
    std::copy(dir, dir + 3, shadow_facing_dir_);
    }

    shadow_cur_ = 1 - shadow_cur_;
    ShadowPass &p = shadow_pass_;
    p.valid = true;
    p.generation = ++shadow_generation_;
    p.address = rt.address;
    p.map = shadow_cur_;
    p.facing = shadow_facing_held_;
    std::copy(facing_motion, facing_motion + 12, p.facing_motion);
    std::copy(shadow_proj_, shadow_proj_ + 6, p.proj);
    std::copy(shadow_vz_, shadow_vz_ + 2, p.vz);
    std::copy(shadow_vp_, shadow_vp_ + 4, p.vp);
    std::copy(center, center + 3, p.center);
    std::copy(right, right + 3, p.right);
    std::copy(up, up + 3, p.up);
    std::copy(dir, dir + 3, p.dir);
    p.half = shadow_reach_;
    p.drop = whole_map ? 1e9f : shadow_drop_; // with the scenery in the map, nothing has to be cut off below a caster
    // The zone's darkness (0.4 where it has none), as the slider asks: at its middle as it is, lighter below it down to no shade,
    // darker above it up to half as dark again.
    const float slider = std::clamp(live_->shadow_strength.load(std::memory_order_relaxed), 0.0f, 1.0f);
    const float darker = slider <= 0.5f ? slider / 0.5f : 1.0f + (slider - 0.5f);
    p.darkness = std::clamp((zone_darkness >= 0.0f ? zone_darkness : 0.4f) * darker, 0.0f, 1.0f);
    // Zones 1, 2, 4, 5 and 6 of the swamp, 8 and 10 of the forest and hills, 1, 2, 3 and 7 of the old jungle, the old swamp's camp and zones 1, 2, 4 and 9, the town's zone 3 the fortress's zones 2 to 5 and the peak's zone 1 hang in mist: far shadows fade with the game's fog.
    const std::string &fog_zone = shadow_zone_ >= 0 ? shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] : std::string();
    const bool fog_fades = fog_zone == "areas/hunting/swamp/area1" || fog_zone == "areas/hunting/swamp/area2" || fog_zone == "areas/hunting/swamp/area4" ||
                           fog_zone == "areas/hunting/swamp/area5" || fog_zone == "areas/hunting/swamp/area6" ||
                           fog_zone == "areas/hunting/forestandhills/area8" || fog_zone == "areas/hunting/forestandhills/area10" ||
                           fog_zone == "areas/hunting/old_jungle/area1" || fog_zone == "areas/hunting/old_jungle/area2" ||
                           fog_zone == "areas/hunting/old_jungle/area3" || fog_zone == "areas/hunting/old_jungle/area7" ||
                           fog_zone == "areas/hunting/old_swamp/base" || fog_zone == "areas/hunting/old_swamp/area1" ||
                           fog_zone == "areas/hunting/old_swamp/area2" || fog_zone == "areas/hunting/old_swamp/area4" ||
                           fog_zone == "areas/hunting/old_swamp/area9" || fog_zone == "areas/hunting/town/area3" ||
                           fog_zone == "areas/hunting/fortress/area5" || fog_zone == "areas/hunting/fortress/area2" ||
                           fog_zone == "areas/hunting/fortress/area3" || fog_zone == "areas/hunting/fortress/area4" ||
                           fog_zone == "areas/hunting/snowy_mountains_peak/area1";
    p.fog[0] = shadow_fog_[0];
    p.fog[1] = shadow_fog_[1];
    // How hard: the swamp's twice as hard as the game's fog. The old swamp's mist is lighter, a fifth of that.
    const bool light_mist = fog_zone.rfind("areas/hunting/old_swamp/", 0) == 0;
    // The forest's zones 8 and 10, 0.6.
    const bool forest_mist = fog_zone == "areas/hunting/forestandhills/area8" || fog_zone == "areas/hunting/forestandhills/area10";
    // The old jungle's and the fortress's zone 5, half.
    const bool half_mist = fog_zone.rfind("areas/hunting/old_jungle/", 0) == 0 || fog_zone == "areas/hunting/fortress/area5"; // and the fortress's
    const bool town_mist = fog_zone == "areas/hunting/town/area3"; // the town's, 0.7
    // The peak's fog lies far: its fade is 4.2 times the swamp's, for it to show.
    const bool peak_mist = fog_zone == "areas/hunting/snowy_mountains_peak/area1";
    p.fog[2] = fog_fades && shadow_fog_frame_ == frame_ ? 2.0f * (light_mist ? 0.2f : forest_mist ? 0.6f : half_mist ? 0.5f : town_mist ? 0.7f : peak_mist ? 4.2f : 1.0f) : 0.0f;
    // The player and what it carries, on a small map of its own.
    shadow_player_groups_.clear();
    p.player_half = 0.0f;
    if (hunter != nullptr) {
        p.player_half = 800.0f;
        float c[3];
        centre_of(*hunter, c);
        const float player_texel = 2.0f * p.player_half / static_cast<float>(kShadowPlayerSize);
        float across[2] = {}, world_across[2] = {}, along = 0.0f;
        for (int k = 0; k < 3; ++k) {
            across[0] += c[k] * right[k];
            across[1] += c[k] * up[k];
            along += c[k] * dir[k];
            world_across[0] += world_origin[k] * right[k];
            world_across[1] += world_origin[k] * up[k];
        }
        for (int i = 0; i < 2; ++i) across[i] = std::floor((across[i] - world_across[i]) / player_texel) * player_texel + world_across[i];
        for (int k = 0; k < 3; ++k) p.player_center[k] = right[k] * across[0] + up[k] * across[1] + dir[k] * along;
        for (std::uint32_t i = 0; i < shadow_groups_.size(); ++i) {
            const ShadowGroup &g = shadow_groups_[i];
            if (g.triangles == 0) continue;
            float o[3];
            centre_of(g, o);
            const float dx = o[0] - c[0], dy = o[1] - c[1], dz = o[2] - c[2];
            if (&g == hunter || (!g.skinned && g.size() <= 400.0f && dx * dx + dy * dy + dz * dz < 350.0f * 350.0f)) shadow_player_groups_.push_back(i);
        }
    }
    // What was mapped stays, for the in-between pictures to map it again with the characters where they are by then.
    ShadowKept &kept = shadow_kept_[p.generation % 3u];
    kept.generation = p.generation;
    kept.ranges.clear();
    for (const ShadowRange &r : shadow_ranges_) {
        const ShadowDraw &d = shadow_draws_[r.draw];
        KeptRange k;
        k.first = r.first;
        k.count = r.count;
        k.vertices = d.vertices;
        k.texture = d.texture != 0 && d.func != 1 ? d.texture : 0;
        std::copy(d.xform, d.xform + 4, k.xform);
        k.func = d.texture != 0 ? d.func : 1;
        k.ref = d.ref;
        k.mask = d.mask;
        k.clamp_s = d.clamp_s;
        k.clamp_t = d.clamp_t;
        // Trunks and posts are scenery to the game, but as thin as the soft edge of the scenery's shadows: theirs would vanish.
        k.scenery = !(d.cutout || casts(shadow_groups_[d.group]) || d.height() >= 1.5f * d.width());
        k.player = std::find(shadow_player_groups_.begin(), shadow_player_groups_.end(), d.group) != shadow_player_groups_.end();
        // Not the cut-outs: their shape comes from a texture, and the one remembered may be gone by the time the map is drawn again.
        k.fixed = whole_map && !shadow_groups_[d.group].skinned && !casts(shadow_groups_[d.group]) && !d.cutout;
        kept.ranges.push_back(k);
    }
    shadow::pack_vertices(shadow_vertices_, kept.ranges, kept.vertices);
    // The scenery does not move, so its shadows need not be drawn again: what has been seen of it is kept (and goes on casting
    // when the camera turns away), its map is copied, and only what moves is drawn over that.
    bool scenery_kept = false;
    // Zone 6 of the desert loses all its shadows with this, coming from zone 7, for a reason not found yet; zone 9 of the jungle
    // gets them wrong coming from zone 7 the same way.
    // Zone 2 of the snowy mountains has two floors, and what was kept from one is wrong on the other.
    const bool nothing_kept_here = shadow_zone_ >= 0 && (shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/desert/area6" ||
                                                         shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/jungle/area9" ||
                                                         shadow_zone_names_[static_cast<std::size_t>(shadow_zone_)] == "areas/hunting/snowy_mountains/area2");
    if (nothing_kept_here && shadow_known_zone_ != shadow_zone_) {
        shadow_forget_scenery();
        shadow_known_zone_ = shadow_zone_;
    }
    if (whole_map && stage != nullptr && !nothing_kept_here) {
        // What was kept belongs to the zone it was seen in, and its sun: nothing of it carries over to another.
        if (shadow_known_zone_ != shadow_zone_) shadow_forget_scenery();
        if (shadow_seen_fbo_ == 0) {
            gl_.ActiveTexture(GL_TEXTURE0);
            gl_.GenTextures(1, &shadow_seen_color_);
            gl_.BindTexture(GL_TEXTURE_2D, shadow_seen_color_);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, shadow_size_, shadow_size_, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
            set_texture_params(false, true, true);
            gl_.GenTextures(1, &shadow_seen_depth_);
            gl_.BindTexture(GL_TEXTURE_2D, shadow_seen_depth_);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shadow_size_, shadow_size_, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
            set_texture_params(false, true, true);
            gl_.GenFramebuffers(1, &shadow_seen_fbo_);
            gl_.BindFramebuffer(GL_FRAMEBUFFER, shadow_seen_fbo_);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shadow_seen_color_, 0);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadow_seen_depth_, 0);
        }
        // The frame: the biggest group holding a piece that gave it before. None: another area, and everything starts again.
        const ShadowGroup *anchor = nullptr;
        for (const ShadowDraw &d : shadow_draws_) {
            const ShadowGroup &g = shadow_groups_[d.group];
            if (d.count == 0 || g.skinned || shadow_seen_anchor_.count(d.vertices) == 0) continue;
            if (anchor == nullptr || g.triangles > anchor->triangles) anchor = &g;
        }
        if (anchor == nullptr) {
            shadow_forget_scenery();
            anchor = stage;
        }
        for (const ShadowDraw &d : shadow_draws_) {
            if (&shadow_groups_[d.group] == anchor) shadow_seen_anchor_.insert(d.vertices);
        }
        const interpolation::Matrix to_eye = interpolation::multiply(four_by_four(anchor->view), four_by_four(anchor->world));
        interpolation::Matrix to_seen{};
        if (interpolation::affine_inverse(to_eye, to_seen)) {
            const auto point = [](const interpolation::Matrix &m, const float *x, float *out) {
                for (std::size_t k = 0; k < 3; ++k) out[k] = m[k] * x[0] + m[4 + k] * x[1] + m[8 + k] * x[2] + m[12 + k];
            };
            const auto way = [&](const interpolation::Matrix &m, const float *x, float *out) {
                for (std::size_t k = 0; k < 3; ++k) out[k] = m[k] * x[0] + m[4 + k] * x[1] + m[8 + k] * x[2];
                normalize(out);
            };
            // A piece is known by its vertices, its texture and where it stands. Most of what is on the screen should be known by
            // now; if not, the frame is not the one it was, and nothing is learnt from this picture.
            std::vector<std::size_t> fresh;
            std::size_t seen = shadow_left_known_, known = shadow_left_known_;
            std::vector<std::uint64_t> fresh_keys;
            for (std::size_t i = 0; i < kept.ranges.size(); ++i) {
                const KeptRange &r = kept.ranges[i];
                if (!r.fixed) continue;
                ++seen;
                float at[3];
                point(to_seen, kept.vertices.data() + static_cast<std::size_t>(r.first) * 5u, at);
                std::uint64_t key = 1469598103934665603ull;
                const auto mix = [&key](std::uint64_t v) { key = (key ^ v) * 1099511628211ull; };
                mix(r.vertices);
                mix(r.count);
                mix(shadow_draws_[shadow_ranges_[i].draw].texture_hash);
                for (const float c : at) mix(static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(c / 32.0f))));
                if (shadow_seen_keys_.count(key) != 0) {
                    ++known;
                } else {
                    fresh.push_back(i);
                    fresh_keys.push_back(key);
                }
            }
            const bool trusted = shadow_seen_keys_.size() < 64u || known * 4u >= seen;
            // What needs no looking at from now on: the scenery that is kept, and that which casts nothing.
            if (shadow_known_zone_ != shadow_zone_ || !trusted) shadow_known_.clear();
            shadow_known_zone_ = shadow_zone_;
            if (trusted) {
                std::unordered_set<std::uint32_t> not_kept_yet;
                for (const std::size_t i : fresh) not_kept_yet.insert(shadow_ranges_[i].draw);
                for (std::uint32_t i = 0; i < shadow_draws_.size(); ++i) {
                    const ShadowDraw &d = shadow_draws_[i];
                    const ShadowGroup &g = shadow_groups_[d.group];
                    if (d.known_key == 0u || d.count == 0 || g.skinned || casts(g) || d.cutout || d.target != rt.address || air(d) || shell(d) || backdrop(g) || not_kept_yet.count(i) != 0) continue;
                    KnownPiece known_piece;
                    std::copy(d.low, d.low + 3, known_piece.low);
                    std::copy(d.high, d.high + 3, known_piece.high);
                    known_piece.triangles = d.count / 3u;
                    shadow_known_[d.known_key] = known_piece;
                }
            }
            shadow_seen_doubts_ = trusted ? 0 : shadow_seen_doubts_ + 1;
            if (shadow_seen_doubts_ >= 30) shadow_forget_scenery();
            if (trusted && shadow_seen_vertices_.size() < 6000000u) {
                for (std::size_t n = 0; n < fresh.size(); ++n) {
                    KeptRange r = kept.ranges[fresh[n]];
                    const std::uint32_t first = static_cast<std::uint32_t>(shadow_seen_vertices_.size() / 5u);
                    shadow_seen_vertices_.resize(shadow_seen_vertices_.size() + static_cast<std::size_t>(r.count) * 5u);
                    float *out = shadow_seen_vertices_.data() + static_cast<std::size_t>(first) * 5u;
                    const float *in = kept.vertices.data() + static_cast<std::size_t>(r.first) * 5u;
                    for (std::uint32_t v = 0; v < r.count; ++v, in += 5, out += 5) {
                        point(to_seen, in, out);
                        out[3] = in[3];
                        out[4] = in[4];
                    }
                    r.first = first;
                    // Solid as it is kept: plain surfaces too have a low alpha test on, and by the time the map is drawn again their
                    // texture may be gone, or be another one by then, and the test would throw away the rock.
                    r.texture = 0;
                    r.func = 1;
                    shadow_seen_ranges_.push_back(r);
                    shadow_seen_keys_.insert(fresh_keys[n]);
                    shadow_seen_grew_ = true;
                }
            }
            if (trusted && !shadow_seen_ranges_.empty()) {
                float seen_dir[3] = {};
                if (shadow_seen_built_) way(to_eye, shadow_seen_dir_, seen_dir);
                float now[3] = {};
                if (shadow_seen_built_) point(to_seen, center, now);
                const float dx = now[0] - shadow_seen_center_[0], dy = now[1] - shadow_seen_center_[1], dz = now[2] - shadow_seen_center_[2];
                const bool moved = dx * dx + dy * dy + dz * dz > 0.09f * shadow_reach_ * shadow_reach_;
                const bool turned = seen_dir[0] * dir[0] + seen_dir[1] * dir[1] + seen_dir[2] * dir[2] < 0.9999f;
                ++shadow_seen_age_;
                if (!shadow_seen_built_ || moved || turned || (shadow_seen_grew_ && shadow_seen_age_ >= 20)) {
                    point(to_seen, center, shadow_seen_center_);
                    way(to_seen, right, shadow_seen_right_);
                    way(to_seen, up, shadow_seen_up_);
                    way(to_seen, dir, shadow_seen_dir_);
                    shadow_seen_eye_vertices_ = shadow_seen_vertices_;
                    for (std::size_t v = 0; v + 5u <= shadow_seen_eye_vertices_.size(); v += 5u) {
                        float *x = shadow_seen_eye_vertices_.data() + v;
                        const float world[3] = {x[0], x[1], x[2]};
                        point(to_eye, world, x);
                    }
                    ShadowMapGeometry scenery{shadow_seen_eye_vertices_, shadow_seen_ranges_};
                    draw_shadow_map(p, scenery, false, shadow_seen_fbo_);
                    shadow_seen_built_ = true;
                    shadow_seen_grew_ = false;
                    shadow_seen_age_ = 0;
                }
                // The map hangs where it was drawn, seen from this picture.
                point(to_eye, shadow_seen_center_, p.center);
                way(to_eye, shadow_seen_right_, p.right);
                way(to_eye, shadow_seen_up_, p.up);
                way(to_eye, shadow_seen_dir_, p.dir);
                scenery_kept = true;
            }
        }
    }
    if (scenery_kept) {
        gl_.Disable(GL_SCISSOR_TEST);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl_.DepthMask(GL_TRUE);
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, shadow_seen_fbo_);
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, shadow_fbo_[p.map]);
        gl_.BlitFramebuffer(0, 0, shadow_size_, shadow_size_, 0, 0, shadow_size_, shadow_size_, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
    ShadowMapGeometry geometry{kept.vertices, kept.ranges};
    draw_shadow_map(p, geometry, false, 0, scenery_kept);
    if (p.player_half > 0.0f) {
        draw_shadow_map(p, geometry, true);
    }
    static constexpr float same_eye[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    apply_shadow(rt, p, same_eye);
    gl_.BindVertexArray(empty_vao_);
}

// Draws the map again for `p`, from the eye space of its picture. The caller's GL state does not survive.
void GlBackend::draw_shadow_map(const ShadowPass &p, ShadowMapGeometry &geometry, bool player, GLuint fbo, bool moving_only) {
    const float half = player ? p.player_half : p.half;
    const float *center = player ? p.player_center : p.center;
    const GLsizei size = player ? kShadowPlayerSize : shadow_size_;
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.Disable(GL_BLEND);
    gl_.Disable(GL_CULL_FACE);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.DepthMask(GL_TRUE);
    gl_.Enable(GL_DEPTH_TEST);
    gl_.DepthFunc(GL_LESS);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, fbo != 0 ? fbo : player ? shadow_player_fbo_ : shadow_fbo_[p.map]);
    gl_.Viewport(0, 0, size, size);
    gl_.ClearColor(0, 0, 0, 0);
    if (!moving_only) gl_.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const GLuint program = shadow_map_program_;
    gl_.UseProgram(program);
    gl_.Uniform3f(uniform(program, "u_center"), center[0], center[1], center[2]);
    gl_.Uniform3f(uniform(program, "u_right"), p.right[0], p.right[1], p.right[2]);
    gl_.Uniform3f(uniform(program, "u_up"), p.up[0], p.up[1], p.up[2]);
    gl_.Uniform3f(uniform(program, "u_dir"), p.dir[0], p.dir[1], p.dir[2]);
    gl_.Uniform3f(uniform(program, "u_half"), half, half, half * 3.0f);
    gl_.Uniform1i(uniform(program, "u_tex"), 0);
    // 30 world units with the biggest map: the depth spans 6 half sides, and a coarser map needs more.
    const float coarse = player ? 1.0f : 8192.0f / static_cast<float>(size);
    gl_.Uniform1f(uniform(program, "u_push_limit"), 30.0f * coarse / (6.0f * half));
    const GLint l_xform = uniform(program, "u_uv_xform"), l_func = uniform(program, "u_alpha_func"), l_ref = uniform(program, "u_alpha_ref"),
                l_mask = uniform(program, "u_alpha_mask"), l_s = uniform(program, "u_clamp_s"), l_t = uniform(program, "u_clamp_t"),
                l_scenery = uniform(program, "u_scenery");
    gl_.BindVertexArray(shadow_vao_);
    shadow::draw_calls(geometry.ranges, player, moving_only, shadow_calls_);
    // Upload at the first pass that draws this geometry. Empty maps are still cleared above.
    if (!geometry.uploaded && !shadow_calls_.empty()) {
        gl_.BindBuffer(GL_ARRAY_BUFFER, shadow_vbo_);
        gl_.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(geometry.vertices.size_bytes()), geometry.vertices.data(),
                       GL_STREAM_DRAW);
        geometry.uploaded = true;
    }
    gl_.ActiveTexture(GL_TEXTURE0);
    for (const KeptRange &r : shadow_calls_) {
        gl_.Uniform1f(l_scenery, r.scenery ? 1.0f : 0.0f);
        gl_.Uniform1i(l_func, r.texture != 0 ? r.func : 1);
        if (r.texture != 0) {
            gl_.BindTexture(GL_TEXTURE_2D, r.texture);
            gl_.Uniform4f(l_xform, r.xform[0], r.xform[1], r.xform[2], r.xform[3]);
            gl_.Uniform1i(l_ref, r.ref);
            gl_.Uniform1i(l_mask, r.mask);
            gl_.Uniform1i(l_s, r.clamp_s);
            gl_.Uniform1i(l_t, r.clamp_t);
        }
        gl_.DrawArrays(GL_TRIANGLES, static_cast<GLint>(r.first), static_cast<GLsizei>(r.count));
    }
    gl_.BindTexture(GL_TEXTURE_2D, 0);
}

void GlBackend::pair_player_pieces(const ShadowKept &kept, const ShadowKept &older, const interpolation::Matrix &motion, float reach) {
    // Pieces of one model are drawn many times (Freedom's scenery and villagers, which all fall on the player's map there), and
    // they come and go from what is drawn: the first piece of the model in drawing order is often another one, whose shadow
    // then slid across the ground between the two places at every in-between picture. And looking each one up from the start
    // cost as much as the pieces squared.
    shadow_pairs_generation_ = kept.generation;
    shadow_pairs_.assign(kept.ranges.size(), -1);
    const auto key = [](const KeptRange &r) { return static_cast<std::uint64_t>(r.vertices) << 32u | r.count; };
    const auto centre = [](const std::vector<float> &v, const KeptRange &r, float *out) {
        out[0] = out[1] = out[2] = 0.0f;
        const float *x = v.data() + static_cast<std::size_t>(r.first) * 5u;
        for (std::uint32_t i = 0; i < r.count; ++i, x += 5) {
            out[0] += x[0];
            out[1] += x[1];
            out[2] += x[2];
        }
        for (int k = 0; k < 3; ++k) out[k] /= static_cast<float>(std::max<std::uint32_t>(r.count, 1u));
    };
    shadow_pair_index_.clear();
    shadow_pair_index_.reserve(older.ranges.size());
    for (std::uint32_t i = 0; i < older.ranges.size(); ++i) {
        if (older.ranges[i].count != 0) shadow_pair_index_.emplace(key(older.ranges[i]), i);
    }
    shadow_pair_centres_.resize(older.ranges.size());
    shadow_pair_state_.assign(older.ranges.size(), 0);
    for (std::size_t i = 0; i < kept.ranges.size(); ++i) {
        const KeptRange &r = kept.ranges[i];
        if (!r.player || r.count == 0) continue;
        const auto [lo, hi] = shadow_pair_index_.equal_range(key(r));
        if (lo == hi) continue;
        float here[3];
        centre(kept.vertices, r, here);
        std::int32_t best = -1;
        float best_d2 = reach * reach;
        for (auto it = lo; it != hi; ++it) {
            const std::uint32_t o = it->second;
            if (shadow_pair_state_[o] == 0) {
                float c[3];
                centre(older.vertices, older.ranges[o], c);
                for (std::size_t k = 0; k < 3; ++k) shadow_pair_centres_[o][k] = motion[k] * c[0] + motion[4 + k] * c[1] + motion[8 + k] * c[2] + motion[12 + k];
                shadow_pair_state_[o] = 1;
            }
            if (shadow_pair_state_[o] == 2) continue;
            const float dx = shadow_pair_centres_[o][0] - here[0], dy = shadow_pair_centres_[o][1] - here[1], dz = shadow_pair_centres_[o][2] - here[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_d2) {
                best_d2 = d2;
                best = static_cast<std::int32_t>(o);
            }
        }
        if (best < 0) continue;
        shadow_pair_state_[static_cast<std::size_t>(best)] = 2;
        shadow_pairs_[i] = best;
    }
}

// The shadows into a texture of the picture's size first (the depth cannot be read while it is attached to the target being
// drawn), then multiplied into the picture. `eye_to_map` takes this picture's eye space to the map's: x' = R * (x - t), with
// R's rows in its first nine numbers and t in the last three.
void GlBackend::apply_shadow(RenderTarget &rt, const ShadowPass &p, const float *eye_to_map) {
    const GLsizei full_w = static_cast<GLsizei>(rt.width) * scale_, full_h = static_cast<GLsizei>(rt.height) * scale_;
    // At a small internal resolution there is nothing to spare. At a big one (9 times the PSP's and over) the shadows are worked out
    // at a third or a quarter of it each way: their edges come back to full size by the depth of each pixel, and in-between
    // pictures, which do this again each, no longer hold the drawing up.
    int down = scale_ >= 9 ? std::min(scale_ / 3, 4) : scale_ >= 2 ? 2 : 1;
    // How many times each pixel looks at the maps (u_taps).
    std::array<GLint, 3> taps{8, 16, 12};
    if (shadow_light()) { // as many pixels as the PSP's screen has and a half more each way, and half the looks
        down = std::max(down, std::min((2 * scale_ + 1) / 3, 4));
        taps = {5, 8, 6};
    }
    const GLsizei w = (full_w + down - 1) / down, h = (full_h + down - 1) / down;
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.Disable(GL_BLEND);
    gl_.Disable(GL_DEPTH_TEST);
    gl_.DepthMask(GL_FALSE);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.ActiveTexture(GL_TEXTURE0);
    if (shadow_w_ != w || shadow_h_ != h) {
        if (shadow_factor_fbo_ != 0) {
            gl_.DeleteFramebuffers(1, &shadow_factor_fbo_);
            gl_.DeleteTextures(1, &shadow_factor_tex_);
        }
        gl_.GenTextures(1, &shadow_factor_tex_);
        gl_.BindTexture(GL_TEXTURE_2D, shadow_factor_tex_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        set_texture_params(false, true, true);
        gl_.GenFramebuffers(1, &shadow_factor_fbo_);
        gl_.BindFramebuffer(GL_FRAMEBUFFER, shadow_factor_fbo_);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shadow_factor_tex_, 0);
        shadow_w_ = w;
        shadow_h_ = h;
    }
    gl_.BindVertexArray(empty_vao_);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, shadow_factor_fbo_);
    gl_.Viewport(0, 0, w, h);
    const GLuint f = shadow_factor_program_;
    gl_.UseProgram(f);
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, rt.depth);
    gl_.ActiveTexture(GL_TEXTURE2);
    gl_.BindTexture(GL_TEXTURE_2D, shadow_depth_[p.map]);
    gl_.Uniform1i(uniform(f, "u_depth"), 1);
    gl_.Uniform1i(uniform(f, "u_map"), 2);
    gl_.Uniform1i(uniform(f, "u_kind"), 3);
    gl_.ActiveTexture(GL_TEXTURE3);
    gl_.BindTexture(GL_TEXTURE_2D, shadow_color_[p.map]);
    gl_.Uniform1i(uniform(f, "u_player_map"), 4);
    gl_.ActiveTexture(GL_TEXTURE4);
    gl_.BindTexture(GL_TEXTURE_2D, shadow_player_depth_);
    gl_.Uniform3f(uniform(f, "u_player_center"), p.player_center[0], p.player_center[1], p.player_center[2]);
    gl_.Uniform1f(uniform(f, "u_player_half"), p.player_half);
    gl_.Uniform2f(uniform(f, "u_size"), static_cast<float>(w), static_cast<float>(h));
    gl_.Uniform4f(uniform(f, "u_proj"), p.proj[0], p.proj[1], p.proj[2], p.proj[3]);
    gl_.Uniform2f(uniform(f, "u_proj_z"), p.proj[4], p.proj[5]);
    gl_.Uniform2f(uniform(f, "u_vz"), p.vz[0], p.vz[1]);
    gl_.Uniform4f(uniform(f, "u_vp"), p.vp[0], p.vp[1], p.vp[2], p.vp[3]);
    gl_.Uniform1f(uniform(f, "u_pixel"), static_cast<float>(scale_));
    gl_.Uniform1i(uniform(f, "u_down"), down);
    gl_.Uniform3i(uniform(f, "u_taps"), taps[0], taps[1], taps[2]);
    gl_.Uniform3f(uniform(f, "u_center"), p.center[0], p.center[1], p.center[2]);
    gl_.Uniform3f(uniform(f, "u_right"), p.right[0], p.right[1], p.right[2]);
    gl_.Uniform3f(uniform(f, "u_up"), p.up[0], p.up[1], p.up[2]);
    gl_.Uniform3f(uniform(f, "u_dir"), p.dir[0], p.dir[1], p.dir[2]);
    gl_.Uniform3f(uniform(f, "u_half"), p.half, p.half, p.half * 3.0f);
    gl_.Uniform3f(uniform(f, "u_rc0"), eye_to_map[0], eye_to_map[1], eye_to_map[2]);
    gl_.Uniform3f(uniform(f, "u_rc1"), eye_to_map[3], eye_to_map[4], eye_to_map[5]);
    gl_.Uniform3f(uniform(f, "u_rc2"), eye_to_map[6], eye_to_map[7], eye_to_map[8]);
    gl_.Uniform3f(uniform(f, "u_t"), eye_to_map[9], eye_to_map[10], eye_to_map[11]);
    gl_.Uniform1f(uniform(f, "u_darkness"), p.darkness);
    gl_.Uniform3f(uniform(f, "u_fog"), p.fog[0], p.fog[1], p.fog[2]);
    gl_.Uniform1f(uniform(f, "u_bias"), shadow_bias_);
    gl_.Uniform1f(uniform(f, "u_drop"), p.drop);
    gl_.Uniform1f(uniform(f, "u_soft"), shadow_soft_);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl_.ActiveTexture(GL_TEXTURE4);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE3);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    const auto facing_uniforms = [&](GLuint fp) {
        gl_.Uniform4f(uniform(fp, "u_proj"), p.proj[0], p.proj[1], p.proj[2], p.proj[3]);
        gl_.Uniform2f(uniform(fp, "u_proj_z"), p.proj[4], p.proj[5]);
        gl_.Uniform2f(uniform(fp, "u_vz"), p.vz[0], p.vz[1]);
        gl_.Uniform4f(uniform(fp, "u_vp"), p.vp[0], p.vp[1], p.vp[2], p.vp[3]);
        gl_.Uniform2f(uniform(fp, "u_target"), static_cast<float>(rt.width), static_cast<float>(rt.height));
        gl_.Uniform3f(uniform(fp, "u_rc0"), eye_to_map[0], eye_to_map[1], eye_to_map[2]);
        gl_.Uniform3f(uniform(fp, "u_rc1"), eye_to_map[3], eye_to_map[4], eye_to_map[5]);
        gl_.Uniform3f(uniform(fp, "u_rc2"), eye_to_map[6], eye_to_map[7], eye_to_map[8]);
        gl_.Uniform3f(uniform(fp, "u_t"), eye_to_map[9], eye_to_map[10], eye_to_map[11]);
        gl_.Uniform1f(uniform(fp, "u_darkness"), p.darkness);
        gl_.Uniform3f(uniform(fp, "u_fog"), p.fog[0], p.fog[1], p.fog[2]);
        const float *f = p.facing_motion;
        gl_.Uniform3f(uniform(fp, "u_f0"), f[0], f[1], f[2]);
        gl_.Uniform3f(uniform(fp, "u_f1"), f[3], f[4], f[5]);
        gl_.Uniform3f(uniform(fp, "u_f2"), f[6], f[7], f[8]);
        gl_.Uniform3f(uniform(fp, "u_ft"), f[9], f[10], f[11]);
    };
    if (shadow_facing_count_[p.facing] != 0) {
        // Against the scene's depth, which the shader reads: the darker of the two wins.
        gl_.ActiveTexture(GL_TEXTURE1);
        gl_.BindTexture(GL_TEXTURE_2D, rt.depth);
        gl_.ActiveTexture(GL_TEXTURE0);
        gl_.Enable(GL_BLEND);
        gl_.BlendEquationSeparate(GL_MIN, GL_MIN);
        gl_.BlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
        const GLuint fp = shadow_facing_program_;
        gl_.UseProgram(fp);
        facing_uniforms(fp);
        gl_.Uniform1i(uniform(fp, "u_clear"), 0);
        gl_.Uniform1i(uniform(fp, "u_down"), down);
        gl_.Uniform1i(uniform(fp, "u_depth"), 1);
        gl_.BindVertexArray(shadow_facing_vao_[p.facing]);
        gl_.DrawArrays(GL_TRIANGLES, 0, shadow_facing_count_[p.facing]);
        gl_.BindVertexArray(empty_vao_);
        gl_.Disable(GL_BLEND);
        gl_.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        gl_.ActiveTexture(GL_TEXTURE1);
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        gl_.ActiveTexture(GL_TEXTURE0);
    }
    if (shadow_clear_count_[p.facing] != 0) {
        // The listed pieces of the air write depth, so the map's shadows land on them: those are taken off here. The factor's
        // alpha stays: it says how much to blur.
        const GLuint fp = shadow_facing_program_;
        gl_.UseProgram(fp);
        facing_uniforms(fp);
        gl_.Uniform1i(uniform(fp, "u_clear"), 1);
        gl_.Uniform1i(uniform(fp, "u_down"), down);
        gl_.Uniform1i(uniform(fp, "u_depth"), 1);
        gl_.ActiveTexture(GL_TEXTURE1);
        gl_.BindTexture(GL_TEXTURE_2D, rt.depth);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        gl_.BindVertexArray(shadow_facing_vao_[p.facing]);
        gl_.DrawArrays(GL_TRIANGLES, shadow_facing_count_[p.facing], shadow_clear_count_[p.facing]);
        gl_.BindVertexArray(empty_vao_);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        gl_.ActiveTexture(GL_TEXTURE0);
    }

    gl_.BindFramebuffer(GL_FRAMEBUFFER, rt.fbo);
    // The target's depth is read here, so it must not stay attached while it is.
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    gl_.Viewport(0, 0, full_w, full_h);
    gl_.UseProgram(shadow_apply_program_);
    gl_.Uniform1i(uniform(shadow_apply_program_, "u_factor"), 2);
    gl_.Uniform1i(uniform(shadow_apply_program_, "u_depth"), 1);
    gl_.Uniform1i(uniform(shadow_apply_program_, "u_down"), down);
    gl_.Uniform1i(uniform(shadow_apply_program_, "u_step"), std::max(1, scale_ / (2 * down)));
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, rt.depth);
    gl_.ActiveTexture(GL_TEXTURE2);
    gl_.BindTexture(GL_TEXTURE_2D, shadow_factor_tex_);
    // An in-between picture takes its flip's mask, drawn while the next flip is gathered.
    const bool between = &rt == &scratch_;
    const bool masked = (between ? shadow_mask_frame_ + 2u >= frame_ : shadow_mask_frame_ == frame_ && shadow_mask_depth_ == rt.depth) &&
                        shadow_mask_w_ == full_w && shadow_mask_h_ == full_h;
    gl_.Uniform1i(uniform(shadow_apply_program_, "u_mask"), 3);
    gl_.Uniform1i(uniform(shadow_apply_program_, "u_mask_on"), masked ? 1 : 0);
    gl_.Uniform4f(uniform(shadow_apply_program_, "u_proj"), p.proj[0], p.proj[1], p.proj[2], p.proj[3]);
    gl_.Uniform2f(uniform(shadow_apply_program_, "u_proj_z"), p.proj[4], p.proj[5]);
    gl_.Uniform2f(uniform(shadow_apply_program_, "u_vz"), p.vz[0], p.vz[1]);
    gl_.ActiveTexture(GL_TEXTURE3);
    gl_.BindTexture(GL_TEXTURE_2D, masked ? shadow_mask_tex_ : 0);
    gl_.Enable(GL_BLEND);
    gl_.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    gl_.BlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, rt.depth, 0);
    gl_.Disable(GL_BLEND);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE2);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE0);
}

void GlBackend::drop_smaa_targets() {
    auto drop = [&](GLuint &fbo, GLuint &tex) {
        if (fbo != 0) {
            gl_.DeleteFramebuffers(1, &fbo);
            fbo = 0;
        }
        if (tex != 0) {
            gl_.DeleteTextures(1, &tex);
            tex = 0;
        }
    };
    drop(smaa_color_fbo_, smaa_color_tex_);
    drop(smaa_edges_fbo_, smaa_edges_tex_);
    drop(smaa_blend_fbo_, smaa_blend_tex_);
    drop(smaa_out_fbo_, smaa_out_tex_);
    if (smaa_stencil_tex_ != 0) gl_.DeleteTextures(1, &smaa_stencil_tex_);
    smaa_stencil_tex_ = smaa_out_depth_ = 0;
    smaa_w_ = smaa_h_ = 0;
}

bool GlBackend::ensure_smaa(GLsizei w, GLsizei h) {
    if (smaa_failed_ || w <= 0 || h <= 0) return false;
    if (!smaa_ready_) {
        smaa_edge_prog_ = compile(smaa::vertex_shader(smaa::Pass::EdgeDetection).c_str(),
                                  smaa::fragment_shader(smaa::Pass::EdgeDetection).c_str());
        smaa_weight_prog_ = compile(smaa::vertex_shader(smaa::Pass::BlendingWeight).c_str(),
                                    smaa::fragment_shader(smaa::Pass::BlendingWeight).c_str());
        smaa_blend_prog_ = compile(smaa::vertex_shader(smaa::Pass::NeighborhoodBlending).c_str(),
                                   smaa::fragment_shader(smaa::Pass::NeighborhoodBlending).c_str());
        if (smaa_edge_prog_ == 0 || smaa_weight_prog_ == 0 || smaa_blend_prog_ == 0) {
            auto drop_prog = [&](GLuint &p) {
                if (p != 0) {
                    gl_.DeleteProgram(p);
                    p = 0;
                }
            };
            drop_prog(smaa_edge_prog_);
            drop_prog(smaa_weight_prog_);
            drop_prog(smaa_blend_prog_);
            std::fprintf(stderr, "[gl] SMAA shader compilation failed; disabling SMAA\n");
            smaa_failed_ = true;
            return false;
        }
        smaa_edge_metrics_ = uniform(smaa_edge_prog_, "u_smaa_metrics");
        smaa_edge_color_ = uniform(smaa_edge_prog_, "u_color");
        smaa_weight_metrics_ = uniform(smaa_weight_prog_, "u_smaa_metrics");
        smaa_weight_edges_ = uniform(smaa_weight_prog_, "u_edges");
        smaa_weight_area_ = uniform(smaa_weight_prog_, "u_area");
        smaa_weight_search_ = uniform(smaa_weight_prog_, "u_search");
        smaa_blend_metrics_ = uniform(smaa_blend_prog_, "u_smaa_metrics");
        smaa_blend_color_ = uniform(smaa_blend_prog_, "u_color");
        smaa_blend_weights_ = uniform(smaa_blend_prog_, "u_blend");

        gl_.UseProgram(smaa_edge_prog_);
        gl_.Uniform1i(smaa_edge_color_, 0);
        gl_.UseProgram(smaa_weight_prog_);
        gl_.Uniform1i(smaa_weight_edges_, 0);
        gl_.Uniform1i(smaa_weight_area_, 1);
        gl_.Uniform1i(smaa_weight_search_, 2);
        gl_.UseProgram(smaa_blend_prog_);
        gl_.Uniform1i(smaa_blend_color_, 0);
        gl_.Uniform1i(smaa_blend_weights_, 1);

        gl_.ActiveTexture(GL_TEXTURE0);
        gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        const smaa::LutView area = smaa::area_tex();
        gl_.GenTextures(1, &smaa_area_tex_);
        gl_.BindTexture(GL_TEXTURE_2D, smaa_area_tex_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RG8, area.width, area.height, 0, GL_RG, GL_UNSIGNED_BYTE, area.data);
        set_texture_params(true, true, true);

        const smaa::LutView search = smaa::search_tex();
        gl_.GenTextures(1, &smaa_search_tex_);
        gl_.BindTexture(GL_TEXTURE_2D, smaa_search_tex_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, search.width, search.height, 0, GL_RED, GL_UNSIGNED_BYTE, search.data);
        set_texture_params(true, true, true);
        gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
        smaa_ready_ = true;
    }
    if (smaa_w_ < w || smaa_h_ < h || smaa_color_fbo_ == 0) {
        w = std::max(w, smaa_w_); // targets of two sizes share these: the largest of each side
        h = std::max(h, smaa_h_);
        drop_smaa_targets();
        gl_.ActiveTexture(GL_TEXTURE0);
        gl_.Disable(GL_SCISSOR_TEST);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl_.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
#if !defined(MHF_GLES)
        gl_.GenTextures(1, &smaa_stencil_tex_);
        gl_.BindTexture(GL_TEXTURE_2D, smaa_stencil_tex_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
        set_texture_params(false, true, true);
#endif
        const auto make_target = [&](GLuint &fbo, GLuint &tex, GLint format, GLenum parts, bool stencil) -> bool {
            gl_.GenTextures(1, &tex);
            gl_.BindTexture(GL_TEXTURE_2D, tex);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, parts, GL_UNSIGNED_BYTE, nullptr);
            set_texture_params(true, true, true);
            gl_.GenFramebuffers(1, &fbo);
            gl_.BindFramebuffer(GL_FRAMEBUFFER, fbo);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
            if (stencil && smaa_stencil_tex_ != 0) {
                gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, smaa_stencil_tex_, 0);
            }
            if (gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
            gl_.Clear(GL_COLOR_BUFFER_BIT); // past the visible part, which is all the passes write, it stays empty
            return true;
        };
        if (!make_target(smaa_color_fbo_, smaa_color_tex_, GL_RGBA8, GL_RGBA, false) ||
            !make_target(smaa_edges_fbo_, smaa_edges_tex_, GL_RG8, GL_RG, true) ||
            !make_target(smaa_blend_fbo_, smaa_blend_tex_, GL_RGBA8, GL_RGBA, true) ||
            !make_target(smaa_out_fbo_, smaa_out_tex_, GL_RGBA8, GL_RGBA, false)) {
            drop_smaa_targets();
            gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
            std::fprintf(stderr, "[gl] SMAA framebuffer incomplete (%dx%d); disabling SMAA\n",
                         static_cast<int>(w), static_cast<int>(h));
            smaa_failed_ = true;
            return false;
        }
        smaa_w_ = w;
        smaa_h_ = h;
    }
    return true;
}

// The three passes work on the visible 480x272 only. An in-between picture's colour is read where it is and the smoothed one
// takes its place, with its framebuffer: at a high resolution, copying it there and back cost as much as a pass. The
// colour of any other target must stay in its texture (the flip's tape names it): that one is copied first.
void GlBackend::apply_smaa(RenderTarget &rt) {
    submit();
    if (smaa_failed_) return;
    // The last draw's sampler would be used for the picture itself: with a mipmapped texture's, one without mipmaps reads black.
    forget_state();
    const std::uint32_t vis_w = std::min<std::uint32_t>(480u, rt.width);
    const std::uint32_t vis_h = std::min<std::uint32_t>(272u, rt.height);
    const GLsizei active_w = static_cast<GLsizei>(vis_w) * scale_;
    const GLsizei active_h = static_cast<GLsizei>(vis_h) * scale_;
    const GLsizei full_w = static_cast<GLsizei>(rt.width) * scale_, full_h = static_cast<GLsizei>(rt.height) * scale_;
    if (active_w <= 0 || active_h <= 0) return;
    if (!ensure_smaa(full_w, full_h)) {
        gl_.BindFramebuffer(GL_FRAMEBUFFER, rt.fbo);
        gl_.BindVertexArray(vao_);
        gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
        have_state_ = false;
        return;
    }
    const bool in_place = &rt == &scratch_ && smaa_w_ == full_w && smaa_h_ == full_h;

    const float fw = static_cast<float>(smaa_w_);
    const float fh = static_cast<float>(smaa_h_);
    const float inv_w = 1.0f / fw;
    const float inv_h = 1.0f / fh;

    gl_.Disable(GL_SCISSOR_TEST);
    gl_.Disable(GL_DEPTH_TEST);
    gl_.Disable(GL_BLEND);
    gl_.Disable(GL_CULL_FACE);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.DepthMask(GL_FALSE);

    if (!in_place) {
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, rt.fbo);
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, smaa_color_fbo_);
        gl_.BlitFramebuffer(0, 0, full_w, full_h, 0, 0, full_w, full_h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        gpu_clock_.mark("smaa-copy");
    }
    const GLuint source = in_place ? rt.color : smaa_color_tex_;

    // The scissor keeps the unused 480..512 stride margin out: no edges there, so nothing bends towards it.
    gl_.Viewport(0, 0, smaa_w_, smaa_h_);
    gl_.Scissor(0, 0, active_w, active_h);
    gl_.Enable(GL_SCISSOR_TEST);
    gl_.BindVertexArray(empty_vao_);
    gl_.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);

    // Pass 1: Color edge detection -> smaa_edges_fbo_ (cleared every frame because the shader uses discard).
    gl_.BindFramebuffer(GL_FRAMEBUFFER, smaa_edges_fbo_);
#if !defined(MHF_GLES)
    gl_.Clear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    gl_.Enable(GL_STENCIL_TEST);
    gl_.StencilFunc(GL_ALWAYS, 1, 0xFF);
    gl_.StencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
#else
    gl_.Clear(GL_COLOR_BUFFER_BIT);
#endif
    gl_.UseProgram(smaa_edge_prog_);
    gl_.Uniform4f(smaa_edge_metrics_, inv_w, inv_h, fw, fh);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, source);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    gpu_clock_.mark("smaa-edges");

    // Pass 2: Blending weight calculation -> smaa_blend_fbo_ (cleared every frame), only where there is an edge.
    gl_.BindFramebuffer(GL_FRAMEBUFFER, smaa_blend_fbo_);
    gl_.Clear(GL_COLOR_BUFFER_BIT);
#if !defined(MHF_GLES)
    gl_.StencilFunc(GL_EQUAL, 1, 0xFF);
    gl_.StencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
#endif
    gl_.UseProgram(smaa_weight_prog_);
    gl_.Uniform4f(smaa_weight_metrics_, inv_w, inv_h, fw, fh);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, smaa_edges_tex_);
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, smaa_area_tex_);
    gl_.ActiveTexture(GL_TEXTURE2);
    gl_.BindTexture(GL_TEXTURE_2D, smaa_search_tex_);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
#if !defined(MHF_GLES)
    gl_.Disable(GL_STENCIL_TEST);
#endif

    gpu_clock_.mark("smaa-weights");

    // Pass 3: Neighborhood blending, into the target itself, or into the texture that takes the place of its colour (then the
    // margin too, which it copies as it is).
    if (in_place) gl_.Disable(GL_SCISSOR_TEST);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, in_place ? smaa_out_fbo_ : rt.fbo);
    gl_.UseProgram(smaa_blend_prog_);
    gl_.Uniform4f(smaa_blend_metrics_, inv_w, inv_h, fw, fh);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, source);
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, smaa_blend_tex_);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (in_place) {
        if (smaa_out_depth_ != rt.depth) {
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, rt.depth, 0);
            smaa_out_depth_ = rt.depth; // the other one of the two has it since it was made
        }
        std::swap(rt.fbo, smaa_out_fbo_);
        std::swap(rt.color, smaa_out_tex_);
    }
    gpu_clock_.mark("smaa-blend");

    gl_.ActiveTexture(GL_TEXTURE2);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE1);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, rt.fbo);
    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
    have_state_ = false;
}

void GlBackend::emit_state(const DrawSetup &setup, RenderTarget &rt) {
    const auto R = [&](std::uint32_t reg) { return key_reg(setup.key, reg); };
    const std::uint32_t sx1 = R(kScissor1) & 0x3FFu, sy1 = (R(kScissor1) >> 10u) & 0x3FFu;
    const std::uint32_t sx2 = R(kScissor2) & 0x3FFu, sy2 = (R(kScissor2) >> 10u) & 0x3FFu;
    const bool through = setup.through;
    const float *uv_xform = setup.uv_xform;

    const auto bits = [](float f) { return std::bit_cast<std::uint32_t>(f); };
    const auto word = [](auto v) { return static_cast<std::uint32_t>(v); };
    const bool clear = (R(kClearMode) & 1u) != 0;
    const std::uint32_t minz = R(kMinZ) & 0xFFFFu, maxz = R(kMaxZ) & 0xFFFFu;
    const bool zrange = !through && maxz != 0 && (minz != 0 || maxz != 0xFFFFu);
    const bool alpha_test = (R(kAlphaTestEnable) & 1u) != 0 && (R(kAlphaTest) & 7u) != 1u;
    const bool plain = (clear || (!zrange && !alpha_test)) && !setup.masked;
    send(kSentProgram, {plain}, [&] {
        plain_ = plain;
        u_ = program_uniforms_[plain ? 1 : 0];
        gl_.UseProgram(plain ? plain_program_ : draw_program_);
        gl_.BindVertexArray(vao_);
        gl_.ActiveTexture(GL_TEXTURE0);
    });

    const bool textured = !clear && (R(kTextureMapEnable) & 1u) != 0;
    if (textured) {
        send(kSentTexture, {setup.texture}, [&] { gl_.BindTexture(GL_TEXTURE_2D, setup.texture); });
        // 2D art drawn smaller than its pixels would shimmer if left nearest; filtered, a texture set to repeat would
        // also blend in its opposite edge (a faint frame around the minimap), so a sized draw that stays inside its
        // texture clamps. One that repeats it (the dotted line under a menu's title) has to keep repeating.
        const bool resized = setup.hud[0] < 1.0f || setup.wide[0] < 1.0f;
        const TextureSampling sampling = resolve_texture_sampling({
            live_->texture_filter.load(std::memory_order_relaxed),
            (R(kTexFilter) & 0x100u) != 0,
            through,
            resized,
            setup.texture_hd_text,
            setup.texture_mips,
            setup.texture_filter,
        });
        const bool clamp = resized && setup.hud_clamp;
        const bool clamp_s = clamp || (R(kTexWrap) & 1u) != 0, clamp_t = clamp || (R(kTexWrap) & 0x100u) != 0;
        const std::uint32_t params = 1u | (sampling.linear ? 2u : 0u) | (clamp_s ? 4u : 0u) | (clamp_t ? 8u : 0u) |
                                     (setup.texture_mips ? 16u : 0u) | (sampling.mip_linear_blend ? 32u : 0u) |
                                     (word(live_->texture_pack_anisotropy.load(std::memory_order_relaxed)) << 8u);
        if (owner_ != nullptr) {
            send(kSentSampler, {params}, [&] { bind_sampler(params, sampling.linear, clamp_s, clamp_t, setup.texture_mips, !sampling.mip_linear_blend); });
        } else if (const auto known = sent_params_.find(setup.texture); known == sent_params_.end() || known->second != params) {
            finish_run();
            auto kept = std::move(sent_params_); // set_texture_params forgets them all
            set_texture_params(sampling.linear, clamp_s, clamp_t, setup.texture_mips, !sampling.mip_linear_blend);
            sent_params_ = std::move(kept);
            sent_params_[setup.texture] = params;
        }
    }

    send(kSentTarget, {rt.fbo, rt.width, rt.height, word(scale_)}, [&] {
        gl_.BindFramebuffer(GL_FRAMEBUFFER, rt.fbo);
        gl_.Viewport(0, 0, static_cast<GLsizei>(rt.width) * scale_, static_cast<GLsizei>(rt.height) * scale_);
    });
    send(kSentTargetSize, {rt.width, rt.height}, [&] { gl_.Uniform2f(u_.target, static_cast<float>(rt.width), static_cast<float>(rt.height)); });
    send(kSentScissorTest, {}, [&] { gl_.Enable(GL_SCISSOR_TEST); });
    const auto scissor = [&](GLint x, GLint y, GLsizei w, GLsizei h) {
        send(kSentScissor, {word(x), word(y), word(w), word(h)}, [&] { gl_.Scissor(x, y, w, h); });
    };
    const std::uint32_t x2 = std::min(sx2, rt.width - 1u), y2 = std::min(sy2, rt.height - 1u);
    if (sx1 > x2 || sy1 > y2) {
        scissor(0, 0, 0, 0);
    } else if (!setup.wide_names && (setup.hud[0] != 1.0f || setup.wide[0] != 1.0f)) { // a sized 2D draw: its scissor shrinks with it, toward the same point
        const auto at = [&](float p, float anchor) { return anchor + (p - anchor) * setup.hud[0]; };
        const auto px = [&](float p) { return static_cast<GLint>(std::lround(p * static_cast<float>(scale_))); };
        const auto across = [&](float p) { return px(setup.wide[1] + (at(p, setup.hud[1]) - setup.wide[1]) * setup.wide[0]); };
        const GLint left = across(static_cast<float>(sx1)), top = px(at(static_cast<float>(sy1), setup.hud[2]));
        const GLint right = across(static_cast<float>(x2 + 1u)), bottom = px(at(static_cast<float>(y2 + 1u), setup.hud[2]));
        scissor(left, top, std::max(0, right - left), std::max(0, bottom - top));
    } else {
        scissor(static_cast<GLint>(sx1) * scale_, static_cast<GLint>(sy1) * scale_,
                static_cast<GLsizei>(x2 - sx1 + 1u) * scale_, static_cast<GLsizei>(y2 - sy1 + 1u) * scale_);
    }

    send(kSentUvXform, {bits(uv_xform[0]), bits(uv_xform[1]), bits(uv_xform[2]), bits(uv_xform[3])},
         [&] { gl_.Uniform4f(u_.uv_xform, uv_xform[0], uv_xform[1], uv_xform[2], uv_xform[3]); });
    send(kSentClear, {clear}, [&] { gl_.Uniform1i(u_.clear, clear ? 1 : 0); });
    send(kSentTexEnable, {textured}, [&] { gl_.Uniform1i(u_.tex_enable, textured ? 1 : 0); });
    const auto toggle = [&](Sent what, GLenum capability, bool on) {
        send(what, {on}, [&] { on ? gl_.Enable(capability) : gl_.Disable(capability); });
    };
    const auto color_mask = [&](bool red, bool green, bool blue, bool alpha) {
        send(kSentColorMask, {red, green, blue, alpha}, [&] { gl_.ColorMask(red, green, blue, alpha); });
    };
    const auto depth_func = [&](GLenum func) { send(kSentDepthFunc, {func}, [&] { gl_.DepthFunc(func); }); };
    const auto depth_mask = [&](bool on) { send(kSentDepthMask, {on}, [&] { gl_.DepthMask(on ? GL_TRUE : GL_FALSE); }); };
    const auto alpha_func = [&](std::uint32_t func) { send(kSentAlphaFunc, {func}, [&] { gl_.Uniform1i(u_.alpha_func, static_cast<GLint>(func)); }); };
    const auto zrange_enable = [&](bool on) { send(kSentZRangeEnable, {on}, [&] { gl_.Uniform1i(u_.zrange_enable, on ? 1 : 0); }); };

    if (clear) {
        const std::uint32_t cm = R(kClearMode);
        const bool rgb = (cm & 0x100u) != 0, alpha = (cm & 0x200u) != 0, depth = (cm & 0x400u) != 0;
        toggle(kSentBlend, GL_BLEND, false);
        color_mask(rgb, rgb, rgb, alpha);
        toggle(kSentDepthTest, GL_DEPTH_TEST, true);
        depth_func(GL_ALWAYS);
        depth_mask(depth);
        alpha_func(1);
        zrange_enable(false);
        return;
    }

    const std::uint32_t func = R(kTexFunc);
    send(kSentTexFunc, {func & 0x10107u}, [&] {
        gl_.Uniform1i(u_.tex_func, static_cast<GLint>(func & 7u));
        gl_.Uniform1i(u_.tex_rgba, (func & 0x100u) != 0 ? 1 : 0);
        gl_.Uniform1i(u_.tex_double, (func & 0x10000u) != 0 ? 1 : 0);
    });
    send(kSentEnv, {R(kTexEnvColor)}, [&] {
        float env[3];
        unpack_rgb(R(kTexEnvColor), env);
        gl_.Uniform3f(u_.env, env[0], env[1], env[2]);
    });
    const bool fog = !through && (R(kFogEnable) & 1u) != 0;
    send(kSentFogEnable, {fog}, [&] { gl_.Uniform1i(u_.fog_enable, fog ? 1 : 0); });
    send(kSentFogColor, {R(kFogColor)}, [&] {
        float fog_color[3];
        unpack_rgb(R(kFogColor), fog_color);
        gl_.Uniform3f(u_.fog_color, fog_color[0], fog_color[1], fog_color[2]);
    });

    if ((R(kAlphaTestEnable) & 1u) != 0) {
        const std::uint32_t at = R(kAlphaTest);
        alpha_func(at & 7u);
        send(kSentAlphaRef, {at >> 8u}, [&] {
            gl_.Uniform1i(u_.alpha_ref, static_cast<GLint>((at >> 8u) & 0xFFu));
            gl_.Uniform1i(u_.alpha_mask, static_cast<GLint>((at >> 16u) & 0xFFu));
        });
    } else {
        alpha_func(1);
    }
    zrange_enable(zrange);
    send(kSentZRange, {minz, maxz}, [&] { gl_.Uniform2f(u_.zrange, static_cast<float>(minz), static_cast<float>(maxz)); });

    // Depth.
    if ((R(kZTestEnable) & 1u) != 0) {
        static constexpr GLenum funcs[8] = {GL_NEVER, GL_ALWAYS, GL_EQUAL, GL_NOTEQUAL, GL_LESS, GL_LEQUAL, GL_GREATER, GL_GEQUAL};
        toggle(kSentDepthTest, GL_DEPTH_TEST, true);
        depth_func(funcs[R(kZTest) & 7u]);
        depth_mask((R(kZWriteDisable) & 1u) == 0);
    } else {
        toggle(kSentDepthTest, GL_DEPTH_TEST, false);
        depth_mask(false);
    }

    // Blending.
    if ((R(kAlphaBlendEnable) & 1u) != 0) {
        const std::uint32_t mode = R(kBlendMode);
        bool constant_a = false, constant_b = false;
        const std::uint32_t fix_a = R(kBlendFixedA), fix_b = R(kBlendFixedB);
        const GLenum src = blend_factor(mode & 0xFu, true, fix_a, constant_a);
        GLenum dst = blend_factor((mode >> 4u) & 0xFu, false, fix_b, constant_b);
        std::uint32_t constant = constant_a ? fix_a : fix_b;
        if (constant_a && constant_b && (fix_a & 0xFFFFFFu) != (fix_b & 0xFFFFFFu)) {
            // One constant color only: B = 1 - A is the usual case.
            dst = GL_ONE_MINUS_CONSTANT_COLOR;
            constant = fix_a;
        }
        if (constant_a || constant_b) {
            send(kSentBlendColor, {constant}, [&] {
                float c[3];
                unpack_rgb(constant, c);
                gl_.BlendColor(c[0], c[1], c[2], 1.0f);
            });
        }
        static constexpr GLenum equations[6] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX, GL_MAX};
        const std::uint32_t eq = std::min<std::uint32_t>((mode >> 8u) & 0xFu, 5u);
        toggle(kSentBlend, GL_BLEND, true);
        send(kSentBlendMode, {equations[eq], src, dst}, [&] {
            gl_.BlendEquationSeparate(equations[eq], GL_FUNC_ADD);
            gl_.BlendFuncSeparate(src, dst, GL_ONE, GL_ZERO);
        });
    } else {
        toggle(kSentBlend, GL_BLEND, false);
    }

    // Write masks (a channel is written unless every bit of it is masked).
    const std::uint32_t mask = R(kMaskRgb);
    const bool keep_alpha = (R(kStencilTestEnable) & 1u) != 0 || (R(kMaskAlpha) & 0xFFu) == 0xFFu;
    color_mask((mask & 0xFFu) != 0xFFu, ((mask >> 8u) & 0xFFu) != 0xFFu, ((mask >> 16u) & 0xFFu) != 0xFFu, !keep_alpha);
}

// The GE clears by drawing: sprites in clear mode, often in strips side by side. When they fill one rectangle with one
// colour and one depth, OpenGL's own clear does the same and costs a GPU next to nothing; and only after that one can it use
// its quick rejection of what is hidden, for the whole picture. Fills in the setup's rectangle.
void GlBackend::find_clear(DrawSetup &setup, const std::vector<GpuVertex> &batch) {
    setup.clears = false;
    if ((key_reg(setup.key, kClearMode) & 1u) == 0 || batch.empty() || batch.size() % 6u != 0 || batch.size() > 6u * 64u) return;
    const GpuVertex &one = batch.front();
    float all[4]{};
    for (std::size_t i = 0; i < batch.size(); i += 6u) {
        float box[4] = {1e9f, 1e9f, -1e9f, -1e9f};
        for (std::size_t k = i; k < i + 6u; ++k) {
            const GpuVertex &v = batch[k];
            if (v.z != one.z || std::memcmp(v.color, one.color, 4) != 0 || std::memcmp(v.spec, one.spec, 4) != 0) return;
            box[0] = std::min(box[0], v.x);
            box[1] = std::min(box[1], v.y);
            box[2] = std::max(box[2], v.x);
            box[3] = std::max(box[3], v.y);
        }
        // Two triangles that make the whole rectangle: each has three of its corners, and the ones they share are opposite.
        int corners[4]{};
        for (std::size_t k = i; k < i + 6u; ++k) {
            const GpuVertex &v = batch[k];
            if ((v.x != box[0] && v.x != box[2]) || (v.y != box[1] && v.y != box[3])) return;
            const int corner = (v.x == box[2] ? 1 : 0) + (v.y == box[3] ? 2 : 0);
            corners[corner] += k < i + 3u ? 1 : 8;
        }
        const bool falling = corners[0] == 9 && corners[3] == 9 && corners[1] + corners[2] == 9 && corners[1] != 0 && corners[2] != 0;
        const bool rising = corners[1] == 9 && corners[2] == 9 && corners[0] + corners[3] == 9 && corners[0] != 0 && corners[3] != 0;
        if (box[2] <= box[0] || box[3] <= box[1] || (!falling && !rising)) return;
        if (i == 0) std::copy_n(box, 4, all);
        else if (box[1] == all[1] && box[3] == all[3] && box[0] == all[2]) all[2] = box[2]; // the next strip
        else if (box[0] == all[0] && box[2] == all[2] && box[1] == all[3]) all[3] = box[3];
        else return;
    }
    setup.clears = true;
    std::copy_n(all, 4, setup.clear_box);
    setup.clear_depth = one.z;
    std::copy_n(one.color, 4, setup.clear_color);
}

// Whether the clear leaves nothing of what a target of the screen's size showed before.
bool GlBackend::clears_all(const DrawSetup &setup, const RenderTarget &rt) const {
    const std::uint32_t mode = key_reg(setup.key, kClearMode);
    if (!setup.clears || (mode & 0x300u) != 0x300u) return false;
    const std::uint32_t from = key_reg(setup.key, kScissor1), to = key_reg(setup.key, kScissor2);
    const float w = static_cast<float>(std::min(rt.width, 480u)), h = static_cast<float>(std::min(rt.height, 272u));
    return (from & 0xFFFFFu) == 0 && static_cast<float>((to & 0x3FFu) + 1u) >= w && static_cast<float>(((to >> 10u) & 0x3FFu) + 1u) >= h &&
           setup.clear_box[0] <= 0.0f && setup.clear_box[1] <= 0.0f && setup.clear_box[2] >= w && setup.clear_box[3] >= h;
}

// Such a clear, once emit_state has set its masks: the rectangle, cut by the batch's scissor.
void GlBackend::clear_target(const DrawSetup &setup, const RenderTarget &rt) {
    finish_run();
    const std::uint32_t from = key_reg(setup.key, kScissor1), to = key_reg(setup.key, kScissor2);
    // A pixel belongs to the rectangle when its middle does.
    const auto edge = [&](float at) { return static_cast<GLint>(std::ceil(at * static_cast<float>(scale_) - 0.5f)); };
    const GLint x1 = std::max(edge(setup.clear_box[0]), static_cast<GLint>(from & 0x3FFu) * scale_);
    const GLint y1 = std::max(edge(setup.clear_box[1]), static_cast<GLint>((from >> 10u) & 0x3FFu) * scale_);
    const GLint x2 = std::min(edge(setup.clear_box[2]), static_cast<GLint>(std::min((to & 0x3FFu) + 1u, rt.width)) * scale_);
    const GLint y2 = std::min(edge(setup.clear_box[3]), static_cast<GLint>(std::min(((to >> 10u) & 0x3FFu) + 1u, rt.height)) * scale_);
    if (x1 >= x2 || y1 >= y2) return;
    const SentValue box{static_cast<std::uint32_t>(x1), static_cast<std::uint32_t>(y1), static_cast<std::uint32_t>(x2 - x1),
                        static_cast<std::uint32_t>(y2 - y1)};
    send(kSentScissor, box, [&] { gl_.Scissor(x1, y1, x2 - x1, y2 - y1); });
    const std::uint32_t mode = key_reg(setup.key, kClearMode);
    GLbitfield what = 0;
    if ((mode & 0x300u) != 0) {
        what |= GL_COLOR_BUFFER_BIT;
        const auto part = [&](int k) { return static_cast<float>(setup.clear_color[k]) / 255.0f; };
        gl_.ClearColor(part(0), part(1), part(2), part(3));
    }
    if ((mode & 0x400u) != 0) {
        what |= GL_DEPTH_BUFFER_BIT;
        const float ndc = std::clamp(setup.clear_depth / 65535.0f, 0.0f, 1.0f) * 2.0f - 1.0f; // as the vertex shader
        gl_.ClearDepth((ndc + 1.0f) * 0.5f);
    }
    if (what == 0) return;
    gl_.Clear(what);
    gl_.ClearDepth(1.0f);
}

void GlBackend::flush() {
    draw_batch();
    // Testing aid: MHF_GL_READBACK=1 copies drawn targets back into guest VRAM after every list, so that tests that
    // read pixels (homebrew/getest) can check the hardware renderer too.
    static const bool readback = [] {
        const char *v = std::getenv("MHF_GL_READBACK");
        return v != nullptr && v[0] == '1';
    }();
    if (readback) read_back();
}

void GlBackend::read_back() {
    submit();
    std::vector<std::uint8_t> rgba;
    for (auto &[address, rt] : targets_) {
        if (rt.last_draw != frame_) continue;
        const GLsizei w = static_cast<GLsizei>(rt.width) * scale_, h = static_cast<GLsizei>(rt.height) * scale_;
        rgba.resize(static_cast<std::size_t>(w) * h * 4u);
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, rt.fbo);
        gl_.PixelStorei(GL_PACK_ALIGNMENT, 1);
        gl_.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        const std::uint32_t bpp = rt.bytes_per_pixel();
        for (std::uint32_t y = 0; y < rt.height; ++y) {
            std::uint8_t *row = memory_.raw_pointer(0x04000000u + rt.address + y * rt.stride * bpp, rt.width * bpp);
            if (row == nullptr) continue;
            for (std::uint32_t x = 0; x < rt.width; ++x) {
                const std::uint8_t *p = rgba.data() + (static_cast<std::size_t>(y) * scale_ * w + static_cast<std::size_t>(x) * scale_) * 4u;
                pack_pixel(p, rt.format, row + x * bpp);
            }
        }
    }
    have_state_ = false;
}

void GlBackend::draw_batch() {
    if (batch_.empty() && raw_batch_.empty()) return;
    setup_.layer = batch_layer_;
    find_clear(setup_, batch_);
    if (shadow_zone_ != fx_zone_) {
        fx_zone_ = shadow_zone_;
        fx_zone_frame_ = frame_;
        fx_map_textures_.clear();
    }
    if (batch_layer_ != gpu::DrawInfo::kNoLayer && batch_layer_ >= 6u && setup_.tex_hash != 0u && !setup_.through && frame_ - fx_zone_frame_ < 20u) {
        fx_map_textures_.insert(setup_.tex_hash);
    }
    setup_.moving = fx_map_textures_.count(setup_.tex_hash) == 0;
    if (sharpness_pass_) {
        // The pieces over the sharpness gauge's blade (sharpness_overlay): placed with the blade already.
    } else if (setup_.through && !batch_.empty()) {
        HudBox box{1e9f, 1e9f, -1e9f, -1e9f}; // where the game put the batch, before size_hud moves it
        for (const GpuVertex &v : batch_) {
            box.x1 = std::min(box.x1, v.x);
            box.y1 = std::min(box.y1, v.y);
            box.x2 = std::max(box.x2, v.x);
            box.y2 = std::max(box.y2, v.y);
        }
        size_hud();
        // (Portable 3rd draws it before the clock, in the layer known from the last flip.)
        const bool blade = hud_layer_ != kNoLayer ? batch_layer_ == hud_layer_ && is_sharpness_blade(box)
                                                  : last_third_hud_layer_ != kNoLayer && batch_layer_ == last_third_hud_layer_ &&
                                                        is_third_sharpness_blade(box);
        if (blade && batch_.size() == 6 && setup_.texture != 0 && live_->sharpness_left.load(std::memory_order_relaxed) >= 0.0f) {
            sharpness_overlay(box);
        }
    } else if (!batch_.empty() && shown_target(setup_.target)) {
        if (hud_log_flip_ && hud_drawn_ != 0) ++hud_3d_after_;
        if ((key_reg(setup_.key, kClearMode) & 1u) == 0) frame_has_3d_ = true; // widescreen: this flip shows 3D
        setup_.overlay_stretch = 1.0f;
        if (frame_stretch_ > 1.0f && batch_.size() <= 24 && setup_.texture != 0 && (key_reg(setup_.key, kZWriteDisable) & 1u) != 0 &&
            (key_reg(setup_.key, kAlphaBlendEnable) & 1u) != 0) {
            // A weather overlay: a few textured, blended triangles in front of the camera, not writing the depth, from
            // above the screen's top to below its bottom and around its middle, as wide as the PSP's picture or a little
            // more. In a wider picture its sides showed as bands; it is widened with the picture.
            float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
            for (const GpuVertex &v : batch_) {
                bx0 = std::min(bx0, v.x);
                by0 = std::min(by0, v.y);
                bx1 = std::max(bx1, v.x);
                by1 = std::max(by1, v.y);
            }
            const float middle = 0.5f * (bx0 + bx1), width = bx1 - bx0;
            if (by0 <= 4.0f && by1 >= 268.0f && std::fabs(middle - 240.0f) <= 40.0f && width >= 480.0f / frame_stretch_ * 0.9f &&
                width <= 640.0f) {
                setup_.overlay_stretch = frame_stretch_;
            }
        }
        // (A busy village draws more than a thousand skinned pieces a flip: the hunter's head must not fall past the end.)
        if (frame_stretch_ > 1.0f && ((key_reg(setup_.key, kVertexType) >> 9u) & 3u) != 0 && figure_draws_.size() < 8192) {
            std::array<float, 4> box{1e9f, 1e9f, -1e9f, -1e9f};
            for (const GpuVertex &v : batch_) {
                box[0] = std::min(box[0], v.x);
                box[1] = std::min(box[1], v.y);
                box[2] = std::max(box[2], v.x);
                box[3] = std::max(box[3], v.y);
            }
            const bool on_screen = box[2] >= 0.0f && box[0] <= 480.0f && box[3] >= 0.0f && box[1] <= 272.0f;
            if (on_screen && box[3] - box[1] >= 4.0f && box[2] - box[0] <= 160.0f) figure_draws_.push_back(box); // tag_anchor's
        }
    }
    if (interpolate_) {
        if (tape_.size() >= 20000) { // a game that never flips: do not keep everything
            tape_.clear();
            touched_.insert(~0u);
        }
        // A batch culled whole in this flip is kept for its triangles before clipping: in between it may show.
        // (In the memory of an entry no longer needed: a flip's batches are megabytes, and the system takes its time to give and
        // take back that much at every one.)
        TapeEntry entry = spare_entry();
        entry.setup = setup_;
        entry.vertices.assign(batch_.begin(), batch_.end());
        entry.origins.swap(batch_origins_);
        entry.raw.swap(raw_batch_);
        entry.runs.swap(raw_runs_);
        entry.raw_complete = raw_complete_;
        tape_.push_back(std::move(entry));
    }
    if (setup_.overlay_stretch != 1.0f && !setup_.through) { // recorded as placed; widened only to be drawn
        for (GpuVertex &v : batch_) v.x = 240.0f + (v.x - 240.0f) * setup_.overlay_stretch;
    }
    if (!batch_.empty()) {
        const bool haze = setup_.haze || is_camera_haze(setup_.key, batch_) || weather_sheet(setup_);
        const bool shadows_next = shadow_scene_frame_ == frame_ && shadow_done_frame_ != frame_ && live_->shadow.load(std::memory_order_relaxed);
        if (shadows_next && !haze) {
            std::copy_n(shadow_proj_, 6, shadow_scene_view_);
            std::copy_n(shadow_vz_, 2, shadow_scene_view_ + 6);
            std::copy_n(shadow_vp_, 4, shadow_scene_view_ + 8);
        }
        if (shadows_next && haze) {
            if (const auto it = targets_.find(shadow_scene_address_); it != targets_.end() && setup_.target == shadow_scene_address_) {
                // The sheet has a camera of its own: the depth to read is the scene's.
                std::copy_n(shadow_scene_view_, 6, shadow_proj_);
                std::copy_n(shadow_scene_view_ + 6, 2, shadow_vz_);
                std::copy_n(shadow_scene_view_ + 8, 4, shadow_vp_);
                shadow_done_frame_ = frame_;
                run_shadow(it->second);
            }
        }
        const bool effect = shadow_effect(setup_, batch_.data(), batch_.size());
        const std::size_t first = pending_vertices_.size();
        pending_.push_back({setup_, static_cast<std::uint32_t>(pending_vertices_.size()), static_cast<std::uint32_t>(batch_.size()), effect});
        pending_vertices_.insert(pending_vertices_.end(), batch_.begin(), batch_.end());
        // A see-through effect that keeps no depth (a splash, dust), drawn before the shadows of its scene: what it covers is
        // written down, for the shade of the ground behind it not to show through.
        if (setup_.target == shadow_scene_address_ && !haze) {
            if (shadow_solid_frame_ != frame_) {
                shadow_solid_frame_ = frame_;
                shadow_solid_last_ = shadow_solid_now_;
                shadow_solid_now_ = 0;
            }
            if (keeps_depth(setup_, effect)) shadow_solid_now_ += batch_.size() / 3u;
        }
        shadow_solid_before_ = shadow_solid_frame_ == frame_ ? shadow_solid_now_ * 4u >= shadow_solid_last_ : false;
        if (!haze && shadow_scene_frame_ == frame_ && shadow_done_frame_ != frame_ && setup_.target == shadow_scene_address_ &&
            live_->shadow.load(std::memory_order_relaxed) && !shadow_light() &&
            shadow_mask_wanted(setup_, batch_.data(), batch_.size(), effect)) {
            // The mask draws the effect's vertices again, over the scene so far: it is sent now, and they stay in the buffer. (Only
            // then: a buffer for each batch of a scene is hundreds of them, which held a phone's drawing up.)
            pending_.back().setup.masked = true;
            submit();
            if (const auto it = targets_.find(setup_.target); it != targets_.end()) {
                shadow_mask_effect(it->second, static_cast<GLint>(first), static_cast<GLsizei>(batch_.size()));
            }
        }
        if (pending_vertices_.size() >= kPendingVertices) submit();
    }
    batch_.clear();
    setup_.largest_draw = 0;
    batch_origins_.clear();
    raw_batch_.clear();
    raw_runs_.clear();
    raw_complete_ = true;
    if (!sharpness_pass_ && !sharpness_vertices_.empty()) {
        // Right after the blade, before its outline: the same texture with the state of its own (sharpness_overlay),
        // through everything a batch goes through (in-between pictures included). The game's state comes back after.
        const DrawSetup kept = setup_;
        setup_ = sharpness_setup_;
        batch_.swap(sharpness_vertices_);
        sharpness_vertices_.clear();
        sharpness_pass_ = true;
        draw_batch();
        sharpness_pass_ = false;
        setup_ = kept;
    }
}

// The sharpness gauge: the blade's sprite was just placed (size_hud) in batch_. Its texels are read once per texture
// to find the blade's columns (a texture pack's blade may be smaller than the sprite); then the worn part, darkened, and
// a light edge where what is left ends are cut from the same sprite, to be drawn with the texture modulated by their
// colour (the game tints the white blade the same way, but the state is set here so it does not depend on it).
void GlBackend::sharpness_overlay(const HudBox &box) {
    const auto size = texture_sizes_.find(setup_.texture);
    if (size == texture_sizes_.end()) return; // an HD text page or a copy of a target: not the blade
    float u_lo = 1e9f, u_hi = -1e9f, v_lo = 1e9f, v_hi = -1e9f;
    for (const GpuVertex &v : batch_) {
        u_lo = std::min(u_lo, v.u);
        u_hi = std::max(u_hi, v.u);
        v_lo = std::min(v_lo, v.v);
        v_hi = std::max(v_hi, v.v);
    }
    // Through mode: 0..1 across the game's texture; a pack's image covers it scaled (uv_xform), as the shader samples it.
    const auto [tw, th] = size->second;
    const auto texel = [](float t, float scale, float offset, int n) {
        return std::clamp(static_cast<int>(std::lround((t * scale + offset) * static_cast<float>(n))), 0, n);
    };
    const int x0 = texel(u_lo, setup_.uv_xform[0], setup_.uv_xform[2], tw), x1 = texel(u_hi, setup_.uv_xform[0], setup_.uv_xform[2], tw);
    const int y0 = texel(v_lo, setup_.uv_xform[1], setup_.uv_xform[3], th), y1 = texel(v_hi, setup_.uv_xform[1], setup_.uv_xform[3], th);
    if (x1 <= x0 || y1 <= y0) return;
    const std::array<int, 4> rect{x0, y0, x1 - x0, y1 - y0};
    if (!blade_texels_ || blade_texels_->texture != setup_.texture || blade_texels_->rect != rect) {
        // Read through a framebuffer (OpenGL ES has no glGetTexImage): only the sprite's texels, once.
        submit();
        GLint read_before = 0, draw_before = 0;
        gl_.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_before);
        gl_.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_before);
        GLuint fbo = 0, copy = 0;
        gl_.GenFramebuffers(1, &fbo);
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        gl_.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, setup_.texture, 0);
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(rect[2]) * static_cast<std::size_t>(rect[3]) * 4u);
        BladeTexels measured{setup_.texture, rect, std::nullopt};
        bool read = false;
        if (gl_.CheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
            gl_.PixelStorei(GL_PACK_ALIGNMENT, 1);
            gl_.ReadPixels(rect[0], rect[1], rect[2], rect[3], GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            read = true;
        } else {
            // A compressed image (a pack's, in ASTC on Android) cannot be a framebuffer: it is drawn into one that can,
            // the sprite's texels only (the viewport puts the whole texture around them), and read from there. Its rows
            // come upside down, which the columns do not mind.
            gl_.GenTextures(1, &copy);
            sent_params_.clear(); // the name may have been another texture's
            gl_.ActiveTexture(GL_TEXTURE0);
            gl_.BindTexture(GL_TEXTURE_2D, copy);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rect[2], rect[3], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            gl_.BindFramebuffer(GL_FRAMEBUFFER, fbo);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copy, 0);
            if (gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
                gl_.Disable(GL_DEPTH_TEST);
                gl_.Disable(GL_SCISSOR_TEST);
                gl_.Disable(GL_BLEND);
                gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                gl_.Viewport(-rect[0], -(th - rect[1] - rect[3]), tw, th);
                gl_.UseProgram(overlay_program_);
                gl_.Uniform1i(overlay_tex_, 0);
                gl_.Uniform1f(overlay_alpha_, 1.0f);
                gl_.Uniform2f(overlay_uv_max_, 1.0f, 1.0f);
                gl_.BindTexture(GL_TEXTURE_2D, setup_.texture);
                gl_.BindVertexArray(empty_vao_);
                gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                gl_.PixelStorei(GL_PACK_ALIGNMENT, 1);
                gl_.ReadPixels(0, 0, rect[2], rect[3], GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
                read = true;
            }
            gl_.BindTexture(GL_TEXTURE_2D, 0);
            gl_.BindVertexArray(vao_);
            gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
            have_state_ = false;
        }
        if (read) {
            if (const auto columns = blade_columns(rgba, rect[2], rect[3])) {
                // As fractions of the texture's width, then back in the sprite's coordinates (before uv_xform).
                const float scale = setup_.uv_xform[0], offset = setup_.uv_xform[2];
                const auto to_u = [&](float c) {
                    return ((static_cast<float>(rect[0]) + c * static_cast<float>(rect[2])) / static_cast<float>(tw) - offset) / scale;
                };
                measured.columns = std::array<float, 2>{to_u((*columns)[0]), to_u((*columns)[1])};
            }
        }
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_before));
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_before));
        gl_.DeleteFramebuffers(1, &fbo);
        if (copy != 0) gl_.DeleteTextures(1, &copy);
        std::fprintf(stderr, "[sharpness] blade in a %dx%d texture, texels %d,%d %dx%d: %s\n", tw, th, rect[0], rect[1], rect[2],
                     rect[3], measured.columns ? "found" : "not found");
        blade_texels_ = measured;
    }
    if (!blade_texels_->columns) return;
    // The hilt is on the side of the sprite's left edge (where the game puts the handle), the tip on the other.
    float u_at_left = batch_[0].u, x_left = batch_[0].x;
    for (const GpuVertex &v : batch_) {
        if (v.x < x_left) x_left = v.x, u_at_left = v.u;
    }
    auto blade = *blade_texels_->columns;
    if (std::fabs(blade[1] - u_at_left) < std::fabs(blade[0] - u_at_left)) std::swap(blade[0], blade[1]);
    if (is_third_sharpness_blade(box)) {
        const float *at = kThirdSharpnessBladeBox;
        blade = blade_past_handle(blade, u_at_left, u_at_left == u_lo ? u_hi : u_lo, (kThirdSharpnessBladeShown - at[0]) / (at[2] - at[0]));
    }
    // The light edge: 0.8 of the canvas's pixels wide, as the sprite measures them before sizing.
    const float edge = 0.8f * (u_hi - u_lo) / std::max(1.0f, box.x2 - box.x1);
    const BladeParts parts = blade_parts(blade, live_->sharpness_left.load(std::memory_order_relaxed), edge);
    const auto add = [&](const std::optional<std::array<float, 2>> &columns, std::uint8_t grey, std::uint8_t alpha) {
        if (!columns) return;
        std::array<GpuVertex, 6> piece;
        std::copy_n(batch_.begin(), 6, piece.begin());
        if (!cut_sprite_to_columns(std::span<GpuVertex>(piece), (*columns)[0], (*columns)[1])) return;
        for (GpuVertex &v : piece) {
            v.color[0] = v.color[1] = v.color[2] = grey;
            v.color[3] = static_cast<std::uint8_t>(alpha * v.color[3] / 255u);
        }
        sharpness_vertices_.insert(sharpness_vertices_.end(), piece.begin(), piece.end());
    };
    add(parts.worn, 0, 158);   // black at 62 %
    add(parts.edge, 255, 217); // white at 85 %
    if (sharpness_vertices_.empty()) return;
    // The texture modulated by the vertices' colour, blended over what is there.
    sharpness_setup_ = setup_;
    const auto set = [&](std::uint32_t reg, std::uint32_t value) {
        const int i = kKeyIndex[reg & 0xFFu];
        if (i >= 0) sharpness_setup_.key[static_cast<std::size_t>(i)] = value;
    };
    set(kTexFunc, (key_reg(setup_.key, kTexFunc) & ~0x10007u) | 0x100u); // modulate, with the texture's alpha, not doubled
    set(kAlphaBlendEnable, 1u);
    set(kBlendMode, 0x2u | (0x3u << 4u)); // source alpha, one minus source alpha, added
}

// Particles face the camera: most of their triangles at one depth (0..65535). The ground's paint, or a solid piece, lies
// in the scene, its depth changing across it.
static bool facing_camera(const GpuVertex *vertices, std::size_t count) {
    std::size_t facing = 0, triangles = 0;
    for (std::size_t i = 0; i + 3u <= count; i += 3u, ++triangles) {
        const float lo = std::min({vertices[i].z, vertices[i + 1].z, vertices[i + 2].z});
        const float hi = std::max({vertices[i].z, vertices[i + 1].z, vertices[i + 2].z});
        if (hi - lo < 2.0f) ++facing;
    }
    return triangles != 0 && facing * 10u >= triangles * 7u;
}

// A see-through effect that keeps no depth (a splash, dust), drawn before the shadows of its scene: what it covers is
// written down, for the shade of the ground behind it not to show through. `effect`: one of ours, drawn without depth.
bool GlBackend::shadow_mask_wanted(const DrawSetup &setup, const GpuVertex *vertices, std::size_t count, bool effect) {
    const auto R = [&](std::uint32_t reg) { return key_reg(setup.key, reg); };
    // What the game sorts into its effects' layers (6 and on) is an effect, whatever its size or alpha, and drawn after the
    // scene: none of the guesses below are needed for it (but characters fading out, which come there too).
    if (setup.moving && setup.layer != gpu::DrawInfo::kNoLayer && setup.layer >= 6u) {
        const bool fx = !setup.through && (R(kClearMode) & 1u) == 0 && (R(kAlphaBlendEnable) & 1u) != 0 && ((R(kVertexType) >> 9u) & 3u) == 0;
        if (fx) {
            shadow_mask_key_ = setup.key;
            shadow_mask_layer_ = setup.layer;
            shadow_mask_moving_ = true;
        }
        return fx;
    }
    const std::size_t triangles = count / 3u;
    const std::uint32_t largest = setup.largest_draw != 0 ? setup.largest_draw : static_cast<std::uint32_t>(triangles);
    // Blended over what is behind, or a glow added to it (a fixed factor for what is behind: an ice spray, a flash).
    std::uint32_t behind = (R(kBlendMode) >> 4u) & 0xFu;
    // A fixed factor for what is behind adds light only when it keeps all of it; one that dims it is a shade, not a glow.
    const std::uint32_t fix_b = R(kBlendFixedB);
    if (behind == 10u && ((fix_b & 0xFFu) < 0xF0u || ((fix_b >> 8u) & 0xFFu) < 0xF0u || ((fix_b >> 16u) & 0xFFu) < 0xF0u)) behind = 0u;
    const bool see_through = !setup.through && (R(kClearMode) & 1u) == 0 && (R(kAlphaBlendEnable) & 1u) != 0 &&
                             (R(kZTestEnable) & 1u) != 0 && ((R(kVertexType) >> 9u) & 3u) == 0 && (behind == 3u || behind == 10u);
    // Small draws (a particle each), however many: an ice spray or a snowstorm is hundreds of them in one batch.
    if (!see_through || triangles > 1024u || largest > 24u) return false;
    // An effect fades in and out: its vertices are never all opaque. What the game paints on the ground (the snow and mud of
    // a village) is: whole, and drawn every picture.
    std::uint8_t most = 0;
    for (std::size_t i = 0; i < count; ++i) most = std::max(most, vertices[i].color[3]);
    // Particles face the camera: each of their triangles at one depth. The ground's paint lies along the ground, its depth
    // changing across it. A fresh puff of dust is still opaque, so the facing tells them apart where the fading cannot.
    const bool particles = facing_camera(vertices, count);
    // A glow is light added, never the ground's paint: opaque vertices or not, it is an effect.
    if (!effect && ((R(kZWriteDisable) & 1u) == 0 || (most >= 250 && behind != 10u && !particles))) return false;
    // Drawn before a quarter of the scene's solid ground and models: the backdrop, not an effect in front of them.
    if (!shadow_solid_before_) return false;
    shadow_mask_key_ = setup.key;
    shadow_mask_layer_ = setup.layer;
    shadow_mask_moving_ = setup.moving;
    return true;
}

// Draws vertices [first, first + count) of the bound buffer again into the mask (its alpha, gathered as
// 1 - (1 - a)(1 - b); and the nearest depth), against the scene's depth, which it does not change. The draw state stays
// as emit_state set it.
void GlBackend::shadow_mask_effect(RenderTarget &rt, GLint first, GLsizei count) {
    const GLsizei w = static_cast<GLsizei>(rt.width) * scale_, h = static_cast<GLsizei>(rt.height) * scale_;
    if (shadow_mask_fbo_ == 0) {
        gl_.GenFramebuffers(1, &shadow_mask_fbo_);
        gl_.GenTextures(1, &shadow_mask_tex_);
    }
    if (shadow_mask_w_ != w || shadow_mask_h_ != h) {
        gl_.BindTexture(GL_TEXTURE_2D, shadow_mask_tex_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr); // r: covered, a: nearest depth
        set_texture_params(false, true, true);
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        shadow_mask_w_ = w;
        shadow_mask_h_ = h;
        shadow_mask_depth_ = 0;
    }
    gl_.BindFramebuffer(GL_FRAMEBUFFER, shadow_mask_fbo_);
    if (shadow_mask_depth_ != rt.depth) {
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shadow_mask_tex_, 0);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, rt.depth, 0);
        shadow_mask_depth_ = rt.depth;
        shadow_mask_frame_ = 0;
    }
    if (shadow_mask_frame_ != frame_) { // the first effect of this frame: nothing covered yet
        gl_.Disable(GL_SCISSOR_TEST);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl_.ClearColor(0, 0, 0, 1); // nothing covered, as far as can be
        gl_.Clear(GL_COLOR_BUFFER_BIT);
        gl_.ClearColor(0, 0, 0, 0);
        gl_.Enable(GL_SCISSOR_TEST); // emit_state always has it on: its rectangle is still the batch's
        shadow_mask_frame_ = frame_;
    }
    const bool glow = ((key_reg(shadow_mask_key_, kBlendMode) >> 4u) & 0xFu) == 10u;
    // What the game draws in its effects' layers is never paint lying on the ground: like a glow, it takes the shade off right
    // down to the ground (a burst of snow thrown up from it).
    const bool lifted = glow || (shadow_mask_moving_ && shadow_mask_layer_ != gpu::DrawInfo::kNoLayer && shadow_mask_layer_ >= 6u);
    gl_.ColorMask(lifted ? GL_FALSE : GL_TRUE, lifted ? GL_TRUE : GL_FALSE, GL_FALSE, GL_TRUE); // a glow into g, the rest into r
    gl_.DepthMask(GL_FALSE);
    gl_.Enable(GL_BLEND);
    gl_.BlendEquationSeparate(GL_FUNC_ADD, GL_MIN); // covered gathered; the nearest depth kept
    gl_.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ONE, GL_ONE);
    // A glow covers by the light it adds; the rest by its alpha.
    gl_.Uniform1i(uniform(draw_program_, "u_mask_out"), ((key_reg(shadow_mask_key_, kBlendMode) >> 4u) & 0xFu) == 10u ? 2 : 1);
    gl_.DrawArrays(GL_TRIANGLES, first, count);
    gl_.Uniform1i(uniform(draw_program_, "u_mask_out"), 0);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.DepthMask(GL_TRUE);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, rt.fbo);
    have_state_ = false; // blending, masks: the next batch sets its own again
}

// Effects (a weapon's glow, a monster's roar): a few see-through triangles that never get near opaque, written into the
// depth all the same. The shadows are worked out against the depth, so where an effect stood the ground behind it lost its
// shade. Drawn without writing depth they look the same, and the ground keeps it. Not the pieces on the shadows' lists, not
// the characters, and nothing large: veils over the mouths of caves and the foam on the sand take more triangles. Counted by
// draw: an effect is often drawn in a few layers alike, which join in one batch. An effect that fades in and out keeps being
// one at its most opaque: a monster's roar wrote depth there, and its square took the shade of where it stood.
bool GlBackend::shadow_effect(const DrawSetup &setup, const GpuVertex *vertices, std::size_t count) {
    if (!live_->shadow.load(std::memory_order_relaxed)) return false;
    static std::unordered_set<std::uint64_t> told; // the textures taken for effects
    if (setup.through || setup.texture == 0 || count == 0) return false;
    const auto R = [&](std::uint32_t reg) { return key_reg(setup.key, reg); };
    if ((R(kClearMode) & 1u) != 0 || (R(kAlphaBlendEnable) & 1u) == 0 || (R(kZTestEnable) & 1u) == 0 || (R(kZWriteDisable) & 1u) != 0) return false;
    if (shadow_air_textures_.count(setup.tex_hash) != 0) return true; // zone 6 of the fortress: what is air there
    // What the game sorts into its layers 6 and on (after the ground in 3 and the characters in 5: a monster's burst of snow in
    // 6, sparks and glows in 7) is an effect from its first picture, however opaque and however big its batch: the burst of
    // snow is at its most opaque when it is biggest, and the shade showed on it until it faded. But the map's own textures
    // there (the jungle's plants), and characters fading out.
    if (setup.moving && setup.layer != gpu::DrawInfo::kNoLayer && setup.layer >= 6u && ((R(kVertexType) >> 9u) & 3u) == 0) {
        told.insert(setup.tex_hash);
        return true;
    }
    if (setup.haze || setup.listed) return false;
    if ((setup.largest_draw != 0 ? setup.largest_draw : count / 3u) > 16u) return false;
    if (((R(kVertexType) >> 9u) & 3u) != 0) return false; // skinned
    std::uint8_t most = 0;
    for (std::size_t i = 0; i < count; ++i) most = std::max(most, vertices[i].color[3]);
    // An effect fades in and out: once its texture was taken for one, it stays one at its most opaque too (but not in a large batch).
    if (most >= 200 && (told.count(setup.tex_hash) == 0 || count / 3u > 64u)) return false;
    told.insert(setup.tex_hash);
    return true;
}

// HUD size: only the quest HUD is sized. The game does not draw its 2D in one run: it sorts it into layers (a table of
// jumps at the start of its display list, one entry per layer, gpu::DrawInfo::layer), and the quest HUD has two layers
// to itself (seen in a quest with a long sword, 2026-11-09):
// - the layer with the clock holds, from the clock on, the clock, the health and stamina bars, the weapon's own gauge (the long
//   sword's spirit bar), the sharpness, the name plates of the hunter, a comrade and the other hunters, and the icons of
//   the effects next to them. All of it shrinks into the top left corner. The names over the other hunters' heads come
//   in it too, and stay over their heads (quest_tag_letter);
// - the next layer holds the minimap and the item panel (the item bar, also while L opens it, and with the list of
//   coatings or shots on top), which shrink into their corners. The game's start menu takes that layer over while it
//   is open, with the minimap and the item panel gone: it keeps its size.
// The supply box, the messages and every other menu are in later layers and keep their size (but for the cursor of the
// coatings' list, see hud_over), and so do the village and the start screens, where no layer has the clock. Nothing carries over from one flip to the next.
// Portable 3rd has all of its HUD in one layer, see size_hud.
// Before, the HUD was found by where each piece lies, as one run of draws: every piece nobody had listed (a comrade's
// plate, a hot drink's icon, the long sword's spirit bar) ended the run and left what followed at full size.
// Sizing the menus too was tried and dropped: the game only hands over loose 2D draws, nothing says which belong to
// one panel or which corner it hangs from, and every rule that guessed it from positions pulled some menu apart or
// made screens change size back and forth. Doing it well needs the game's own layout code (where each element is
// anchored), not guesses from the outside.
constexpr float kHudClock[4] = {8.0f, 8.0f, 60.0f, 56.0f}; // the clock's box (measured, EU, US and JP alike)
constexpr float kHudClockRaised = 2.0f; // Freedom DX draws it this much higher
// The clock may come alone or in one batch with the pieces drawn next to it (draws with the same state are drawn
// together): a batch that starts at the clock's corner, covers the clock and stays within the HUD's rows (the fourth
// name plate ends at y 133). Menus start their windows at the screen's corner, not the clock's.
template <typename Box> bool hud_is_clock(const Box &b) {
    return std::fabs(b.x1 - kHudClock[0]) < 1.5f && b.y1 > kHudClock[1] - kHudClockRaised - 1.5f && b.y1 < kHudClock[1] + 1.5f &&
           b.x2 >= kHudClock[2] - 1.5f && b.y2 >= kHudClock[3] - kHudClockRaised - 1.5f && b.y2 <= 160.0f;
}
// Something in the clock's corner (for the log: a flip with it and no HUD found is described in full).
template <typename Box> bool hud_in_clock_corner(const Box &b) { return b.x1 < 16.0f && b.y1 < 16.0f && b.y2 <= 80.0f; }
// The layer after the clock's holds two things, one after the other. First the minimap: pieces inside a square in the
// top right corner (measured: 316,32 to 468,184; until the player takes the map from the supply box only the visited
// areas and marks, the smallest 12x12). Then the item panel, which starts with the corner of its frame at x 312, left
// of that square: the item bar in the bottom right (from y 208), taller while L opens it (from y 200), and taller
// still (from y 128, over the minimap's place) with the list of a bow's coatings or a bowgun's shots on top of it. It
// is one panel, so all of it shrinks into the bottom right corner, whatever its height. The start menu's window, which
// takes the layer over, starts with the 8-high corner of its frame at y 40 (x 344, 328 or 232 as the window is wide).
// Only the layer's first piece and the item panel's start are recognised; everything in between follows them, so a
// minimap mark that reaches past the square (a monster's icon at its edge) stays with the minimap, and a longer panel
// stays one panel. Checked against every recorded quest (EU and FUComplete, every weapon, menus): the minimap always
// comes first and the item panel always starts with that corner.
// Freedom's square is a few pixels further down and right (measured: 324,36 to 476,188); the bounds take both.
template <typename Box> bool hud_in_map_square(const Box &b) {
    return b.x1 >= 314.0f && b.y1 >= 30.0f && b.x2 <= 478.0f && b.y2 <= 190.0f;
}
// A small piece in the left half below the clock, as Freedom draws first in the layer after the clock's (measured:
// 16,80 to 67,131). Freedom Unite's layer starts with the minimap or the item panel, and its start menu with a corner
// at x 232 or more.
template <typename Box> bool hud_left_piece(const Box &b) {
    return b.x2 < 200.0f && b.y1 >= 60.0f && b.y2 <= 160.0f && b.x2 - b.x1 <= 64.0f && b.y2 - b.y1 <= 64.0f;
}
template <typename Box> bool hud_menu_frame(const Box &b) { return std::fabs(b.y1 - 40.0f) < 2.0f && b.y2 - b.y1 < 10.0f; }
template <typename Box> bool hud_on_map(const Box &b) { return hud_in_map_square(b) && !hud_menu_frame(b); }
// The item panel's first piece: the corner of its frame (x 312), or anything below the minimap's square.
template <typename Box> bool hud_item_panel_start(const Box &b) {
    return (b.x1 >= 304.0f && b.x1 < 314.0f && b.y1 >= 100.0f && b.x2 - b.x1 <= 32.0f) || b.y1 >= 190.0f;
}
// The coatings' or shots' list has a cursor (a bracket around the chosen row and two button marks), drawn in the layer
// after: pieces over the item panel while it is that tall (the supply box and the menus of that layer come with the
// item panel hidden, or leave it alone). They shrink with the panel.
constexpr float kHudItemPanelTall = 190.0f; // a panel that starts above this holds the list
// A window's background is one draw at least 32 wide, 12 high and 32x32 in area: the start menu's is 96x128, the
// banner over an area's exit ("To Pokke Farm") 176x16. A letter is 7x14, a name tag's pieces at most 24x24.
// A window's frame, around its background: 16 wide, and its lines of text start over it (the start menu's background
// starts at x 360, its text at 352).
constexpr float kPanelFrame = 24.0f; // and some windows' text starts further out (the quest details)
template <typename Box> bool hud_panel(const Box &b) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    return w >= 32.0f && h >= 12.0f && w * h >= 32.0f * 32.0f;
}
template <typename Box> bool hud_over(const Box &b, const Box &panel) {
    return b.x1 <= panel.x2 + 8.0f && panel.x1 <= b.x2 + 8.0f && b.y1 <= panel.y2 + 8.0f && panel.y1 <= b.y2 + 8.0f;
}

// Widescreen: where a piece of 2D is narrowed toward. The game draws a name tag (a weapon icon, then each letter, each
// its own small 2D draw) where a hunter's head is on screen, after the 3D, in a layer of its own. Narrowed toward the
// middle like other 2D, a tag of a hunter away from the middle would leave its head; narrowed toward its own middle, it
// stays where the game put it (over the head, by the wider camera) and only gets thinner. A piece is a tag's when it is
// small and a skinned 3D draw (a hunter's head or hood) has its top right under the piece's bottom, across the piece's
// middle. Its anchor is the middle of the tag as the last flip drew it (found by its row), so it does not follow the
// figure's box, which changes with every arm and weapon movement; a tag new this flip takes the figure's middle. The
// other pieces of the same tag (on the same row, next to it) take the anchor the first one found, so the letters keep
// their spacing. A window's text is drawn the same way, letter by letter, and stays with its window: never a tag on a
// window's background (frame included) or in a layer that holds a window, this flip or the last (a tag's layer holds
// none; a menu's page counter over the hunter's head was taken for one). Anything else: the middle.
// Whether a piece is on a line of a window's text, this flip's or the last's: the same row, next to it.
bool GlBackend::window_row(float x1, float y2, float x2) const {
    for (const auto *rows : {&window_rows_, &last_window_rows_}) {
        for (const auto &r : *rows) {
            if (std::fabs(r[0] - y2) <= 2.0f && x1 <= r[2] + 24.0f && x2 >= r[1] - 24.0f) return true;
        }
    }
    return false;
}

float GlBackend::tag_anchor(float x1, float y1, float x2, float y2) {
    if (x2 - x1 > 24.0f || y2 - y1 > 24.0f || figure_draws_.empty()) return 240.0f;
    if (panel_layers_.contains(batch_layer_) || last_panel_layers_.contains(batch_layer_)) return 240.0f;
    const float middle = 0.5f * (x1 + x2);
    const float row = 0.5f * (y1 + y2);
    for (const auto &p : panels_) {
        if (middle >= p[0] - kPanelFrame && middle <= p[2] + kPanelFrame && row >= p[1] - kPanelFrame &&
            row <= p[3] + kPanelFrame) {
            // A line of the window's text: its first letter may come before the window's background reaches it
            // (it starts over the frame), and is then known by the line it starts (window_row).
            if (window_rows_.size() < 128) {
                bool joined = false;
                for (auto &r : window_rows_) {
                    if (std::fabs(r[0] - y2) <= 2.0f && x1 <= r[2] + 24.0f && x2 >= r[1] - 24.0f) {
                        r[1] = std::min(r[1], x1);
                        r[2] = std::max(r[2], x2);
                        joined = true;
                        break;
                    }
                }
                if (!joined) window_rows_.push_back({y2, x1, x2});
            }
            return 240.0f;
        }
    }
    if (window_row(x1, y2, x2)) return 240.0f;
    for (std::size_t i = 0; i < tags_.size(); ++i) { // a piece of a tag already placed this flip; the tag grows with it
        auto &tag = tags_[i];
        if (std::fabs(tag[1] - y2) <= 4.0f && x1 <= tag[3] + 40.0f && x2 >= tag[2] - 40.0f) {
            tag[2] = std::min(tag[2], x1);
            tag[3] = std::max(tag[3], x2);
            if (tag_pieces_[i].size() < 32) tag_pieces_[i].push_back(x1);
            return tag[0];
        }
    }
    // The same tag in the last flip: its middle then, moved as this piece moved since. The piece is matched to the
    // nearest piece of that tag, not to its first one (the game does not always draw them in the same order), and a
    // tag known from the last flip needs no figure under it: the head's box changes with every movement, and the
    // weapon icon, a little higher than the letters, lost its figure in some flips and went to the middle alone.
    float best = 240.0f, nearest = 1e9f;
    for (std::size_t i = 0; i < last_tags_.size(); ++i) {
        const auto &last = last_tags_[i];
        if (std::fabs(last[1] - y2) > 8.0f || x1 > last[3] + 24.0f || x2 < last[2] - 24.0f) continue;
        for (const float piece : last_tag_pieces_[i]) {
            if (std::fabs(piece - x1) < nearest) {
                nearest = std::fabs(piece - x1);
                best = 0.5f * (last[2] + last[3]) + (x1 - piece);
            }
        }
    }
    if (nearest >= 1e9f) { // a new tag: the figure under it, a skinned draw whose top is right under the piece
        float best_above = 1e9f;
        for (const auto &d : figure_draws_) {
            if (d[3] - d[1] < 4.0f || d[2] - d[0] > 160.0f) continue; // a speck, or a monster
            const float above = d[1] - y2; // the draw's top under the piece's bottom
            if (above < -12.0f || above > 28.0f || middle < d[0] - 24.0f || middle > d[2] + 24.0f) continue;
            if (std::fabs(above) < best_above) {
                best_above = std::fabs(above);
                best = 0.5f * (d[0] + d[2]);
            }
        }
        if (best_above >= 1e9f) return 240.0f;
    }
    if (tags_.size() < 64) {
        tags_.push_back({best, y2, x1, x2});
        tag_pieces_.push_back({x1});
    }
    return best;
}

// In a quest the game draws the other hunters' names over their heads in the clock's layer, after the name plates on the
// left (measured 2026-12-17, Freedom Unite and Freedom 2): no weapon icon, each letter its own 8x14 draw. They belong to
// the hunters, not to the HUD: taken for a part of it, they shrank toward the top left corner with a sized HUD and went
// to the left edge in a wide window, far from their hunter. The plates' letters have the same size, two rows below the
// top of their plate.
template <typename Box> bool quest_tag_letter(const Box &b, const std::vector<std::array<float, 4>> &plates) {
    if (std::fabs(b.x2 - b.x1 - 8.0f) > 0.6f || std::fabs(b.y2 - b.y1 - 14.0f) > 0.6f) return false;
    for (const auto &p : plates) {
        if (std::fabs(b.y1 - p[1] - 2.0f) <= 0.6f && b.x1 >= p[0] - 1.0f && b.x2 <= p[2] + 8.0f) return false;
    }
    return true;
}
// The middle of a plate: 72x16, at the left edge (x 24).
template <typename Box> bool hud_name_plate(const Box &b) {
    return b.x1 >= 16.0f && b.x1 <= 32.0f && b.x2 - b.x1 >= 48.0f && b.x2 - b.x1 <= 96.0f && std::fabs(b.y2 - b.y1 - 16.0f) <= 1.0f;
}

// Portable 3rd's quest HUD starts with other pieces; its clock's frame (measured 2026-12-17: 2,4 to 69,50) marks its layer.
template <typename Box> bool third_hud_clock(const Box &b) {
    return std::fabs(b.x1 - 2.0f) < 1.5f && std::fabs(b.y1 - 4.0f) < 1.5f && std::fabs(b.x2 - 69.0f) < 1.5f && std::fabs(b.y2 - 50.0f) < 1.5f;
}
// The icon over the hunter where there is something to gather, take or use (measured 2026-12-24): after the clock, in the
// same layer, five pieces: the button's shadow and the button, the two halves of a 38x37 diamond, and the picture on it.
// They follow the hunter, so they are no part of a corner; text is lower than any of them (14).
template <typename Box> bool third_hud_icon(const Box &b, std::size_t vertices) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    return vertices == 6 && w >= 15.5f && w <= 40.0f && h >= 15.5f && h <= 40.0f && b.x1 >= 104.0f && b.y1 >= 56.0f;
}
// The middle of that icon's diamond, from the first of its pieces: the button hangs from its lower right.
template <typename Box> std::array<float, 2> third_hud_icon_middle(const Box &b) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    if (h > 30.0f && w < 0.6f * h) return {b.x2, 0.5f * (b.y1 + b.y2)}; // the diamond's left half
    if (w < 20.0f) return {b.x2 - 24.0f, b.y2 - 25.5f};                 // the button
    return {0.5f * (b.x1 + b.x2), 0.5f * (b.y1 + b.y2)};
}
// Another piece of it, once the first one said where it is: also when the hunter stands so high on the screen that the diamond
// is where the health bar ends.
template <typename Box> bool third_hud_icon_piece(const Box &b, std::size_t vertices, const std::array<float, 2> &middle) {
    const float w = b.x2 - b.x1, h = b.y2 - b.y1;
    return vertices == 6 && w >= 12.0f && w <= 40.0f && h >= 15.5f && h <= 40.0f && b.x1 >= middle[0] - 21.0f && b.x2 <= middle[0] + 46.0f &&
           b.y1 >= middle[1] - 21.0f && b.y2 <= middle[1] + 36.0f;
}
// How many uses are left of what it asks for (nets, pickaxes): a letter of 8x14, or two, on a dark disc at the diamond's right.
inline bool third_hud_icon_count(float x, float y, const std::array<float, 2> &middle) {
    return x >= middle[0] + 8.0f && x <= middle[0] + 46.0f && y >= middle[1] - 14.0f && y <= middle[1] + 22.0f;
}
constexpr float kThirdHudTop = 100.0f; // its health bar, which reaches past the middle, is above this; the item panel's text below
// There all the names may come in one draw, a letter of 8x14 every two triangles. Calls f(first vertex, count, left, right)
// for each name; returns false, without a call, when the draw holds anything else.
template <typename F> bool each_quest_name(const std::vector<GpuVertex> &batch, F f) {
    struct Name {
        std::size_t first, count;
        float x1, x2, y2;
    };
    std::vector<Name> names;
    if (batch.empty() || batch.size() % 6u != 0) return false;
    for (std::size_t i = 0; i < batch.size(); i += 6u) {
        float x1 = batch[i].x, x2 = x1, y1 = batch[i].y, y2 = y1;
        for (std::size_t k = 1; k < 6u; ++k) {
            x1 = std::min(x1, batch[i + k].x);
            x2 = std::max(x2, batch[i + k].x);
            y1 = std::min(y1, batch[i + k].y);
            y2 = std::max(y2, batch[i + k].y);
        }
        if (std::fabs(x2 - x1 - 8.0f) > 0.6f || std::fabs(y2 - y1 - 14.0f) > 0.6f) return false;
        if (!names.empty() && std::fabs(names.back().y2 - y2) <= 0.6f && x1 >= names.back().x2 - 1.0f && x1 <= names.back().x2 + 17.0f) {
            names.back().count += 6u;
            names.back().x2 = x2;
        } else {
            names.push_back({i, 6u, x1, x2, y2});
        }
    }
    for (const Name &n : names) f(n.first, n.count, n.x1, n.x2);
    return true;
}

// Widescreen: such a name is narrowed toward its own middle, wherever its hunter is, also far away or behind a hill,
// where no figure is drawn under it. Its letters come one after the other, so its width is the one the same name had
// in the last flip (they come in the hunters' order); a new name counts as four letters wide for one flip.
float GlBackend::quest_tag_anchor(float x1, float x2, float y2) {
    if (!quest_tags_.empty()) {
        QuestTag &tag = quest_tags_.back();
        if (std::fabs(tag.y2 - y2) <= 0.6f && x1 >= tag.x2 - 1.0f && x1 <= tag.x2 + 17.0f) { // its next letter, or a space
            tag.x2 = x2;
            return tag.anchor;
        }
    }
    const std::size_t i = quest_tags_.size();
    const float width = i < last_quest_tags_.size() ? last_quest_tags_[i].x2 - last_quest_tags_[i].x1 : 32.0f;
    const float anchor = x1 + 0.5f * width;
    if (i < 16) quest_tags_.push_back({x1, x2, y2, anchor});
    return anchor;
}

// HUD size for the 2D batch about to be drawn: places it (see above), then sizes its vertices and its scissor.
void GlBackend::size_hud() {
    setup_.hud[0] = 1.0f;
    setup_.wide[0] = 1.0f;
    setup_.wide_names = false;
    HudBox box{1e9f, 1e9f, -1e9f, -1e9f};
    for (const GpuVertex &v : batch_) {
        box.x1 = std::min(box.x1, v.x);
        box.y1 = std::min(box.y1, v.y);
        box.x2 = std::max(box.x2, v.x);
        box.y2 = std::max(box.y2, v.y);
    }
    const char *skip = nullptr;
    if ((key_reg(setup_.key, kClearMode) & 1u) != 0) skip = "clear";
    else if (setup_.self_sampled) skip = "copy of its own target";
    else if (!shown_target(setup_.target)) skip = "not on a shown screen";
    else if ((box.x2 - box.x1 >= 448.0f && box.y2 - box.y1 >= 32.0f && (box.x1 < 8.0f || box.x2 > 472.0f)) ||
             box.y2 - box.y1 >= 256.0f ||
             (box.x1 <= 0.5f && box.x2 >= 479.5f && (box.y1 <= 0.5f || box.y2 >= 271.5f))) {
        // The whole screen, or all of its width or height: a fade, a background, the darkening of a snowstorm drawn in
        // strips the screen's height. Narrowed, it would leave bands at the sides; it stretches with the picture. (Not
        // a thin bar across: the quest HUD's longest health bar is one; nor a window with a margin at both sides, as
        // Portable 3rd's dialogs. A bar along the screen's top or bottom is: the frame of a quest's banners.)
        skip = "whole screen";
    }
    const char *what = "";
    bool sized = false;
    bool text = false, icon = false; // Portable 3rd's: a letter every two triangles, the icon over the hunter
    float ax = 0.0f, ay = 0.0f;
    if (skip == nullptr) {
        ++hud_drawn_;
        // Which layer this draw is in, and whether it is the first one of that layer placed.
        const bool first = batch_layer_ != hud_seen_layer_;
        hud_seen_layer_ = batch_layer_;
        // The layer starts with the clock, or with the sight of a bowgun or a bow while aiming, which is no part of the
        // HUD and keeps its size: the HUD is the clock and what follows it.
        if (hud_layer_ == kNoLayer && hud_is_clock(box)) hud_layer_ = batch_layer_;
        if (hud_layer_ == kNoLayer && third_hud_clock(box)) {
            third_hud_layer_ = batch_layer_;
            hud_right_ = HudRight::unknown; // the pieces of the right are done
        }
        if (hud_layer_ != kNoLayer && batch_layer_ == hud_layer_ && quest_tag_letter(box, name_plates_)) {
            what = "name over a hunter";
        } else if (hud_layer_ == kNoLayer && last_third_hud_layer_ != kNoLayer && batch_layer_ + 1u == last_third_hud_layer_ &&
                   setup_.texture != 0 && each_quest_name(batch_, [](std::size_t, std::size_t, float, float) {})) {
            what = "Names over hunters";
        } else if (hud_layer_ == kNoLayer && (batch_layer_ == third_hud_layer_ || batch_layer_ == last_third_hud_layer_)) {
            // Portable 3rd's HUD: all of it in one layer, known from the last flip until its clock comes. First the
            // sharpness, the minimap and the item panel, then the clock and what hangs from it, and last the text of
            // both sides, often in one draw.
            const bool before = third_hud_layer_ == kNoLayer, right = before && box.x2 > 240.0f;
            icon = !before && setup_.texture != 0 &&
                   (hud_icon_ ? third_hud_icon_piece(box, batch_.size(), *hud_icon_) : third_hud_icon(box, batch_.size()));
            if (icon && !hud_icon_) hud_icon_ = third_hud_icon_middle(box);
            if (right && hud_right_ != HudRight::items) hud_right_ = hud_item_panel_start(box) ? HudRight::items : HudRight::map;
            text = !before && !icon && batch_.size() % 6u == 0 &&
                   ((box.x2 > 240.0f && box.y2 > kThirdHudTop) || (hud_icon_ && third_hud_icon_count(box.x1, box.y1, *hud_icon_)));
            what = icon ? "over the hunter" : text ? "HUD text" : !right ? "health" : hud_right_ == HudRight::map ? "minimap" : "items";
            sized = true;
            ax = icon ? (*hud_icon_)[0] : right ? 480.0f : 0.0f;
            ay = icon ? (*hud_icon_)[1] : right && hud_right_ == HudRight::items ? 272.0f : 0.0f;
        } else if (hud_layer_ != kNoLayer && batch_layer_ == hud_layer_) {
            if (hud_name_plate(box)) name_plates_.push_back({box.x1, box.y1, box.x2, box.y2});
            // All of it but the names over the hunters, wherever it reaches: shrinking toward the top left corner keeps
            // everything on screen, and the HUD's pieces change with the game's state (a Max Potion's longer health bar
            // reaches the screen's right edge), so no limit from the outside fits them all.
            what = "health";
            sized = true;
            ax = 0.0f;
            ay = 0.0f;
        } else if (hud_layer_ != kNoLayer && batch_layer_ == hud_layer_ + 1u && (first || hud_right_ == HudRight::unknown) &&
                   hud_left_piece(box)) {
            // Freedom starts the layer with a piece under the health bar, on the left, before the minimap: it shrinks
            // with the health bar, and the next piece tells what the layer is.
            hud_right_ = HudRight::unknown;
            what = "health (left)";
            sized = true;
            ax = 0.0f;
            ay = 0.0f;
        } else if (hud_layer_ != kNoLayer && batch_layer_ == hud_layer_ + 1u) {
            if (first || hud_right_ == HudRight::unknown)
                hud_right_ = hud_item_panel_start(box) ? HudRight::items : hud_on_map(box) ? HudRight::map : HudRight::menu;
            if (hud_right_ == HudRight::map && hud_item_panel_start(box)) hud_right_ = HudRight::items; // the minimap is over
            if (hud_right_ == HudRight::menu || box.x1 < 240.0f) {
                what = hud_right_ == HudRight::menu ? "kept (menu)" : "kept";
            } else {
                const bool map = hud_right_ == HudRight::map;
                what = map ? "minimap" : "items";
                sized = true;
                ax = 480.0f;
                ay = map ? 0.0f : 272.0f;
                if (!map) {
                    hud_items_.x1 = std::min(hud_items_.x1, box.x1);
                    hud_items_.y1 = std::min(hud_items_.y1, box.y1);
                    hud_items_.x2 = std::max(hud_items_.x2, box.x2);
                    hud_items_.y2 = std::max(hud_items_.y2, box.y2);
                }
            }
        } else if (hud_layer_ != kNoLayer && batch_layer_ == hud_layer_ + 2u && hud_right_ == HudRight::items &&
                   hud_items_.y1 < kHudItemPanelTall && hud_over(box, hud_items_)) {
            what = "items (cursor)";
            sized = true;
            ax = 480.0f;
            ay = 272.0f;
        } else {
            what = "kept";
        }
    }
    if (hud_log_ && skip == nullptr) {
        hud_flip_boxes_.push_back(box);
        hud_flip_kinds_.push_back(what);
        hud_corner_seen_ = hud_corner_seen_ || hud_in_clock_corner(box);
    }
    if (hud_log_flip_) {
        std::fprintf(stderr, "[hud] 2D layer=%u target=%06X tex=%s %gx%g verts=%zu box=(%.0f,%.0f)-(%.0f,%.0f) scissor=%u,%u-%u,%u blend=%u ",
                     static_cast<unsigned>(batch_layer_), static_cast<unsigned>(setup_.target), setup_.texture != 0 ? "yes" : "no", setup_.tex_width, setup_.tex_height, batch_.size(),
                     box.x1, box.y1, box.x2, box.y2, key_reg(setup_.key, kScissor1) & 0x3FFu,
                     (key_reg(setup_.key, kScissor1) >> 10u) & 0x3FFu, key_reg(setup_.key, kScissor2) & 0x3FFu,
                     (key_reg(setup_.key, kScissor2) >> 10u) & 0x3FFu, key_reg(setup_.key, kAlphaBlendEnable) & 1u);
        if (skip != nullptr) std::fprintf(stderr, "skip: %s\n", skip);
        else std::fprintf(stderr, "%s\n", what);
    }
    const int size = live_->hud_size.load(std::memory_order_relaxed);
    const float s = skip == nullptr && sized && size > 0 && size < 100 ? static_cast<float>(size) / 100.0f : 1.0f;
    // Widescreen: over a 3D picture that will be stretched to the window, 2D is narrowed by as much, so it keeps its
    // shape. The quest HUD goes to the edge it sits at (the clock's layer to the left, the minimap and the item panel
    // to the right), everything else toward the middle. What covers the whole screen (fades, backgrounds) is stretched
    // with the picture, and so is all 2D on screens without 3D (menus, which are then shown at the PSP's shape).
    float narrow = 1.0f, toward = 240.0f;
    const bool names = what[0] == 'N'; // Portable 3rd's: one or more names in one draw
    if (skip == nullptr && (frame_has_3d_ || last_flip_had_3d_) && frame_stretch_ > 1.0f) {
        narrow = 1.0f / frame_stretch_;
        if (icon) toward = ax;                                      // it stays over the hunter
        else if (what[0] == 'h') toward = 0.0f;                     // health: the clock's layer
        else if (what[0] == 'm' || what[0] == 'i') toward = 480.0f; // minimap, items, items (cursor)
        else if (what[0] == 'n') toward = quest_tag_anchor(box.x1, box.x2, box.y2); // a name over a hunter
        else if (!names) toward = tag_anchor(box.x1, box.y1, box.x2, box.y2); // a name tag: its figure; else the middle
        if (hud_panel(box) && panels_.size() < 64) {
            panels_.push_back({box.x1, box.y1, box.x2, box.y2});
            panel_layers_.insert(batch_layer_);
        }
    }
    if (s < 1.0f || narrow < 1.0f) {
        if (names) { // each toward its own middle, here; the loop below then leaves their x alone
            each_quest_name(batch_, [&](std::size_t first, std::size_t count, float x1, float x2) {
                const float middle = 0.5f * (x1 + x2);
                for (std::size_t i = first; i < first + count; ++i) batch_[i].x = middle + (batch_[i].x - middle) * narrow;
            });
        }
        bool inside = true; // texture coordinates (through mode: 0..1 across the texture)
        for (std::size_t i = 0; i < batch_.size(); ++i) {
            GpuVertex &v = batch_[i];
            if (text && i % 6u == 0) { // the item panel's to its corner, the name plates' to theirs, the icon's with it
                const bool items = v.x >= 240.0f && v.y >= kThirdHudTop;
                ax = toward = items ? 480.0f : 0.0f;
                ay = items ? 272.0f : 0.0f;
                if (hud_icon_ && third_hud_icon_count(v.x, v.y, *hud_icon_)) {
                    ax = toward = (*hud_icon_)[0];
                    ay = (*hud_icon_)[1];
                }
            }
            v.x = ax + (v.x - ax) * s;
            v.y = ay + (v.y - ay) * s;
            if (!names) v.x = toward + (v.x - toward) * narrow;
            inside = inside && v.u >= -1e-3f && v.u <= 1.001f && v.v >= -1e-3f && v.v <= 1.001f;
        }
        // A sized piece is drawn filtered (emit_state): at its edges the filter would take half a texel from outside
        // the piece, which in the game's HUD textures is the next piece over, and left thin dark lines along the
        // health and stamina bars (issue #91). Each triangle's texture coordinates are pulled in by half a texel at
        // its extremes, so the filter stays inside the piece (a sprite's two triangles each span its whole rectangle).
        if (setup_.texture != 0 && setup_.tex_width > 0.0f && setup_.tex_height > 0.0f) {
            const float half_u = 0.5f / setup_.tex_width, half_v = 0.5f / setup_.tex_height;
            for (std::size_t i = 0; i + 3u <= batch_.size(); i += 3u) {
                GpuVertex *t = batch_.data() + i;
                const float u_low = std::min({t[0].u, t[1].u, t[2].u}), u_high = std::max({t[0].u, t[1].u, t[2].u});
                const float v_low = std::min({t[0].v, t[1].v, t[2].v}), v_high = std::max({t[0].v, t[1].v, t[2].v});
                const bool wide = u_high - u_low > 2.0f * half_u * 2.0f, tall = v_high - v_low > 2.0f * half_v * 2.0f;
                for (int k = 0; k < 3; ++k) {
                    if (wide) t[k].u += t[k].u == u_low ? half_u : t[k].u == u_high ? -half_u : 0.0f;
                    if (tall) t[k].v += t[k].v == v_low ? half_v : t[k].v == v_high ? -half_v : 0.0f;
                }
            }
        }
        setup_.hud[0] = s;
        setup_.hud[1] = ax;
        setup_.hud[2] = ay;
        setup_.wide[0] = narrow;
        setup_.wide[1] = toward;
        setup_.wide_names = names || text || what[0] == 'n';
        setup_.hud_clamp = inside;
    }
}

// At the flip: the next flip's 2D draws start the HUD's run again.
void GlBackend::finish_hud_flip() {
    // Both clock layouts identify a quest. Keep their sizing rules separate.
    const bool quest_hud = hud_layer_ != kNoLayer || third_hud_layer_ != kNoLayer;
    if (hud_log_flip_) {
        std::fprintf(stderr, "[hud] flip %llu: %zu 2D draws on screen, %zu 3D draws on screen after the first of them%s\n",
                     static_cast<unsigned long long>(frame_), hud_drawn_, hud_3d_after_, quest_hud ? ", in a quest" : "");
    }
    // A flip with something in the clock's corner but no HUD found: described in full (at most once a second).
    if (hud_log_ && hud_corner_seen_ && !quest_hud && frame_ >= hud_missed_logged_ + 30) {
        hud_missed_logged_ = frame_;
        std::fprintf(stderr, "[hud] flip %llu: no HUD found, %zu 2D draws:\n", static_cast<unsigned long long>(frame_), hud_flip_boxes_.size());
        for (std::size_t i = 0; i < hud_flip_boxes_.size(); ++i) {
            const HudBox &b = hud_flip_boxes_[i];
            std::fprintf(stderr, "[hud]   (%.0f,%.0f)-(%.0f,%.0f) %s\n", b.x1, b.y1, b.x2, b.y2, hud_flip_kinds_[i]);
        }
    }
    live_->quest_hud.store(quest_hud, std::memory_order_relaxed);
    hud_flip_boxes_.clear();
    hud_flip_kinds_.clear();
    hud_corner_seen_ = false;
    hud_layer_ = hud_seen_layer_ = kNoLayer;
    hud_right_ = HudRight::unknown;
    hud_items_ = HudBox{1e9f, 1e9f, -1e9f, -1e9f};
    hud_drawn_ = hud_3d_after_ = 0;
    last_quest_tags_ = std::move(quest_tags_);
    quest_tags_.clear();
    name_plates_.clear();
    last_third_hud_layer_ = third_hud_layer_;
    third_hud_layer_ = kNoLayer;
    hud_icon_.reset();
}

void GlBackend::submit() {
    if (pending_.empty()) return;
    ++submits_;
    if (textures_changed_ && window_backend_ != nullptr) { // for the window thread's pictures (hand_flip)
        if (textures_ready_ != nullptr) gl_.DeleteSync(textures_ready_);
        textures_ready_ = gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        textures_changed_ = false;
    }
    gpu_clock_.mark("idle");
    gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
    gl_.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(pending_vertices_.size() * sizeof(GpuVertex)), pending_vertices_.data(),
                   GL_STREAM_DRAW);
    forget_state();
    for (const PendingDraw &d : pending_) {
        const auto target = targets_.find(d.setup.target);
        if (target == targets_.end()) continue;
        emit_state(d.setup, target->second);
        if (d.effect) send(kSentDepthMask, {0u}, [&] { gl_.DepthMask(GL_FALSE); });
        if (d.setup.clears) clear_target(d.setup, target->second);
        else draw_range(d.first, d.count);
    }
    finish_run();
    // The other passes count on being able to write depth after an effect.
    if (sent_known_[kSentDepthMask] && sent_[kSentDepthMask][0] == 0u) gl_.DepthMask(GL_TRUE);
    gpu_clock_.mark("flip");
    pending_.clear();
    pending_vertices_.clear();
}

// ---------------------------------------------------------------- transfers and presentation

void GlBackend::upload_rect(RenderTarget &rt, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    const std::uint32_t bpp = rt.bytes_per_pixel();
    pixels_.resize(static_cast<std::size_t>(w) * h);
    for (std::uint32_t row = 0; row < h; ++row) {
        const std::uint32_t address = 0x04000000u + rt.address + ((y + row) * rt.stride + x) * bpp;
        const std::uint8_t *p = memory_.raw_pointer(address, w * bpp);
        for (std::uint32_t col = 0; col < w; ++col) {
            pixels_[static_cast<std::size_t>(row) * w + col] = p != nullptr ? framebuffer_pixel(p + col * bpp, rt.format) : 0u;
        }
    }
    gl_.BindTexture(GL_TEXTURE_2D, upload_texture_);
    gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, pixels_.data());
    set_texture_params(false, true, true);
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, copy_fbo_);
    gl_.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, upload_texture_, 0);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, rt.fbo);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.BlitFramebuffer(0, 0, static_cast<GLint>(w), static_cast<GLint>(h), static_cast<GLint>(x) * scale_,
                        static_cast<GLint>(y) * scale_, static_cast<GLint>(x + w) * scale_, static_cast<GLint>(y + h) * scale_,
                        GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

// A rectangle of a render target written into guest RAM at the PSP's resolution, in the target's format: each PSP pixel is
// the average of the scale x scale pixels drawn for it.
void GlBackend::copy_to_ram(RenderTarget &from, std::uint32_t src, std::uint32_t sx, std::uint32_t sy, std::uint32_t dst,
                            std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy, std::uint32_t width,
                            std::uint32_t height) {
    const std::uint32_t bpp = from.bytes_per_pixel();
    const std::uint32_t src_offset = ((src & 0x001FFFFFu) - from.address) / bpp;
    const std::uint32_t fx = src_offset % from.stride + sx, fy = src_offset / from.stride + sy;
    if (fx >= from.width || fy >= from.height) return;
    width = std::min(width, from.width - fx);
    height = std::min(height, from.height - fy);
    const std::uint32_t s = static_cast<std::uint32_t>(scale_);
    const std::uint32_t w = width * s, h = height * s;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u);
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, from.fbo);
    gl_.PixelStorei(GL_PACK_ALIGNMENT, 1);
    gl_.ReadPixels(static_cast<GLint>(fx * s), static_cast<GLint>(fy * s), static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                   GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    const std::uint32_t samples = s * s;
    for (std::uint32_t y = 0; y < height; ++y) {
        std::uint8_t *row = memory_.raw_pointer(dst + ((dy + y) * dst_stride + dx) * bpp, width * bpp);
        if (row == nullptr) continue;
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint32_t sum[4]{};
            for (std::uint32_t j = 0; j < s; ++j) {
                const std::uint8_t *p = rgba.data() + ((static_cast<std::size_t>(y) * s + j) * w + static_cast<std::size_t>(x) * s) * 4u;
                for (std::uint32_t i = 0; i < s; ++i, p += 4) {
                    for (int c = 0; c < 4; ++c) sum[c] += p[c];
                }
            }
            const std::uint8_t pixel[4] = {static_cast<std::uint8_t>(sum[0] / samples), static_cast<std::uint8_t>(sum[1] / samples),
                                           static_cast<std::uint8_t>(sum[2] / samples), static_cast<std::uint8_t>(sum[3] / samples)};
            pack_pixel(pixel, from.format, row + x * bpp);
        }
    }
}

void GlBackend::block_transfer(std::uint32_t src, std::uint32_t /*src_stride: the target's own*/, std::uint32_t sx, std::uint32_t sy,
                               std::uint32_t dst, std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy,
                               std::uint32_t width, std::uint32_t height, std::uint32_t bpp) {
    draw_batch();
    submit();
    have_state_ = false; // GL state is changed below
    const bool src_vram = (src & 0x0F000000u) == 0x04000000u, dst_vram = (dst & 0x0F000000u) == 0x04000000u;
    RenderTarget *from = src_vram ? find_target(src & 0x001FFFFFu, true) : nullptr;
    if (!dst_vram) {
        // Into RAM: the GE already copied the bytes, but out of a framebuffer it has drawn they are stale, since the
        // picture only lives in the render target. Read that part back (the quest-end screen keeps a copy of the last
        // hunting picture this way and showed black).
        if (from != nullptr && from->bytes_per_pixel() == bpp) copy_to_ram(*from, src, sx, sy, dst, dst_stride, dx, dy, width, height);
        return;
    }
    const std::uint32_t format = bpp == 4 ? 3u : 1u;
    if (from != nullptr && from->bytes_per_pixel() == bpp) {
        // Framebuffer to framebuffer (or to a texture area): copy on the GPU at full resolution.
        const std::uint32_t src_offset = ((src & 0x001FFFFFu) - from->address) / bpp;
        const std::uint32_t fx = src_offset % from->stride + sx, fy = src_offset / from->stride + sy;
        RenderTarget &to = target_for(dst & 0x001FFFF0u, dst_stride, format, dy + height);
        to.last_draw = frame_;
        touched_.insert(to.address);
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, from->fbo);
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, to.fbo);
        gl_.Disable(GL_SCISSOR_TEST);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        const GLint s = scale_;
        if (from == &to) {
            // Source and destination in one target: copy the source out first (overlapping blits are undefined).
            const GLsizei w = static_cast<GLsizei>(from->width) * s, h = static_cast<GLsizei>(from->height) * s;
            gl_.BindTexture(GL_TEXTURE_2D, copy_texture_);
            if (copy_width_ != static_cast<std::uint32_t>(w) || copy_height_ != static_cast<std::uint32_t>(h)) {
                gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                copy_width_ = static_cast<std::uint32_t>(w);
                copy_height_ = static_cast<std::uint32_t>(h);
            }
            gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, copy_fbo_);
            gl_.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copy_texture_, 0);
            gl_.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, copy_fbo_);
            gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, to.fbo);
        }
        gl_.BlitFramebuffer(static_cast<GLint>(fx) * s, static_cast<GLint>(fy) * s, static_cast<GLint>(fx + width) * s,
                            static_cast<GLint>(fy + height) * s, static_cast<GLint>(dx) * s, static_cast<GLint>(dy) * s,
                            static_cast<GLint>(dx + width) * s, static_cast<GLint>(dy + height) * s, GL_COLOR_BUFFER_BIT,
                            GL_NEAREST);
        return;
    }
    // CPU-made pixels copied into a framebuffer the GE draws to: bring them into the render target.
    if (RenderTarget *to = find_target(dst & 0x001FFFFFu, true)) {
        touched_.insert(to->address);
        const std::uint32_t offset = ((dst & 0x001FFFFFu) - to->address) / to->bytes_per_pixel();
        upload_rect(*to, offset % to->stride + dx, offset / to->stride + dy, width, height);
    }
}

void GlBackend::present(std::uint32_t address, std::uint32_t stride, std::uint32_t pixel_format) {
    draw_batch();
    submit();
    have_state_ = false;
    flush_pictures(); // pictures of the previous flip that never got their turn
    pace_mid_list();
    apply_live_scale();
    const std::uint32_t offset = address & 0x001FFFFFu;
    GLuint texture = 0;
    float uv_max[2] = {1, 1};
    RenderTarget *drawn = nullptr;
    const auto it = targets_.find(offset);
    // A target the GE drew since the last flip (or the one before) shows what the game rendered; otherwise the CPU
    // made this screen (movies, loading screens), so show guest memory.
    if (it != targets_.end() && it->second.last_draw + 1 >= frame_) {
        drawn = &it->second;
        if (!shown_target(offset)) { // the HUD is sized on the screens the game shows (two or three, in turn)
            shown_targets_[shown_next_] = offset;
            shown_next_ = (shown_next_ + 1) % shown_targets_.size();
        }
        // 3D-only frames (no 2D HUD draw after 3D) run SMAA here before interpolation slots, present, or VRAM readback.
        if (live_->smaa.load(std::memory_order_relaxed) && smaa_scene_frame_ == frame_ &&
            smaa_done_frame_ != frame_ && smaa_scene_address_ == drawn->address) {
            smaa_done_frame_ = frame_;
            apply_smaa(*drawn);
        }
        texture = it->second.color;
        uv_max[0] = 480.0f / static_cast<float>(it->second.width);
        uv_max[1] = 272.0f / static_cast<float>(it->second.height);
    } else {
        // The CPU made this screen, so it is whatever the game wrote: the framebuffer in VRAM (`0x04xxxxxx` memory,
        // the usual case), or an address of the game's own that it flips `sceDisplaySetFrameBuf` between, which is
        // where the movie player draws its pictures (the GE never touches those).
        const std::uint32_t bpp = pixel_format == 3 ? 4u : 2u;
        const std::uint32_t minimum_stride = (address & 0x0F000000u) == 0x04000000u || (address & 0x0F000000u) == 0x08000000u
                                                 ? 480u
                                                 : 512u;
        stride = std::max(stride, minimum_stride);
        const std::size_t needed = static_cast<std::size_t>(stride) * 271u * bpp + 480u * bpp;
        if (memory_.contains(address, needed)) {
            pixels_.resize(480u * 272u);
            const std::uint8_t *base = memory_.raw_pointer(address, needed);
            for (std::uint32_t y = 0; y < 272; ++y) {
                for (std::uint32_t x = 0; x < 480; ++x) {
                    pixels_[y * 480u + x] = framebuffer_pixel(base + (y * stride + x) * bpp, pixel_format);
                }
            }
            gl_.BindTexture(GL_TEXTURE_2D, display_texture_);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 480, 272, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels_.data());
            texture = display_texture_;
        }
    }

    // Widescreen: a picture with 3D in it is stretched to the window's shape; the rest keeps the PSP's.
    picture_aspect_ = drawn != nullptr && frame_has_3d_ ? 480.0f / 272.0f * frame_stretch_ : 480.0f / 272.0f;
    if (interpolate_) {
        if (drawn == nullptr) ++pacing_totals_[PacingEvent::NoRenderTarget];
        if (drawn == nullptr || !present_interpolated(*drawn, uv_max)) show(texture, uv_max[0], uv_max[1]);
        if (drawn == nullptr) previous_valid_ = false;
    } else {
        ++pacing_totals_[PacingEvent::Disabled];
        show(texture, uv_max[0], uv_max[1]);
    }
    // At 2x the only midpoint is due now. When both pictures fit the adaptive
    // budget, spend one slot before readback and before the next list can
    // overwrite a sampled target. Leave one slot for the native picture.
    // tick() still checks the clock and drops a midpoint that's already late.
    if (factor_ == 2 && pacing_.active && mid_list_most_ >= 2) {
        ++mid_list_;
        tick();
    }
    copy_shown_to_vram(drawn);
    finish_flip();
    // After the flip: the next one is the first recorded for the new rate.
    if (next_factor_ > 0 && next_factor_ != factor_) {
        set_factor(next_factor_);
        static const bool log = std::getenv("MHF_INTERP_LOG") != nullptr;
        if (log) std::fprintf(stderr, "[interp] the drawing thread sets the rate: %d fps\n", factor_ * 30);
    }
    apply_live_fps();
}

// Some games read the picture on screen with the CPU: Freedom Unite turns the last hunting picture into the background
// of the quest rewards that way. The GE draws into render targets at the internal resolution and never into guest
// VRAM, so the picture shown at each flip is also copied back into its framebuffer at the PSP's 480x272. It is read
// back through a pixel buffer once the GPU has finished with it (a fence says when), so drawing never waits for it. Each
// framebuffer is copied every fourth flip at most, which keeps the cost low on a slow GPU; a game reading the screen
// finds a picture from a few flips before (a tenth of a second or so), which is what was on display.
void GlBackend::copy_shown_to_vram(RenderTarget *shown) {
    constexpr std::uint32_t kWidth = 480, kHeight = 272;
    if (pending_readback_.active) {
        // Asking too makes the driver finish what it was sent: not before the GPU has had time for it.
        if (frame_ < pending_readback_.asked + 2) return;
        // Not read back yet (a slow GPU, or a software one): try again at the next flip rather than wait here.
        if (gl_.ClientWaitSync(pending_readback_.fence, 0, 0) == GL_TIMEOUT_EXPIRED) return;
        gl_.DeleteSync(pending_readback_.fence);
        const PendingReadback p = pending_readback_;
        pending_readback_.active = false;
        gl_.BindBuffer(GL_PIXEL_PACK_BUFFER, readback_pbo_);
        const std::size_t bytes = static_cast<std::size_t>(p.width) * p.height * 4u;
        const auto *mapped = static_cast<const std::uint8_t *>(
            gl_.MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes), GL_MAP_READ_BIT));
        if (mapped != nullptr) {
            pixels_.resize(480u * 272u);
            auto *const rgba = reinterpret_cast<std::uint8_t *>(pixels_.data());
            copy_mapped(rgba, mapped, bytes);
            gl_.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
            const std::uint32_t bpp = p.format == 3 ? 4u : 2u;
            for (std::uint32_t y = 0; y < p.height; ++y) {
                std::uint8_t *row = memory_.raw_pointer(0x04000000u + p.address + y * p.stride * bpp, p.width * bpp);
                if (row == nullptr) continue;
                const std::uint8_t *line = rgba + static_cast<std::size_t>(y) * p.width * 4u;
                if (p.format == 3) {
                    std::memcpy(row, line, p.width * 4u); // the same bytes as RGBA8
                    continue;
                }
                for (std::uint32_t x = 0; x < p.width; ++x) pack_pixel(line + x * 4u, p.format, row + x * bpp);
            }
        }
        gl_.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    // Each framebuffer is copied at most every fourth flip. Counting flips instead would copy only one framebuffer of a
    // double-buffered game (they take turns), and the game would read the other one black.
    if (shown == nullptr || (shown->copied != 0 && frame_ + 1 - shown->copied < 4)) return;
    shown->copied = frame_ + 1;
    if (readback_fbo_ == 0) {
        gl_.GenTextures(1, &readback_texture_);
        gl_.BindTexture(GL_TEXTURE_2D, readback_texture_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        gl_.GenFramebuffers(1, &readback_fbo_);
        gl_.BindFramebuffer(GL_FRAMEBUFFER, readback_fbo_);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, readback_texture_, 0);
        gl_.GenBuffers(1, &readback_pbo_);
        gl_.BindBuffer(GL_PIXEL_PACK_BUFFER, readback_pbo_);
        gl_.BufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(kWidth * kHeight * 4u), nullptr, GL_STREAM_READ);
        gl_.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    const std::uint32_t width = std::min(kWidth, shown->width), height = std::min(kHeight, shown->height);
    const GLint s = scale_;
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, shown->fbo);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, readback_fbo_);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.BlitFramebuffer(0, 0, static_cast<GLint>(width) * s, static_cast<GLint>(height) * s, 0, 0, static_cast<GLint>(width),
                        static_cast<GLint>(height), GL_COLOR_BUFFER_BIT, GL_LINEAR);
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, readback_fbo_);
    gl_.BindBuffer(GL_PIXEL_PACK_BUFFER, readback_pbo_);
    gl_.PixelStorei(GL_PACK_ALIGNMENT, 1);
    gl_.ReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    gl_.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    pending_readback_ = {true, gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), shown->address, shown->stride, shown->format, width,
                         height, frame_};
    have_state_ = false;
}

// Puts a picture on the window: letterboxed to the PSP's 480:272 (or stretched wider, widescreen), with the dialog
// overlay on top, which always keeps the PSP's shape.
void GlBackend::show(GLuint texture, float uv_max_x, float uv_max_y, bool interpolated) {
    const auto show_start = std::chrono::steady_clock::now();
    last_texture_ = texture;
    last_uv_[0] = uv_max_x;
    last_uv_[1] = uv_max_y;
    last_show_ = show_start;
    if (window_backend_ != nullptr) {
        hand_picture(texture, interpolated);
        return;
    }
#if defined(__ANDROID__)
    // Android takes the window's surface away while the app is in the background and gives it a new one when it comes
    // back. SDL makes the context current again only on the thread that handles events, and this is another one:
    // follow the surface here. Until then there is nowhere to draw, and what is drawn all the same (the menu, sixty
    // times a second) piles up in the driver and has to be worked through when the app comes back.
    if (in_background_) return;
    void *const surface =
        SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_ANDROID_SURFACE_POINTER, nullptr);
    if (surface == nullptr) return;
    if (came_back_.exchange(false) || surface != bound_surface_) {
        SDL_GL_MakeCurrent(window_, nullptr); // SDL skips making current what it thinks is current already
        SDL_GL_MakeCurrent(window_, context_);
        SDL_GL_SetSwapInterval(0); // the interval belongs to the surface
        bound_surface_ = surface;
    }
#endif
    int window_w = 0, window_h = 0;
    SDL_GetWindowSizeInPixels(window_, &window_w, &window_h);
    if (owner_ != nullptr && !dx_tried_ && window_w > 0 && window_h > 0) {
        dx_tried_ = true;
        dx_window_ = DxWindow::open(window_);
        if (dx_window_ != nullptr && dx_window_->begin(window_w, window_h) == 0) dx_window_.reset();
        have_state_ = false;
    }
    window_fbo_ = dx_window_ != nullptr && window_w > 0 && window_h > 0 ? dx_window_->begin(window_w, window_h) : 0u;
    gl_.BindFramebuffer(GL_FRAMEBUFFER, window_fbo_);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.Viewport(0, 0, window_w, window_h);
    gl_.ClearColor(0, 0, 0, 1);
    gl_.Clear(GL_COLOR_BUFFER_BIT);
    bool menu = false;
    if (overlay_ != nullptr) {
        std::lock_guard lock(overlay_->mutex);
        menu = overlay_->continuous;
    }
    if (menu && texture != 0 && window_w > 0 && window_h > 0) {
        // The menu is open: the whole window shows the game running behind it, blurred and darkened.
        if (!blur_ready_ || blur_source_ != texture || !redraw_only_) build_blur(texture, uv_max_x, uv_max_y);
        draw_blurred_background(window_w, window_h);
        have_state_ = false;
    } else if (texture != 0 && window_w > 0 && window_h > 0) {
        blur_ready_ = false;
        // At the picture's shape: the PSP's 480:272, or wider for a 3D picture with widescreen on (picture_aspect_).
        int w = window_w, h = static_cast<int>(std::lround(static_cast<float>(window_w) / picture_aspect_));
        if (h > window_h) {
            h = window_h;
            w = static_cast<int>(std::lround(static_cast<float>(window_h) * picture_aspect_));
        }
        gl_.Viewport((window_w - w) / 2, (window_h - h) / 2, w, h);
        gl_.Disable(GL_DEPTH_TEST);
        gl_.Disable(GL_BLEND);
        gl_.UseProgram(present_program_);
        gl_.Uniform1i(present_tex_, 0);
        gl_.Uniform2f(present_uv_max_, uv_max_x, uv_max_y);
        gl_.ActiveTexture(GL_TEXTURE0);
        gl_.BindTexture(GL_TEXTURE_2D, texture);
        set_texture_params(true, true, true);
        gl_.BindVertexArray(empty_vao_);
        gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    if (window_w > 0 && window_h > 0) {
        float overlay_aspect = 480.0f / 272.0f;
        if (overlay_ != nullptr) {
            std::lock_guard lock(overlay_->mutex);
            if (overlay_->aspect > 0.0f) overlay_aspect = overlay_->aspect;
        }
        int w = window_w, h = static_cast<int>(std::lround(static_cast<float>(window_w) / overlay_aspect));
        if (h > window_h) {
            h = window_h;
            w = static_cast<int>(std::lround(static_cast<float>(window_h) * overlay_aspect));
        }
        gl_.Viewport((window_w - w) / 2, (window_h - h) / 2, w, h);
        draw_overlay();
        if (!live_->fps_counter) fps_.reset();
        else if (!menu) draw_fps(window_w, window_h);
    }
    dump_window(window_w, window_h);
    gpu_clock_.mark("window");
    if (owner_ != nullptr) in_flight_.push_back(gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0));
    if (owner_ != nullptr) picture_drawn();
    const auto swap_start = std::chrono::steady_clock::now();
    const bool swapped = window_fbo_ != 0 ? dx_window_->present() : SDL_GL_SwapWindow(window_);
    if (window_fbo_ != 0) {
        if (!swapped) dx_window_.reset(); // the window takes what is left as it can
        window_fbo_ = 0;
        have_state_ = false;
    }
    const auto swap_end = std::chrono::steady_clock::now();
    if (swapped && !redraw_only_ && live_->fps_counter) fps_.shown(swap_end);
    const auto swap_us = std::chrono::duration<double, std::micro>(swap_end - swap_start).count();
    const auto show_us = std::chrono::duration<double, std::micro>(swap_end - show_start).count();
    if (!menu && !redraw_only_ && live_->frame_pacing.active()) {
        if (swapped) {
            pacing_totals_.swap_us += swap_us;
            pacing_totals_.show_us += show_us;
            live_->frame_pacing.presented(swap_end, interpolated, all_totals());
        } else {
            ++pacing_totals_[interpolated ? PacingEvent::InterpolatedSwapFailed : PacingEvent::NonInterpolatedSwapFailed];
        }
    }
    cost_.swap_us += swap_us;
    cost_.show_us += show_us;
    ++cost_.shows;
    ++shown_;
}

void GlBackend::finish_flip() {
    finish_hud_flip();
    ++frame_;
    last_flip_had_3d_ = frame_has_3d_;
    frame_has_3d_ = false;
    figure_draws_.clear();
    last_tags_ = std::move(tags_);
    tags_.clear();
    last_tag_pieces_ = std::move(tag_pieces_);
    last_window_rows_ = std::move(window_rows_);
    poll_glyph_sheets();
    window_rows_.clear();
    tag_pieces_.clear();
    panels_.clear();
    last_panel_layers_ = std::move(panel_layers_);
    panel_layers_.clear();
    update_stretch(); // the next flip's (the window or the setting may have changed)
    hud_log_flip_ = hud_log_ && frame_ % hud_log_every_ == 0;
    recycle(tape_);
    touched_.clear();
    cameras_.clear();
    camera_ = kNoCamera;
    draw_uses_.reset();
    trim_hd_text();
    for (auto i = retired_textures_.begin(); i != retired_textures_.end();) {
        if (i->first + 4 < frame_) {
            gl_.DeleteTextures(1, &i->second);
            i = retired_textures_.erase(i);
        } else {
            ++i;
        }
    }

    seen_v_ = nullptr;
    pack_upload_time_ = {};
    if (texture_use_) expect_images();
    trim_pack_memory();
    if (pack_log_ && loader_ && frame_ >= pack_logged_at_ + 300) {
        pack_logged_at_ = frame_;
        const auto c = loader_->counters();
        std::fprintf(stderr, "[textures] %llu images on the GPU (%zu now, %llu reused), %llu not in the pack; %llu images decoded (%.1f ms each), %llu failed; %zu MB on the GPU\n",
                     static_cast<unsigned long long>(pack_replaced_), pack_images_.size(), static_cast<unsigned long long>(pack_reused_),
                     static_cast<unsigned long long>(pack_missed_),
                     static_cast<unsigned long long>(c.decoded), c.decoded + c.failed != 0 ? c.decode_us / 1000.0 / double(c.decoded + c.failed) : 0.0,
                     static_cast<unsigned long long>(c.failed), pack_bytes_ >> 20);
    }

    // Forget textures not used for a while.
    if ((frame_ & 255u) == 0) {
        for (auto i = textures_.begin(); i != textures_.end();) {
            if (i->second.last_use + 600 < frame_) {
                if (i->second.shown.empty()) gl_.DeleteTextures(1, &i->second.texture); // a pack image's stays with it
                i = textures_.erase(i);
            } else {
                ++i;
            }
        }
        std::erase_if(palettes_, [&](const auto &p) {
            return std::none_of(p.second.begin(), p.second.end(), [&](std::uint64_t k) { return textures_.count(k) != 0; });
        });
    }
}

void GlBackend::ensure_slot(Slot &slot, GLsizei w, GLsizei h) {
    if (slot.fbo != 0 && slot.width == w && slot.height == h) return;
    if (slot.fbo != 0) {
        gl_.DeleteFramebuffers(1, &slot.fbo);
        gl_.DeleteTextures(1, &slot.texture);
    }
    gl_.GenTextures(1, &slot.texture);
    gl_.BindTexture(GL_TEXTURE_2D, slot.texture);
    gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    set_texture_params(true, true, true);
    gl_.GenFramebuffers(1, &slot.fbo);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, slot.fbo);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, slot.texture, 0);
    slot.width = w;
    slot.height = h;
    previous_valid_ = false; // the older picture, if it was this slot, is gone
}

namespace {

// How far (PSP pixels) a vertex may move between two flips and still be taken as the same point: beyond that it is
// a cut, an object appearing, or a different thing drawn in the same place.
constexpr float kMaxMove = 32.0f;

// Texture coordinates travel with a point of the mesh, so two vertices that are the same point have the same ones
// (up to a small tolerance); when they differ the pairing is wrong, or the texture is animated.
constexpr float kMaxUvChange = 0.01f;

bool clearing(const DrawSetup &s) { return (key_reg(s.key, kClearMode) & 1u) != 0; }

// Draw state compared register by register, except the draw buffer address.
bool same_state(const DrawKey &a, const DrawKey &b) {
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (i < kStateRegs.size() && kStateRegs[i] == kFramebufPtr) continue; // the draw buffer alternates every flip
        if (a[i] != b[i]) return false;
    }
    return true;
}

// The same on-screen thing in two flips: same draw state (texture, blending...; the game alternates two draw buffers,
// so which one it went to does not count), same texture object (a texture whose content changed is another one, see
// texture_for) and the same number of vertices.
bool same_batch(const TapeEntry &a, const TapeEntry &b) {
    return a.vertices.size() == b.vertices.size() && a.setup.through == b.setup.through &&
           same_state(a.setup.key, b.setup.key) && a.setup.texture == b.setup.texture && a.setup.uv_xform[0] == b.setup.uv_xform[0] &&
           a.setup.uv_xform[1] == b.setup.uv_xform[1] && a.setup.uv_xform[2] == b.setup.uv_xform[2] &&
           a.setup.uv_xform[3] == b.setup.uv_xform[3];
}

// Screen-space (2D) triangles move rigidly: a sprite slides, it does not stretch. Only such triangles, whose texture
// coordinates stayed the same too, are placed between their two positions.
constexpr float kMaxRigidSkew = 1.5f;

enum class Move { Still, Blend, Refuse };

Move classify_triangle(const GpuVertex *before, const GpuVertex *now) {
    float dx[3], dy[3];
    bool still = true;
    for (int k = 0; k < 3; ++k) {
        dx[k] = now[k].x - before[k].x;
        dy[k] = now[k].y - before[k].y;
        if (std::fabs(now[k].u - before[k].u) > kMaxUvChange || std::fabs(now[k].v - before[k].v) > kMaxUvChange) {
            return Move::Refuse;
        }
        if (std::fabs(dx[k]) > kMaxMove || std::fabs(dy[k]) > kMaxMove) return Move::Refuse;
        still = still && std::fabs(dx[k]) < 0.01f && std::fabs(dy[k]) < 0.01f;
    }
    if (still) return Move::Still;
    for (int k = 1; k < 3; ++k) {
        if (std::fabs(dx[k] - dx[0]) > kMaxRigidSkew || std::fabs(dy[k] - dy[0]) > kMaxRigidSkew) return Move::Refuse;
    }
    return Move::Blend;
}

// `out` holds this flip's vertices; moves each triangle back toward `before` by (1 - t) when it slid rigidly.
void blend_vertices(const std::vector<GpuVertex> &before, std::span<GpuVertex> out, float t) {
    for (std::size_t i = 0; i + 2 < out.size(); i += 3) {
        if (classify_triangle(&before[i], &out[i]) != Move::Blend) continue;
        for (std::size_t k = 0; k < 3; ++k) {
            out[i + k].x = before[i + k].x + (out[i + k].x - before[i + k].x) * t;
            out[i + k].y = before[i + k].y + (out[i + k].y - before[i + k].y) * t;
        }
    }
}

// Pairs the 2D batches of this flip with the previous flip's (looking ahead a few batches) and measures how much of the
// textured 2D content changed in a way an in-between picture cannot show: sprites that appeared, vanished or jumped.
// The previous picture is the base of every in-between picture, so such sprites would show twice for a moment (item
// icons of a list, text). Returns that count in sprites; `partner` gets, per batch of `now`, its pair or -1.
std::size_t analyze_2d(const std::vector<TapeEntry> &now, const std::vector<TapeEntry> &before, std::vector<int> &partner) {
    partner.assign(now.size(), -1);
    std::vector<bool> used(before.size(), false);
    std::size_t next = 0, changed = 0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        const TapeEntry &e = now[i];
        if (!e.setup.through) continue;
        for (std::size_t look = 0; look < 4 && next + look < before.size(); ++look) {
            if (same_batch(e, before[next + look])) {
                partner[i] = static_cast<int>(next + look);
                used[next + look] = true;
                next += look + 1;
                break;
            }
        }
    }
    for (std::size_t i = 0; i < now.size(); ++i) {
        const TapeEntry &e = now[i];
        if (!e.setup.through || clearing(e.setup) || e.setup.texture == 0) continue;
        if (partner[i] < 0) {
            changed += e.vertices.size() / 6;
            continue;
        }
        const TapeEntry &b = before[static_cast<std::size_t>(partner[i])];
        std::size_t refused = 0;
        for (std::size_t v = 0; v + 2 < e.vertices.size(); v += 3) {
            refused += classify_triangle(&b.vertices[v], &e.vertices[v]) == Move::Refuse ? 1u : 0u;
        }
        changed += (refused + 1) / 2;
    }
    for (std::size_t j = 0; j < before.size(); ++j) {
        const TapeEntry &b = before[j];
        if (!used[j] && b.setup.through && !clearing(b.setup) && b.setup.texture != 0) changed += b.vertices.size() / 6;
    }
    return changed;
}

// More changed sprites than this, in a flip that does not clear the screen, and the flip is shown as the game drew it
// (menus, item lists, dialogs over the previous picture). A flip that clears the colors first (every 3D scene, with
// its HUD) draws everything again over nothing, so the previous picture cannot show through and nothing is skipped.
constexpr std::size_t kMaxChangedSprites = 6;

bool clears_screen(const std::vector<TapeEntry> &batches) {
    for (const TapeEntry &e : batches) {
        const std::uint32_t mode = key_reg(e.setup.key, kClearMode);
        if ((mode & 1u) != 0 && (mode & 0x100u) != 0) return true; // clear mode with the color buffer
    }
    return false;
}

bool nearly_equal(float a, float b) { return std::fabs(a - b) <= 1e-3f * std::max(1.0f, std::fabs(a)); }

// The camera of the previous flip that `now` continues: same projection and viewport, and the nearest view matrix,
// which may only have turned a little (a cut is not interpolated).
const Camera *continued_camera(const Camera &now, const std::vector<Camera> &before) {
    const Camera *best = nullptr;
    float best_distance = 0;
    for (const Camera &c : before) {
        bool same_lens = true;
        for (std::size_t i = 0; i < c.proj.size() && same_lens; ++i) same_lens = nearly_equal(now.proj[i], c.proj[i]);
        for (std::size_t i = 0; i < c.viewport.size() && same_lens; ++i) same_lens = nearly_equal(now.viewport[i], c.viewport[i]);
        if (!same_lens) continue;
        float turn = 0, distance = 0;
        for (std::size_t i = 0; i < 12; ++i) {
            const float d = std::fabs(now.view[i] - c.view[i]);
            if (i < 9) turn += d;
            distance += d;
        }
        if (turn > 0.75f) continue;
        if (best == nullptr || distance < best_distance) {
            best = &c;
            best_distance = distance;
        }
    }
    return best;
}

Camera between(const Camera &a, const Camera &b, float t) {
    Camera c = b;
    for (std::size_t i = 0; i < c.view.size(); ++i) c.view[i] = a.view[i] + (b.view[i] - a.view[i]) * t;
    for (std::size_t i = 0; i < c.proj.size(); ++i) c.proj[i] = a.proj[i] + (b.proj[i] - a.proj[i]) * t;
    return c;
}

// World point to screen (x, y in PSP pixels, z 0..65535, 1/w), like the GE; false behind the near plane.
bool project(const Camera &c, const float p[3], float out[4]) {
    float view[3];
    for (std::size_t i = 0; i < 3; ++i) {
        view[i] = p[0] * c.view[i] + p[1] * c.view[3 + i] + p[2] * c.view[6 + i] + c.view[9 + i];
    }
    float clip[4];
    for (std::size_t i = 0; i < 4; ++i) {
        clip[i] = view[0] * c.proj[i] + view[1] * c.proj[4 + i] + view[2] * c.proj[8 + i] + c.proj[12 + i];
    }
    if (!(clip[3] > 0.0f) || !(clip[2] > -clip[3])) return false;
    const float inv_w = 1.0f / clip[3];
    out[0] = clip[0] * inv_w * c.viewport[0] + c.viewport[3] - c.viewport[6];
    out[1] = clip[1] * inv_w * c.viewport[1] + c.viewport[4] - c.viewport[7];
    out[2] = clip[2] * inv_w * c.viewport[2] + c.viewport[5];
    out[3] = inv_w;
    return std::isfinite(out[0]) && std::isfinite(out[1]);
}

// Places a point for an in-between picture: seen through the camera between the two flips and, when the same point
// was drawn in the previous flip (`was`), moved back toward where it was then (things that move on their own).
bool place(const float world[3], const float *was, const Camera &camera, float t, float out[4]) {
    if (!project(camera, world, out)) return false;
    if (was == nullptr) return true;
    const float moved[3] = {was[0] + (world[0] - was[0]) * t, was[1] + (world[1] - was[1]) * t,
                            was[2] + (world[2] - was[2]) * t};
    // A point that seems to have jumped far is another thing drawn from the same data: keep it where it is now.
    float s[4];
    if (project(camera, moved, s) && std::fabs(s[0] - out[0]) <= kMaxMove && std::fabs(s[1] - out[1]) <= kMaxMove) {
        std::copy(s, s + 4, out);
    }
    return true;
}

} // namespace

// Moves a recorded 3D batch to phase `t` between the previous flip and this one, with `cameras` the cameras at that
// phase. Each triangle is placed again as a whole, or left where it was drawn when one of its points cannot be (no
// camera, behind the camera).
void GlBackend::place_again(const TapeEntry &entry, const std::vector<Camera> &cameras, std::span<GpuVertex> vertices,
                            float t) const {
    if (entry.origins.size() != vertices.size()) return;
    for (std::size_t i = 0; i + 2 < vertices.size(); i += 3) {
        GpuVertex placed[3];
        bool ok = true;
        for (std::size_t k = 0; k < 3 && ok; ++k) {
            const Origin &o = entry.origins[i + k];
            placed[k] = vertices[i + k];
            if (o.camera >= cameras.size()) { // also kNoCamera
                ok = false;
                break;
            }
            const Camera &camera = cameras[o.camera];
            float sx[4];
            ok = place(o.x_world, o.x_moved ? o.x_before : nullptr, camera, t, sx);
            if (!ok) break;
            placed[k].x = sx[0];
            if (o.sprite) {
                float sy[4];
                ok = place(o.y_world, o.y_moved ? o.y_before : nullptr, camera, t, sy);
                placed[k].y = sy[1];
            } else {
                placed[k].y = sx[1];
                placed[k].z = sx[2];
                placed[k].inv_w = sx[3];
            }
        }
        if (ok) std::copy(placed, placed + 3, vertices.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

// Interpolation v2: the batch's triangles before clipping, each moved by its draw's transform at this moment
// (v2_transforms_), clipped against the near plane, dropped when a point leaves the GE's 4096x4096 space, and placed on
// the screen through its draw's viewport, as Ge::draw_triangle does for the flip itself.
// Interpolation v2, once a flip: per draw what its transform needs whatever the moment, and the shown picture's 3D
// batches cut into shares of about the same number of triangles.
void GlBackend::prepare_v2(const std::vector<TapeEntry> &now, const std::vector<TapeEntry> &before) {
    v2_prepared_ = true;
    const std::vector<interpolation::DrawSummary> &newer = summaries_before_;
    // Each draw's triangles in both flips, in drawing order (a draw's triangles follow one another across batches).
    // Only the skinned draws' triangles are read (same_points, place_v2); the rest stay empty.
    const auto triangles_of = [](const std::vector<TapeEntry> &batches) {
        std::size_t count = 0;
        for (const TapeEntry &e : batches) count += e.setup.through ? 0u : e.raw.size();
        return count;
    };
    v2_old_tris_.assign(triangles_of(before), nullptr);
    v2_old_first_.assign(v2_older_.size(), 0);
    v2_old_count_.assign(v2_older_.size(), 0);
    std::size_t ordinal = 0;
    for (const TapeEntry &e : before) {
        if (e.setup.through) continue;
        const RawTriangle *tri = e.raw.data();
        for (const RawRun &run : e.runs) {
            if (run.draw < v2_older_.size()) {
                if (v2_old_count_[run.draw] == 0) v2_old_first_[run.draw] = ordinal;
                v2_old_count_[run.draw] += run.count;
                if (v2_older_[run.draw].skinned) {
                    for (std::uint32_t k = 0; k < run.count; ++k) v2_old_tris_[ordinal + k] = tri + k;
                }
                ordinal += run.count;
            }
            tri += run.count;
        }
    }
    v2_new_first_.assign(newer.size(), 0);
    v2_new_count_.assign(newer.size(), 0);
    v2_batch_ordinal_.assign(now.size(), 0);
    v2_new_tris_.assign(triangles_of(now), nullptr);
    ordinal = 0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        v2_batch_ordinal_[i] = ordinal;
        if (now[i].setup.through) continue;
        const RawTriangle *tri = now[i].raw.data();
        for (const RawRun &run : now[i].runs) {
            if (run.draw < newer.size()) {
                if (v2_new_count_[run.draw] == 0) v2_new_first_[run.draw] = ordinal;
                v2_new_count_[run.draw] += run.count;
                if (newer[run.draw].skinned) {
                    for (std::uint32_t k = 0; k < run.count; ++k) v2_new_tris_[ordinal + k] = tri + k;
                }
            }
            ordinal += run.count;
            tri += run.count;
        }
    }
    v2_draws_.resize(newer.size()); // only the needed draws are read, and each is written whole below
    std::vector<std::uint8_t> needed(newer.size(), 0);
    v2_chunks_.clear();
    v2_first_chunk_.assign(now.size(), 0);
    constexpr std::size_t kChunk = 768;
    for (std::size_t i = 0; i < now.size(); ++i) {
        const TapeEntry &e = now[i];
        v2_first_chunk_[i] = v2_chunks_.size();
        if (e.setup.through || !e.raw_complete) continue;
        for (const RawRun &run : e.runs) {
            if (run.draw < needed.size()) needed[run.draw] = 1;
        }
        for (std::size_t from = 0; from < e.raw.size(); from += kChunk) v2_chunks_.push_back({i, from, std::min(e.raw.size(), from + kChunk)});
    }
    v2_chunk_out_.resize(v2_chunks_.size());
    v2_needed_.clear();
    for (std::size_t n = 0; n < newer.size(); ++n) {
        if (needed[n] != 0) v2_needed_.push_back(static_cast<std::uint32_t>(n));
    }
    // Which draws moved as many others did (the scenery, which moved only with the camera): those, and only those,
    // follow their own motion's arc (V2Draw::rigid). A monster or a hunter moved its own way and keeps its own motion
    // blended under the camera's, so it does not swing off its path while the camera turns.
    // Meshes drawn more than once in a flip (instances): only their skinned draws can be paired with another model.
    const std::vector<interpolation::DrawSummary> *flips[2] = {&newer, &v2_older_};
    for (std::size_t f = 0; f < 2; ++f) {
        v2_key_draws_[f].reset(flips[f]->size());
        for (const interpolation::DrawSummary &d : *flips[f]) {
            if (d.eligible && d.skinned) ++v2_key_draws_[f][d.key_hash];
        }
    }
    v2_motion_key_.assign(newer.size(), 0);
    v2_object_.assign(newer.size(), 0);
    crew_.run(v2_needed_.size(), 64, [&](std::size_t first, std::size_t last) {
        for (std::size_t k = first; k < last; ++k) {
            const std::uint32_t n = v2_needed_[k];
            const std::int32_t o = n < v2_older_of_.size() ? v2_older_of_[n] : -1;
            if (o < 0 || static_cast<std::size_t>(o) >= v2_older_.size()) continue;
            const interpolation::DrawSummary &from = v2_older_[static_cast<std::size_t>(o)], &to = summaries_before_[n];
            const interpolation::Matrix before = interpolation::multiply(from.view, from.world);
            const interpolation::Matrix after = interpolation::multiply(to.view, to.world);
            interpolation::Matrix before_inverse{};
            if (!interpolation::affine_inverse(before, before_inverse)) continue;
            const interpolation::Matrix m = interpolation::multiply(after, before_inverse);
            // The motion as where it takes two points ahead of the eye, to the nearest unit (as the camera vote's
            // tolerance): the same motion found from different objects' matrices gives the same key.
            std::uint64_t key = 1469598103934665603ull;
            for (const std::array<float, 3> &p : {std::array<float, 3>{0, 0, -150}, std::array<float, 3>{0, 150, -800}}) {
                for (std::size_t r = 0; r < 3u; ++r) {
                    const float v = m[r] * p[0] + m[4u + r] * p[1] + m[8u + r] * p[2] + m[12u + r];
                    key = (key ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(v)))) * 1099511628211ull;
                }
            }
            v2_motion_key_[n] = key;
            // An object is one pair of eye matrices, however many draws share it (as in the camera vote).
            std::uint64_t object = 1469598103934665603ull;
            for (const interpolation::Matrix *e : {&before, &after}) {
                for (const float f : *e) object = (object ^ std::bit_cast<std::uint32_t>(f)) * 1099511628211ull;
            }
            v2_object_[n] = object;
        }
    });
    v2_objects_.reset(v2_needed_.size());
    v2_motion_count_.reset(v2_needed_.size());
    for (const std::uint32_t n : v2_needed_) {
        if (v2_object_[n] != 0 && v2_objects_[v2_object_[n]]++ == 0) ++v2_motion_count_[v2_motion_key_[n]];
    }
    crew_.run(v2_needed_.size(), 64, [&](std::size_t first, std::size_t last) {
        for (std::size_t k = first; k < last; ++k) prepare_v2_draw(v2_needed_[k]);
    });
}

// Whether a skinned draw of a mesh drawn more than once and its partner are the same model, point for point: no point
// moves more than half the piece's size in one flip. Freedom draws a herd or a crowd from one mesh; a piece paired with the same piece of
// another animal or villager would blend each point from one to the other (long thin triangles across the picture).
// Such a draw is then not blended point by point: it moves as a whole.
bool GlBackend::same_points(const V2Draw &d, std::size_t count) const {
    if (d.old_first + count > v2_old_tris_.size() || d.new_first + count > v2_new_tris_.size()) return false;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    float moved = 0.0f; // the largest move, squared
    for (std::size_t k = 0; k < count; ++k) {
        if (v2_new_tris_[d.new_first + k] == nullptr || v2_old_tris_[d.old_first + k] == nullptr) return false;
        const RawTriangle &now = *v2_new_tris_[d.new_first + k], &then = *v2_old_tris_[d.old_first + k];
        for (int i = 0; i < 3; ++i) {
            const float *a = now.v[i].world, *b = then.v[i].world;
            float dist = 0.0f;
            for (int row = 0; row < 3; ++row) {
                const float now_at = d.back[row] * a[0] + d.back[4 + row] * a[1] + d.back[8 + row] * a[2] + d.back[12 + row];
                const float then_at = d.back_old[row] * b[0] + d.back_old[4 + row] * b[1] + d.back_old[8 + row] * b[2] + d.back_old[12 + row];
                lo[row] = std::min(lo[row], now_at);
                hi[row] = std::max(hi[row], now_at);
                dist += (now_at - then_at) * (now_at - then_at);
            }
            moved = std::max(moved, dist);
        }
    }
    float size = 0.0f; // the model's size, squared (the diagonal of its box)
    for (int row = 0; row < 3; ++row) size += (hi[row] - lo[row]) * (hi[row] - lo[row]);
    return moved <= std::max(0.25f * size, 1.0f);
}

// An animated model whose own transform turned more than a quarter turn in one flip. Freedom Unite turns a hunter who
// stops and runs back by 180 degrees in one frame, and plays an animation that starts facing the other way: on the
// screen the hunter hardly moves. Blended in the model, every point went through the middle of the body and the hunter
// was a thin strip in the in-between pictures (issue #245). The points are then blended where they are in the world, as
// the older camera saw them, and follow the camera. A model that did turn that far on the screen is not blended: there
// is no path to follow between the two poses, so it is shown in its new one.
void GlBackend::turn_about(V2Draw &out, const interpolation::DrawSummary &now, const interpolation::DrawSummary &then,
                           std::size_t count) const {
    constexpr float kQuarterTurn = 90.0f;
    if (interpolation::rotation_angle_degrees(out.older_eye, out.own) <= kQuarterTurn) return;
    const interpolation::Matrix back = v2_camera_.valid ? interpolation::multiply(v2_camera_.inverse, now.view) : now.view;
    if (out.deform) {
        // How far a point is from where it was, squared, with each flip's points taken to one space.
        const auto gap = [](const interpolation::Matrix &a, const float *p, const interpolation::Matrix &b, const float *q) {
            float sum = 0.0f;
            for (std::size_t row = 0; row < 3; ++row) {
                const float d = (a[row] * p[0] + a[4 + row] * p[1] + a[8 + row] * p[2] + a[12 + row]) -
                                (b[row] * q[0] + b[4 + row] * q[1] + b[8 + row] * q[2] + b[12 + row]);
                sum += d * d;
            }
            return sum;
        };
        float in_model = 0.0f, in_world = 0.0f;
        for (std::size_t k = 0; k < count; ++k) {
            const RawTriangle *a = v2_new_tris_[out.new_first + k], *b = v2_old_tris_[out.old_first + k];
            if (a == nullptr || b == nullptr) continue;
            for (int i = 0; i < 3; ++i) {
                in_model += gap(out.back, a->v[i].world, out.back_old, b->v[i].world);
                in_world += gap(back, a->v[i].world, then.view, b->v[i].world);
            }
        }
        out.deform = in_world < in_model;
    }
    interpolation::Matrix same{};
    same[0] = same[5] = same[10] = same[15] = 1.0f;
    out.older_eye = out.own = same; // both in the older camera's eye space: only the camera and the points move
    out.rigid = false;
    out.back = back;
    out.back_old = then.view;
}

void GlBackend::prepare_v2_draw(std::uint32_t n) {
    {
        const interpolation::DrawSummary &d = summaries_before_[n];
        V2Draw &out = v2_draws_[n];
        out = V2Draw{};
        out.fixed = interpolation::multiply(d.projection, d.view); // as drawn
        const interpolation::Matrix eye = interpolation::multiply(d.view, d.world);
        interpolation::Matrix eye_inverse{};
        if (!interpolation::affine_inverse(eye, eye_inverse)) return;
        // A point in the world (after the world matrix) is in eye space through the view; there, eye_inverse takes it
        // back to the model.
        out.back = interpolation::multiply(eye_inverse, d.view);
        out.projection_new = d.projection;
        const std::int32_t o = n < v2_older_of_.size() ? v2_older_of_[n] : -1;
        if (o >= 0 && static_cast<std::size_t>(o) < v2_older_.size()) {
            const interpolation::DrawSummary &from = v2_older_[static_cast<std::size_t>(o)];
            out.older_eye = interpolation::multiply(from.view, from.world);
            out.projection_old = from.projection;
            const std::size_t oi = static_cast<std::size_t>(o);
            interpolation::Matrix older_inverse{};
            if (d.skinned && v2_new_count_[n] > 0 && v2_new_count_[n] == v2_old_count_[oi] &&
                interpolation::affine_inverse(out.older_eye, older_inverse)) {
                out.deform = true;
                out.old_first = v2_old_first_[oi];
                out.new_first = v2_new_first_[n];
                out.back_old = interpolation::multiply(older_inverse, from.view);
                // A mesh drawn once in both flips has its partner for certain (the hunter's pieces); instances of one
                // mesh (a herd) are checked point for point.
                if (v2_key_draws_[0].count(d.key_hash) > 1u || v2_key_draws_[1].count(d.key_hash) > 1u)
                    out.deform = same_points(out, v2_new_count_[n]);
            }
            if (out.older_eye == eye) {
                // Fixed in eye space (interpolation::blend_eye keeps it): at most the projection changes.
                if (from.projection == d.projection && !out.deform) return;
                out.kind = V2Draw::kStill;
                out.own = eye;
                return;
            }
            out.kind = V2Draw::kBlend;
            // Its own arc only for scenery: a motion several objects share (v2_motion_count_).
            constexpr std::uint32_t kScenery = 6;
            out.rigid = v2_motion_count_.count(v2_motion_key_[n]) >= kScenery &&
                        interpolation::rigid_between(out.older_eye, eye, out.motion);
            // The newer transform as the older camera would have seen it (interpolation::blend_eye).
            out.own = v2_camera_.valid ? interpolation::multiply(v2_camera_.inverse, eye) : eye;
            if (d.skinned) turn_about(out, d, from, v2_new_count_[n]);
        } else if (v2_camera_.valid && d.eligible) {
            // No partner (drawn only in this flip): it moves with the camera only.
            out.kind = V2Draw::kFollow;
            out.own = interpolation::multiply(v2_camera_.inverse, eye);
        }
    }
}

void GlBackend::place_v2(std::size_t batch, const TapeEntry &entry, std::size_t from, std::size_t to,
                         std::vector<GpuVertex> &out) const {
    struct Clip {
        float x, y, z, w;
        const RawVertex *r;
        float u, v, fog, color[4], spec[3];
    };
    const auto lerp = [](const Clip &p, const Clip &q, float s) {
        Clip c = p;
        const auto l = [s](float a, float b) { return a + (b - a) * s; };
        c.x = l(p.x, q.x); c.y = l(p.y, q.y); c.z = l(p.z, q.z); c.w = l(p.w, q.w);
        c.u = l(p.u, q.u); c.v = l(p.v, q.v); c.fog = l(p.fog, q.fog);
        for (int k = 0; k < 4; ++k) c.color[k] = l(p.color[k], q.color[k]);
        for (int k = 0; k < 3; ++k) c.spec[k] = l(p.spec[k], q.spec[k]);
        return c;
    };
    out.reserve((to - from) * 3);
    for (std::size_t k = from; k < to; ++k) {
        const RawTriangle &tri = entry.raw[k];
        if (tri.draw >= v2_transforms_.size() || tri.draw >= viewports_now_.size()) continue;
        const interpolation::Matrix &m = v2_transforms_[tri.draw];
        const std::array<float, 8> &vp = viewports_now_[tri.draw];
        float cx[3], cy[3], cz[3], cw[3];
        bool all_in = true;
        const V2Draw &draw = v2_draws_[tri.draw];
        const RawTriangle *was = nullptr;
        if (draw.deform) {
            const std::size_t index = v2_batch_ordinal_[batch] + k - draw.new_first;
            if (draw.old_first + index < v2_old_tris_.size()) was = v2_old_tris_[draw.old_first + index];
        }
        for (int i = 0; i < 3; ++i) {
            const RawVertex &r = tri.v[i];
            float x = r.world[0], y = r.world[1], z = r.world[2];
            if (was != nullptr) {
                // Both points in the model, blended, then on through this moment's eye and projection.
                const interpolation::Matrix &bn = draw.back, &bo = draw.back_old;
                const float *w = was->v[i].world;
                float model[3];
                for (int row = 0; row < 3; ++row) {
                    const float now_at = bn[row] * x + bn[4 + row] * y + bn[8 + row] * z + bn[12 + row];
                    const float then_at = bo[row] * w[0] + bo[4 + row] * w[1] + bo[8 + row] * w[2] + bo[12 + row];
                    model[row] = then_at + (now_at - then_at) * v2_t_;
                }
                const interpolation::Matrix &vt = v2_view_t_[tri.draw];
                cx[i] = vt[0] * model[0] + vt[4] * model[1] + vt[8] * model[2] + vt[12];
                cy[i] = vt[1] * model[0] + vt[5] * model[1] + vt[9] * model[2] + vt[13];
                cz[i] = vt[2] * model[0] + vt[6] * model[1] + vt[10] * model[2] + vt[14];
                cw[i] = vt[3] * model[0] + vt[7] * model[1] + vt[11] * model[2] + vt[15];
                all_in = all_in && cz[i] > -cw[i] && cw[i] > 0.0f;
                continue;
            }
            cx[i] = m[0] * x + m[4] * y + m[8] * z + m[12];
            cy[i] = m[1] * x + m[5] * y + m[9] * z + m[13];
            cz[i] = m[2] * x + m[6] * y + m[10] * z + m[14];
            cw[i] = m[3] * x + m[7] * y + m[11] * z + m[15];
            all_in = all_in && cz[i] > -cw[i] && cw[i] > 0.0f;
        }
        if (all_in) {
            // The common case: in front of the near plane; straight to the screen, or dropped past the guard band.
            GpuVertex g[3];
            bool outside = false;
            for (int i = 0; i < 3 && !outside; ++i) {
                const RawVertex &r = tri.v[i];
                const float inv_w = 1.0f / cw[i];
                const float sx = cx[i] * inv_w * vp[0] + vp[3], sy = cy[i] * inv_w * vp[1] + vp[4];
                outside = !(sx >= 0.0f && sx < 4096.0f && sy >= 0.0f && sy < 4096.0f);
                g[i].x = sx - vp[6];
                g[i].y = sy - vp[7];
                g[i].z = cz[i] * inv_w * vp[2] + vp[5];
                g[i].inv_w = inv_w;
                g[i].u = r.u;
                g[i].v = r.v;
                std::memcpy(g[i].color, r.color, 4);
                std::memcpy(g[i].spec, r.spec, 4);
                g[i].fog = r.fog;
            }
            if (!outside) out.insert(out.end(), g, g + 3);
            continue;
        }
        Clip in[3];
        for (int i = 0; i < 3; ++i) {
            const RawVertex &r = tri.v[i];
            Clip &c = in[i];
            c.x = cx[i];
            c.y = cy[i];
            c.z = cz[i];
            c.w = cw[i];
            c.r = &r;
            c.u = r.u;
            c.v = r.v;
            c.fog = r.fog;
            for (int k = 0; k < 4; ++k) c.color[k] = r.color[k];
            for (int k = 0; k < 3; ++k) c.spec[k] = r.spec[k];
        }
        const auto to_screen = [&](const Clip &c, GpuVertex &g) {
            const float inv_w = c.w != 0.0f ? 1.0f / c.w : 1.0f;
            g.x = c.x * inv_w * vp[0] + vp[3] - vp[6];
            g.y = c.y * inv_w * vp[1] + vp[4] - vp[7];
            g.z = c.z * inv_w * vp[2] + vp[5];
            g.inv_w = inv_w > 0.0f ? inv_w : 1.0f;
            g.u = c.u;
            g.v = c.v;
            for (int k = 0; k < 4; ++k) g.color[k] = to_byte(c.color[k]);
            for (int k = 0; k < 3; ++k) g.spec[k] = to_byte(c.spec[k]);
            g.spec[3] = 0;
            g.fog = c.fog;
        };
        // The guard band, for the points in front of the near plane.
        bool any_clipped = false, outside = false;
        for (const Clip &c : in) {
            if (!(c.z > -c.w && c.w > 0.0f)) {
                any_clipped = true;
                continue;
            }
            const float inv_w = 1.0f / c.w;
            const float sx = c.x * inv_w * vp[0] + vp[3], sy = c.y * inv_w * vp[1] + vp[4];
            if (!(sx >= 0.0f && sx < 4096.0f && sy >= 0.0f && sy < 4096.0f)) {
                outside = true;
                break;
            }
        }
        if (outside) continue;
        if (!any_clipped) {
            for (const Clip &c : in) {
                GpuVertex g{};
                to_screen(c, g);
                out.push_back(g);
            }
            continue;
        }
        Clip poly[4];
        int n = 0;
        for (int i = 0; i < 3; ++i) {
            const Clip &p = in[i], &q = in[(i + 1) % 3];
            const float dp = p.z + p.w, dq = q.z + q.w;
            const bool pin = dp > 0.0f && p.w > 0.0f, qin = dq > 0.0f && q.w > 0.0f;
            if (pin) poly[n++] = p;
            if (pin != qin && dp != dq) {
                const Clip c = lerp(p, q, dp / (dp - dq));
                if (c.w <= 0.0f) continue;
                poly[n++] = c;
            }
        }
        if (n < 3) continue;
        GpuVertex s[4]{};
        for (int i = 0; i < n; ++i) to_screen(poly[i], s[i]);
        out.push_back(s[0]);
        out.push_back(s[1]);
        out.push_back(s[2]);
        if (n == 4) {
            out.push_back(s[0]);
            out.push_back(s[2]);
            out.push_back(s[3]);
        }
    }
}

// Works out one of the shown flip's in-between pictures, for the moment `t`: where every vertex is then. Only reads what the flip
// left (flip_, the summaries of both flips) and writes v2_* and `out`, so it runs next to the drawing (placing_main).
void GlBackend::place_between(const std::vector<TapeEntry> &now, const std::vector<TapeEntry> &before_batches, float t, Placed &out) {
    const auto started = std::chrono::steady_clock::now();
    out.camera_at = out.scene_motion = out.scene_whole = interpolation::Matrix{};
    out.scene_moved = false;
    std::vector<Camera> cameras(flip_.cameras.size());
    for (std::size_t i = 0; i < cameras.size(); ++i) cameras[i] = between(flip_.cameras_before[i], flip_.cameras[i], t);
    // All the vertices of the picture first (one upload), then the batches draw from ranges of them.
    // Interpolation v2: the 3D batches are made again from their triangles before clipping, moved with their draw's
    // transforms blended to this moment, then clipped and placed as the GE does (place_v2).
    const bool v2 = v2_enabled_ && v2_ready_ && !summaries_before_.empty();
    if (v2) {
        if (!v2_prepared_) prepare_v2(now, before_batches);
        v2_t_ = t;
        // The camera's motion this far, once; then each draw's transform, then the triangles, in even shares.
        const interpolation::Matrix camera_t = interpolation::rigid_at(v2_camera_, t);
        out.camera_at = camera_t;
        v2_transforms_.resize(v2_draws_.size());
        v2_view_t_.resize(v2_draws_.size());
        const auto transforms = [&](std::size_t from, std::size_t to) {
            for (std::size_t k = from; k < to; ++k) {
                const std::uint32_t n = v2_needed_[k];
                const V2Draw &d = v2_draws_[n];
                if (d.kind == V2Draw::kFixed) {
                    v2_transforms_[n] = d.fixed;
                    continue;
                }
                interpolation::Matrix eye_t;
                switch (d.kind) {
                case V2Draw::kStill: eye_t = d.own; break;
                case V2Draw::kFollow: eye_t = interpolation::multiply(camera_t, d.own); break;
                default:
                    if (d.rigid) {
                        eye_t = interpolation::follow_rigid(d.older_eye, d.motion, t);
                        break;
                    }
                    eye_t = interpolation::blend_affine(d.older_eye, d.own, t);
                    if (v2_camera_.valid) eye_t = interpolation::multiply(camera_t, eye_t);
                    break;
                }
                const interpolation::Matrix projection_t =
                    d.kind == V2Draw::kFollow ? d.projection_new : interpolation::blend_linear(d.projection_old, d.projection_new, t);
                const interpolation::Matrix view_t = interpolation::multiply(projection_t, eye_t);
                if (d.deform) v2_view_t_[n] = view_t;
                v2_transforms_[n] = interpolation::multiply(view_t, d.back);
            }
        };
        const auto chunks = [&](std::size_t from, std::size_t to) {
            for (std::size_t k = from; k < to && !placing_cancelled_.load(std::memory_order_relaxed); ++k) {
                const V2Chunk &c = v2_chunks_[k];
                v2_chunk_out_[k].clear();
                place_v2(c.batch, now[c.batch], c.from, c.to, v2_chunk_out_[k]);
            }
        };
        crew_.run(v2_needed_.size(), 128, transforms);
        crew_.run(v2_chunks_.size(), 1, chunks);
        if (placing_cancelled_.load(std::memory_order_relaxed)) return;
        // The shadows must follow the ground as it is drawn in this picture. The camera found by the votes of all the draws can
        // differ from that (in some places monsters or plants outvote it), and the shadows would slide over the ground and back.
        // A single piece can be wrong too (a thing that moves, or a piece paired with its neighbour), so the biggest pieces vote,
        // by their triangles, standing still included. Everything built on the ground moves alike. Only for the shadows.
        if (live_->shadow.load(std::memory_order_relaxed)) {
        v2_scene_votes_.clear();
        for (const std::uint32_t n : v2_needed_) {
            // Not an effect of the game's effects' layers: a monster's stream of fire, bigger than any piece of the ground, outvoted it
            // and every shadow of the zone shook with the fire in the in-between pictures.
            const std::uint32_t layer = summaries_before_[n].layer;
            const bool effect = layer != gpu::DrawInfo::kNoLayer && layer >= 6u;
            if (!summaries_before_[n].skinned && !effect && n < v2_new_count_.size() && v2_new_count_[n] != 0) v2_scene_votes_.push_back(n);
        }
        const std::size_t voters = std::min<std::size_t>(v2_scene_votes_.size(), 48u);
        std::partial_sort(v2_scene_votes_.begin(), v2_scene_votes_.begin() + static_cast<std::ptrdiff_t>(voters), v2_scene_votes_.end(),
                          [&](std::uint32_t x, std::uint32_t y) { return v2_new_count_[x] > v2_new_count_[y]; });
        struct SceneVote {
            interpolation::Matrix at, whole;
            std::size_t weight;
            bool ok;
        };
        std::vector<SceneVote> votes(voters);
        for (std::size_t i = 0; i < voters; ++i) {
            const std::uint32_t n = v2_scene_votes_[i];
            const V2Draw &d = v2_draws_[n];
            const interpolation::DrawSummary &summary = summaries_before_[n];
            const interpolation::Matrix eye = interpolation::multiply(summary.view, summary.world);
            interpolation::Matrix eye_t = eye, eye_inverse{}, older_inverse{};
            if (d.kind == V2Draw::kFollow) eye_t = interpolation::multiply(camera_t, d.own);
            if (d.kind == V2Draw::kBlend) {
                eye_t = interpolation::blend_affine(d.older_eye, d.own, t);
                if (v2_camera_.valid) eye_t = interpolation::multiply(camera_t, eye_t);
            }
            SceneVote &v = votes[i];
            v.weight = v2_new_count_[n];
            v.ok = interpolation::affine_inverse(eye, eye_inverse);
            if (!v.ok) continue;
            v.at = interpolation::multiply(eye_t, eye_inverse);
            v.whole = interpolation::multiply(eye, eye_inverse);
            if (d.kind == V2Draw::kFollow) v.whole = interpolation::rigid_at(v2_camera_, 1.0f);
            if (d.kind == V2Draw::kBlend && interpolation::affine_inverse(d.older_eye, older_inverse)) {
                v.whole = interpolation::multiply(eye, older_inverse);
            }
        }
        const auto same = [](const interpolation::Matrix &p, const interpolation::Matrix &q) {
            static constexpr float probes[3][3] = {{0, 0, -500}, {1000, 0, -3000}, {0, 1000, -3000}};
            for (const auto &o : probes) {
                float gap = 0.0f;
                for (std::size_t k = 0; k < 3; ++k) {
                    const float x = p[k] * o[0] + p[4 + k] * o[1] + p[8 + k] * o[2] + p[12 + k];
                    const float y = q[k] * o[0] + q[4 + k] * o[1] + q[8 + k] * o[2] + q[12 + k];
                    gap += (x - y) * (x - y);
                }
                if (gap > 9.0f) return false;
            }
            return true;
        };
        std::size_t best_weight = 0;
        for (std::size_t i = 0; i < voters; ++i) {
            if (!votes[i].ok) continue;
            std::size_t weight = 0;
            for (std::size_t j = 0; j < voters; ++j) {
                if (votes[j].ok && same(votes[i].at, votes[j].at)) weight += votes[j].weight;
            }
            if (weight > best_weight) {
                best_weight = weight;
                out.scene_motion = votes[i].at;
                out.scene_whole = votes[i].whole;
                out.scene_moved = true;
            }
        }
        } // the shadows
    }
    // Where each batch's vertices go, then the vertices: that writes disjoint ranges of the staging buffer and only reads
    // the rest, so it is shared between a few threads.
    out.ranges.assign(now.size(), Range{});
    v2_chunk_at_.resize(v2_chunks_.size());
    std::size_t total = 0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        const TapeEntry &entry = now[i];
        out.ranges[i].first = total;
        if (v2 && !entry.setup.through && entry.raw_complete) {
            for (std::size_t k = v2_first_chunk_[i]; k < v2_chunks_.size() && v2_chunks_[k].batch == i; ++k) {
                v2_chunk_at_[k] = total;
                total += v2_chunk_out_[k].size();
            }
        } else {
            total += entry.vertices.size();
        }
        out.ranges[i].count = total - out.ranges[i].first;
    }
    out.vertices.resize(total);
    const auto place_batches = [&](std::size_t from, std::size_t to) {
        for (std::size_t i = from; i < to; ++i) {
            const TapeEntry &entry = now[i];
            const std::span<GpuVertex> vertices(out.vertices.data() + out.ranges[i].first, out.ranges[i].count);
            if (v2 && !entry.setup.through && entry.raw_complete) {
                for (std::size_t k = v2_first_chunk_[i]; k < v2_chunks_.size() && v2_chunks_[k].batch == i; ++k) {
                    std::copy(v2_chunk_out_[k].begin(), v2_chunk_out_[k].end(), out.vertices.begin() + static_cast<std::ptrdiff_t>(v2_chunk_at_[k]));
                }
            } else {
                std::copy(entry.vertices.begin(), entry.vertices.end(), vertices.begin());
            }
            if (entry.setup.through) {
                const int partner = i < flip_.partner.size() ? flip_.partner[i] : -1;
                if (partner >= 0 && !clearing(entry.setup)) {
                    blend_vertices(before_batches[static_cast<std::size_t>(partner)].vertices, vertices, t);
                }
            } else if (!(v2 && entry.raw_complete)) {
                place_again(entry, cameras, vertices, t);
            }
            if (entry.setup.overlay_stretch != 1.0f && !entry.setup.through) {
                for (GpuVertex &v : vertices) v.x = 240.0f + (v.x - 240.0f) * entry.setup.overlay_stretch;
            }
        }
    };
    crew_.run(now.size(), 8, place_batches);
    out.calc_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
}

// The thread that works out the in-between pictures ahead, in the order they are due. The drawing thread then only sends them to
// the GPU, and has the rest of the time for the game's own lists: working them out was most of what a picture cost it.
void GlBackend::placing_main() {
    use_cores(Cores::Fast);
    std::unique_lock lock(placing_mutex_);
    for (;;) {
        std::size_t next = placed_.size();
        if (placing_on_) {
            // A picture whose moment has gone by is no longer drawn (tick), unless it is the one asked for.
            const auto now = std::chrono::steady_clock::now();
            for (std::size_t i = placing_wanted_; i < placing_count_; ++i) {
                if (placed_[i].state != Placed::Waiting) continue;
                if (i == placing_wanted_ || pacing_.start + pacing_.step * static_cast<int>(i) + pacing_.step / 2 > now) {
                    next = i;
                    break;
                }
            }
        }
        if (placing_quit_) return;
        if (next == placed_.size()) {
            placing_on_ = false;
            placing_wake_.wait(lock);
            continue;
        }
        Placed &picture = placed_[next];
        picture.state = Placed::Working;
        placing_busy_ = true;
        const float t = std::clamp(static_cast<float>(next + 1) / static_cast<float>(placing_count_ + 1), 0.0f, 1.0f);
        lock.unlock();
        place_between(*flip_.now, flip_.before, t, picture);
        lock.lock();
        picture.state = placing_cancelled_.load(std::memory_order_relaxed) ? Placed::Waiting : Placed::Ready;
        placing_busy_ = false;
        placing_ready_.notify_all();
    }
}

// A new flip's in-between pictures, to be worked out from now on.
void GlBackend::start_placing(int factor) {
    std::unique_lock lock(placing_mutex_);
    placing_count_ = static_cast<std::size_t>(std::clamp(factor - 1, 0, static_cast<int>(placed_.size())));
    for (Placed &p : placed_) p.state = Placed::Waiting;
    placing_wanted_ = 0;
    placing_cancelled_ = false;
    placing_alone_ = std::thread::hardware_concurrency() < 4; // no core to spare: worked out as they are drawn
    if (placing_alone_ || placing_count_ == 0) return;
    placing_on_ = true;
    if (!placing_thread_.joinable()) placing_thread_ = std::thread([this] { placing_main(); });
    lock.unlock();
    placing_wake_.notify_one();
}

// Before anything the pictures are made from changes.
void GlBackend::stop_placing() {
    std::unique_lock lock(placing_mutex_);
    placing_on_ = false;
    placing_count_ = 0;
    placing_cancelled_ = true;
    placing_ready_.notify_all(); // the window thread may be waiting for one
    placing_ready_.wait(lock, [this] { return !placing_busy_; });
}

// The picture `index` of the shown flip; null when it is not ready and `wait` is false.
const GlBackend::Placed *GlBackend::placed_picture(std::size_t index, bool wait) {
    std::unique_lock lock(placing_mutex_);
    if (index >= placing_count_) return nullptr;
    Placed &picture = placed_[index];
    if (placing_alone_) {
        if (!wait) return nullptr;
        lock.unlock();
        place_between(*flip_.now, flip_.before, static_cast<float>(index + 1) / static_cast<float>(placing_count_ + 1), picture);
        return &picture;
    }
    if (picture.state != Placed::Ready) {
        placing_wanted_ = index;
        if (!placing_on_) {
            placing_on_ = true;
            placing_wake_.notify_one();
        }
        if (!wait) return nullptr;
        placing_ready_.wait(lock, [&] { return picture.state == Placed::Ready || placing_cancelled_.load(std::memory_order_relaxed); });
        if (picture.state != Placed::Ready) return nullptr;
    }
    return &picture;
}

// ---------------------------------------------------------------- the window thread

#if !defined(_WIN32) && !defined(__ANDROID__)
// Makes a context current with no window. SDL says yes and leaves none current with Wayland and offscreen: there it is asked of EGL.
bool current_without_window(SDL_GLContext context) {
    if (!SDL_GL_MakeCurrent(nullptr, context)) return false;
    const SDL_EGLDisplay display = SDL_EGL_GetCurrentDisplay();
    if (display == nullptr) return true; // GLX, where SDL does it
    using MakeCurrent = unsigned (*)(SDL_EGLDisplay, void *, void *, SDL_GLContext);
    const auto make_current = reinterpret_cast<MakeCurrent>(SDL_EGL_GetProcAddress("eglMakeCurrent"));
    return make_current != nullptr && make_current(display, nullptr, nullptr, context) != 0;
}
#endif

bool GlBackend::start_window() {
#if defined(__ANDROID__)
    return false; // the window's surface comes and goes there (show)
#else
    if (window_thread_.joinable()) return true;
    if (window_failed_) return false;
    window_failed_ = true;
    // Only with NVIDIA's driver, where it was measured. With AMD's a player had 120 pictures a second instead of 180, and all of
    // them again without it. A GPU at its limit does not make the flips late with it, so `picture_rate_` never lowers the number of
    // pictures and some are left out unevenly. MHF_WINDOW_THREAD=0 or 1 chooses, to compare.
    if (const char *v = std::getenv("MHF_WINDOW_THREAD"); v != nullptr && (v[0] == '0' || v[0] == '1')) {
        if (v[0] == '0') return false;
    } else if (const auto *vendor = reinterpret_cast<const char *>(gl_.GetString(GL_VENDOR));
               vendor == nullptr || std::strstr(vendor, "NVIDIA") == nullptr) {
        return false;
    }
    if (std::thread::hardware_concurrency() < 4) return false;
    auto other = std::make_unique<GlBackend>(*this);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    other->context_ = SDL_GL_CreateContext(window_);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    // The window is the other's from here on. (Windows needs one to make a context current: both may have the same.)
#if defined(_WIN32)
    SDL_GL_MakeCurrent(window_, context_);
#else
    if (!current_without_window(context_) || gl_.GetString(GL_VERSION) == nullptr) SDL_GL_MakeCurrent(window_, context_);
#endif
    if (other->context_ == nullptr) {
        std::fprintf(stderr, "[gl] no second context for the window (%s): the pictures share the drawing thread\n", SDL_GetError());
        SDL_GL_MakeCurrent(window_, context_);
        return false;
    }
    gl_.Flush(); // what both share exists
    GlBackend *const w = other.get();
    window_thread_ = std::thread([w] { w->window_main(); });
    {
        std::unique_lock lock(w->ask_mutex_);
        w->ask_done_.wait(lock, [w] { return w->context_tried_; });
    }
    window_backend_ = std::move(other);
    if (!window_backend_->context_ok_) {
        window_thread_.join();
        window_backend_.reset();
        SDL_GL_MakeCurrent(window_, context_);
        return false;
    }
    window_failed_ = false;
    have_state_ = false;
    textures_changed_ = true; // all there are
    std::fprintf(stderr, "[gl] the in-between pictures have a thread of their own\n");
    return true;
#endif
}

void GlBackend::stop_window() {
    if (!window_thread_.joinable()) return;
    end_handed_flip();
    {
        std::lock_guard lock(window_backend_->ask_mutex_);
        window_backend_->ask_quit_ = true;
    }
    window_backend_->ask_wake_.notify_all();
    window_thread_.join();
    window_backend_.reset();
}

// The flip just recorded, for the window thread to show from now on.
void GlBackend::hand_flip() {
    GlBackend &w = *window_backend_;
    Ask ask;
    ask.now = flip_.now;
    ask.address = flip_.address;
    ask.width = flip_.width;
    ask.height = flip_.height;
    ask.stride = flip_.stride;
    ask.format = flip_.format;
    ask.before_texture = slots_[flip_.before_slot].texture;
    ask.final_texture = flip_.final_texture;
    // A flip comes when the game's lists are done, a little sooner or later each time. Its pictures go out at an even pace all the
    // same: one interval after the last flip's, kept a short while behind the flips, which is what the first one takes to be ready.
    const auto behind = std::min<std::chrono::steady_clock::duration>(std::chrono::milliseconds(3), pacing_.step * 11 / 20);
    const auto usual = pacing_.start + behind;
    window_start_ += pacing_.interval;
    window_start_ += (usual - window_start_) / 16;
    window_start_ = std::clamp(window_start_, usual - behind * 2 / 3, usual + behind * 2 / 3);
    ask.start = window_start_;
    ask.interval = pacing_.interval;
    ask.step = pacing_.step;
    ask.uv_max[0] = flip_.uv_max[0];
    ask.uv_max[1] = flip_.uv_max[1];
    ask.aspect = flip_.aspect;
    ask.scale = scale_;
    ask.totals = all_totals();
    // Without waiting for the picture itself, which the GPU has only begun: the first ones in between would go by meanwhile.
    ask.textures = std::exchange(textures_ready_, nullptr);
    ask.drawn = gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (textures_changed_) { // some came after the last draws: after it all, then
        if (ask.textures != nullptr) gl_.DeleteSync(ask.textures);
        ask.textures = gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        textures_changed_ = false;
    }
    gl_.Flush();
    {
        std::unique_lock lock(w.ask_mutex_);
        w.ask_done_.wait(lock, [&w] { return !w.asked_; }); // the picture before is still going out
        w.next_ = ask;
        w.asked_ = w.using_ = true;
        w.ending_ = false;
    }
    w.ask_wake_.notify_one();
    late_us_ += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - pacing_.start).count();
    pacing_.active = false;
    handed_ = handed_last_ = true;
    ++handed_flips_;
    // For the menu, which draws the last picture again while no other comes.
    last_texture_ = flip_.final_texture;
    last_uv_[0] = flip_.uv_max[0];
    last_uv_[1] = flip_.uv_max[1];
    window_until_ = window_start_ + pacing_.interval;
}

// With what the one this works for had counted when it asked.
FramePacingTotals GlBackend::all_totals() const {
    FramePacingTotals all = pacing_totals_;
    if (owner_ == nullptr) {
        all.game_cpu_us = static_cast<double>(game_thread_cpu_us().load(std::memory_order_relaxed));
        all.drawing_cpu_us = static_cast<double>(host_thread_cpu_us());
        return all;
    }
    for (std::size_t i = 0; i < all.events.size(); ++i) all.events[i] += ask_.totals.events[i];
    all.swap_us += ask_.totals.swap_us;
    all.show_us += ask_.totals.show_us;
    all.interpolation_vertices_us += ask_.totals.interpolation_vertices_us;
    all.game_cpu_us = ask_.totals.game_cpu_us;
    all.drawing_cpu_us = ask_.totals.drawing_cpu_us;
    return all;
}

// Before anything a handed flip is made of changes: what is left of it is its own picture, which only needs its texture.
void GlBackend::end_handed_flip() {
    if (!handed_) return;
    handed_ = false;
    stop_placing(); // it may be waiting for one
    GlBackend &w = *window_backend_;
    std::unique_lock lock(w.ask_mutex_);
    w.ending_ = true;
    w.ask_wake_.notify_one();
    w.ask_done_.wait(lock, [&w] { return !w.using_; });
}

// One picture as it is: a flip with none in between, a movie, or what the menu has behind it. Back once it has been drawn on the
// window, for its texture to be drawn over.
void GlBackend::hand_picture(GLuint texture, bool interpolated) {
    end_handed_flip();
    GlBackend &w = *window_backend_;
    Ask ask;
    ask.single = true;
    ask.interpolated = interpolated;
    ask.redraw_only = redraw_only_;
    ask.texture = texture;
    ask.uv_max[0] = last_uv_[0];
    ask.uv_max[1] = last_uv_[1];
    ask.aspect = picture_aspect_;
    ask.scale = scale_;
    ask.totals = all_totals();
    ask.drawn = gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    gl_.Flush();
    std::unique_lock lock(w.ask_mutex_);
    w.ask_done_.wait(lock, [&w] { return !w.asked_; });
    w.next_ = ask;
    w.asked_ = w.using_ = true;
    w.ending_ = false;
    w.ask_wake_.notify_one();
    w.ask_done_.wait(lock, [&w] { return !w.using_; });
    lock.unlock();
    wait_for_window();
}

void GlBackend::drop_scratch() {
    drop_smaa_targets(); // one of them holds its depth (apply_smaa)
    if (scratch_.fbo != 0) {
        gl_.DeleteFramebuffers(1, &scratch_.fbo);
        gl_.DeleteTextures(1, &scratch_.color);
        gl_.DeleteTextures(1, &scratch_.depth);
    }
    scratch_ = RenderTarget{};
}

// Until the window thread has nothing left to show, for textures it shows to go.
void GlBackend::settle_window() {
    if (window_backend_ == nullptr) return;
    end_handed_flip();
    GlBackend &w = *window_backend_;
    std::unique_lock lock(w.ask_mutex_);
    w.ask_done_.wait(lock, [&w] { return !w.asked_ && !w.using_ && !w.showing_; });
}

// On the GPU, with this thread going on: until the last picture the window thread has finished is drawn.
void GlBackend::wait_for_window() {
    GLsync fence{};
    {
        std::lock_guard lock(window_backend_->ask_mutex_);
        std::swap(fence, window_backend_->picture_fence_);
    }
    wait_for(fence);
}

// For the log: what the window thread's pictures took.
void GlBackend::window_costs() {
    std::lock_guard lock(window_backend_->ask_mutex_);
    cost_ = window_backend_->cost_seen_;
    if (pacing_totals_[PacingEvent::Scheduled] % 120 == 0) window_backend_->cost_told_ = true;
    shown_ = window_backend_->shown_seen_;
}

// On the window thread, with a picture drawn on the window and about to be shown: nothing of the owner's is read after this when it
// was the last one of its ask.
void GlBackend::picture_drawn() {
    const bool last = ask_.single || !pacing_.active; // (show_final has ended the pacing)
    GLsync fence{};
    if (last) {
        fence = gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        gl_.Flush();
    }
    if (const auto now = std::chrono::steady_clock::now(); now - log_time_ > std::chrono::seconds(4)) { // with MHF_GPU_LOG
        gpu_clock_.report(std::chrono::duration<double>(now - log_time_).count(), "window thread, ");
        log_time_ = now;
    }
    std::lock_guard lock(ask_mutex_);
    if (cost_told_) cost_ = {};
    cost_told_ = false;
    cost_seen_ = cost_;
    shown_seen_ = shown_;
    if (last) {
        if (picture_fence_ != nullptr) gl_.DeleteSync(picture_fence_);
        picture_fence_ = fence;
    }
    if (last || ending_) {
        if (using_ && !asked_) {
            using_ = false;
            ask_done_.notify_all();
        }
    }
}

// On the GPU, with this thread going on.
void GlBackend::wait_for(GLsync &fence) {
    if (fence == nullptr) return;
    gl_.WaitSync(fence, 0, GL_TIMEOUT_IGNORED);
    gl_.DeleteSync(fence);
    fence = nullptr;
}

void GlBackend::take_ask() {
    if (ask_.scale != scale_) { // the owner's resolution changed: this one's targets are made again as they are needed
        scale_ = ask_.scale;
        drop_scratch();
        blur_ready_ = false;
    }
    picture_aspect_ = ask_.aspect;
    if (ask_.single) {
        wait_for(ask_.drawn);
        return;
    }
    wait_for(ask_.textures);
    slot_shown_ = -1;
    flip_.now = ask_.now;
    flip_.address = ask_.address;
    flip_.width = ask_.width;
    flip_.height = ask_.height;
    flip_.stride = ask_.stride;
    flip_.format = ask_.format;
    flip_.before_slot = 0;
    flip_.final_texture = ask_.final_texture;
    flip_.uv_max[0] = ask_.uv_max[0];
    flip_.uv_max[1] = ask_.uv_max[1];
    flip_.aspect = ask_.aspect;
    ++between_flip_;
    if (before_fbo_ == 0) gl_.GenFramebuffers(1, &before_fbo_);
    gl_.BindFramebuffer(GL_FRAMEBUFFER, before_fbo_);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ask_.before_texture, 0);
    slots_[0].fbo = before_fbo_;
    slots_[0].texture = ask_.before_texture;
    pacing_.active = true;
    pacing_.start = pacing_.next_due = ask_.start;
    pacing_.interval = ask_.interval;
    pacing_.step = ask_.step;
}

// Two pictures on their way are enough for the GPU never to wait for the next one; more would only be shown later, or hold this
// thread up in the driver, and the owner with it.
bool GlBackend::gpu_full() {
    while (!in_flight_.empty() && gl_.ClientWaitSync(in_flight_.front(), 0, 0) != GL_TIMEOUT_EXPIRED) {
        gl_.DeleteSync(in_flight_.front());
        in_flight_.pop_front();
    }
    return in_flight_.size() >= 2;
}

void GlBackend::window_main() {
    use_cores(Cores::Fast);
    const bool ok = SDL_GL_MakeCurrent(window_, context_) && init_context();
    if (!ok) std::fprintf(stderr, "[gl] the window's thread cannot draw (%s): the pictures share the drawing thread\n", SDL_GetError());
    std::unique_lock lock(ask_mutex_);
    context_tried_ = true;
    context_ok_ = ok;
    ask_done_.notify_all();
    while (ok && !ask_quit_) {
        if (pacing_.active) {
            // The owner has the next flip ready: this one's own picture closes it, without what is left in between.
            const bool closing = ending_ || asked_;
            if (!closing && std::chrono::steady_clock::now() < pacing_.next_due) {
                ask_wake_.wait_until(lock, pacing_.next_due);
                continue;
            }
            if (!closing && gpu_full()) {
                ask_wake_.wait_for(lock, std::chrono::microseconds(200));
                continue;
            }
            if (closing && !asked_ && using_) {
                using_ = false;
                ask_done_.notify_all();
            }
            showing_ = true;
            lock.unlock();
            if (closing) show_final();
            else tick();
            lock.lock();
            showing_ = false;
            ask_done_.notify_all();
            continue;
        }
        if (asked_) {
            ask_ = next_;
            asked_ = false;
            showing_ = true;
            ask_done_.notify_all();
            lock.unlock();
            take_ask();
            if (ask_.single) {
                redraw_only_ = ask_.redraw_only;
                show(ask_.texture, ask_.uv_max[0], ask_.uv_max[1], ask_.interpolated);
                redraw_only_ = false;
            }
            lock.lock();
            showing_ = false;
            ask_done_.notify_all();
            continue;
        }
        if (using_) { // everything of the flip has been shown
            using_ = false;
            ask_done_.notify_all();
        }
        ask_wake_.wait(lock);
    }
    using_ = asked_ = false;
    ask_done_.notify_all();
    lock.unlock();
    dx_window_.reset();
    SDL_GL_MakeCurrent(window_, nullptr);
}

void GlBackend::render_between(const RenderTarget &shown, const std::vector<TapeEntry> &now, const Slot &before_slot,
                               const Placed &placed, float t) {
    const std::vector<GpuVertex> &vertices = placed.vertices;
    const std::vector<Range> &ranges = placed.ranges;
    const interpolation::Matrix &camera_at = placed.camera_at, &scene_motion = placed.scene_motion, &scene_whole = placed.scene_whole;
    const bool scene_moved = placed.scene_moved;
    const bool v2 = v2_enabled_ && v2_ready_ && !summaries_before_.empty();
    const GLsizei w = static_cast<GLsizei>(shown.width) * scale_, h = static_cast<GLsizei>(shown.height) * scale_;
    if (scratch_.fbo == 0 || scratch_.width != shown.width || scratch_.height != shown.height) {
        if (scratch_.fbo != 0) drop_scratch();
        scratch_.address = shown.address;
        scratch_.stride = shown.stride;
        scratch_.width = shown.width;
        scratch_.format = shown.format;
        allocate(scratch_, shown.height);
    }
    gpu_clock_.mark("idle");
    // Start from the previous picture, with a fresh depth buffer.
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, before_slot.fbo);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, scratch_.fbo);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.DepthMask(GL_TRUE);
    const auto first = std::ranges::find_if(now, [](const TapeEntry &e) { return !e.vertices.empty() || !e.raw.empty(); });
    if (first != now.end() && clears_all(first->setup, scratch_)) {
        gl_.ClearColor(0, 0, 0, 0); // nothing of it would be left
        gl_.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    } else {
        gl_.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        gl_.Clear(GL_DEPTH_BUFFER_BIT);
    }
    gpu_clock_.mark("start");

    using Clock = std::chrono::steady_clock;
    const auto us = [](Clock::time_point from, Clock::time_point to) {
        return std::chrono::duration<double, std::micro>(to - from).count();
    };
    // What each batch costs takes three clock reads, and on some devices a read is slow: only when the log is on.
    static const bool timed = std::getenv("MHF_INTERP_LOG") != nullptr;
    const auto t_upload = Clock::now();
    gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
    gl_.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(GpuVertex)), vertices.data(),
                   GL_STREAM_DRAW);
    const auto calc_us = placed.calc_us;
    cost_.calc_us += calc_us;
    if (live_->frame_pacing.active()) pacing_totals_.interpolation_vertices_us += calc_us;
    cost_.upload_us += us(t_upload, Clock::now());
    // Projected shadows, as in the flip's own picture: once, after the 3D scene and before the 2D drawing over it. The flip's
    // map holds while at most one newer one was drawn (there are two).
    bool shadow_pending = flip_.shadow.valid && shadow_ready_ && live_->shadow.load(std::memory_order_relaxed) &&
                          shadow_generation_ - flip_.shadow.generation < 2u;
    bool scene_drawn = false;
    const bool smaa_target = scratch_.width >= 480u && scratch_.width <= 512u &&
                             scratch_.height >= 272u && scratch_.height <= 274u;
    bool smaa_pending = live_->smaa.load(std::memory_order_relaxed) && smaa_target;
    bool smaa_scene_drawn = false;
    if (between_checks_flip_ != between_flip_ || between_checks_.size() != now.size()) {
        between_checks_.assign(now.size(), 0);
        between_checks_flip_ = between_flip_;
    }
    forget_state();
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (ranges[i].count == 0) continue;
        if (shadow_pending && (key_reg(now[i].setup.key, kClearMode) & 1u) == 0) {
            const bool haze = now[i].setup.haze || is_camera_haze(now[i].setup.key, now[i].vertices) || weather_sheet(now[i].setup);
            if (!now[i].setup.through && !haze) {
                if ((key_reg(now[i].setup.key, kZTestEnable) & 1u) != 0 && (key_reg(now[i].setup.key, kZWriteDisable) & 1u) == 0) {
                    scene_drawn = true;
                }
            } else if (scene_drawn) {
                shadow_pending = false;
                forget_state();
                // A fixed point has the eye coordinates v_t = C * v_flip, with C = (the camera's motion up to t) * (its motion
                // over the whole flip, undone): the pixel looks up the map through v_flip = C^-1 * v_t.
                float eye_to_map[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
                if (v2 && (scene_moved || v2_camera_.valid)) {
                    const interpolation::Matrix c = scene_moved ? scene_motion : interpolation::multiply(camera_at, v2_camera_.inverse);
                    for (int k = 0; k < 3; ++k) {
                        for (int j = 0; j < 3; ++j) eye_to_map[3 * k + j] = c[static_cast<std::size_t>(4 * k + j)];
                        eye_to_map[9 + k] = c[static_cast<std::size_t>(12 + k)];
                    }
                }
                // The player moves between flips: its small map is drawn again with it where it is at this moment, from the same
                // points of the flip before, brought into this flip's eye space. Everything else stays as the flip mapped it.
                const ShadowKept &kept = shadow_kept_[flip_.shadow.generation % 3u];
                const ShadowKept &older = shadow_kept_[(flip_.shadow.generation + 2u) % 3u];
                if (v2 && (scene_moved || v2_camera_.valid) && flip_.shadow.player_half > 0.0f && kept.generation == flip_.shadow.generation) {
                    // Only the player's pieces: the map drawn here holds nothing else, so nothing else is copied or uploaded
                    // (the scenery's vertices are most of the picture, and copying them for every in-between picture cost
                    // more than drawing the map).
                    shadow_between_.clear();
                    shadow_between_ranges_.clear();
                    const bool blend = older.generation + 1u == kept.generation;
                    // By the same motion as the rest of the shadows, or the hunter's would jump between its two places.
                    const interpolation::Matrix motion = !blend ? interpolation::Matrix{} : scene_moved ? scene_whole : interpolation::rigid_at(v2_camera_, 1.0f);
                    // Each piece's partner in the flip before, worked out once for all the in-between pictures of this flip.
                    if (blend && shadow_pairs_generation_ != kept.generation) pair_player_pieces(kept, older, motion, 0.25f * flip_.shadow.player_half);
                    // In the order of the buffer, where those of one state are together.
                    shadow_between_order_.clear();
                    for (std::size_t i = 0; i < kept.ranges.size(); ++i) {
                        if (kept.ranges[i].player) shadow_between_order_.push_back(i);
                    }
                    std::sort(shadow_between_order_.begin(), shadow_between_order_.end(),
                              [&](std::size_t a, std::size_t b) { return kept.ranges[a].first < kept.ranges[b].first; });
                    for (const std::size_t i : shadow_between_order_) {
                        const KeptRange &r = kept.ranges[i];
                        KeptRange piece = r;
                        piece.first = static_cast<std::uint32_t>(shadow_between_.size() / 5u);
                        const float *source = kept.vertices.data() + static_cast<std::size_t>(r.first) * 5u;
                        shadow_between_.insert(shadow_between_.end(), source, source + static_cast<std::size_t>(r.count) * 5u);
                        shadow_between_ranges_.push_back(piece);
                        if (!blend || shadow_pairs_[i] < 0) continue;
                        const KeptRange &from = older.ranges[static_cast<std::size_t>(shadow_pairs_[i])];
                        for (std::uint32_t v = 0; v < r.count; ++v) {
                            float *out = shadow_between_.data() + (static_cast<std::size_t>(piece.first) + v) * 5u;
                            const float *in = older.vertices.data() + (static_cast<std::size_t>(from.first) + v) * 5u;
                            for (int k = 0; k < 3; ++k) {
                                const float old_here = motion[static_cast<std::size_t>(k)] * in[0] + motion[static_cast<std::size_t>(4 + k)] * in[1] +
                                                       motion[static_cast<std::size_t>(8 + k)] * in[2] + motion[static_cast<std::size_t>(12 + k)];
                                out[k] = old_here + (out[k] - old_here) * t;
                            }
                        }
                    }
                    ShadowMapGeometry between{shadow_between_, shadow_between_ranges_};
                    draw_shadow_map(flip_.shadow, between, true);
                }
                apply_shadow(scratch_, flip_.shadow, eye_to_map);
                gl_.BindVertexArray(vao_);
                gl_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
                have_state_ = false;
            }
        }
        if (smaa_pending && (key_reg(now[i].setup.key, kClearMode) & 1u) == 0) {
            if (!now[i].setup.through) {
                smaa_scene_drawn = true;
            } else if (smaa_scene_drawn) {
                smaa_pending = false;
                forget_state();
                gpu_clock_.mark("scene");
                apply_smaa(scratch_);
            }
        }
        const auto t_state = timed ? Clock::now() : Clock::time_point{};
        emit_state(now[i].setup, scratch_);
        // Whether it is an effect: worked out the first time this flip's batch is drawn, then kept for its other pictures.
        const bool effect = between_effect(i, now, placed);
        if (effect) send(kSentDepthMask, {0u}, [&] { gl_.DepthMask(GL_FALSE); });
        const auto t_draw = timed ? Clock::now() : Clock::time_point{};
        if (now[i].setup.clears) clear_target(now[i].setup, scratch_);
        else draw_range(ranges[i].first, ranges[i].count);
        if (!timed) continue;
        cost_.state_us += us(t_state, t_draw);
        cost_.draw_us += us(t_draw, Clock::now());
    }
    finish_run();
    if (sent_known_[kSentDepthMask] && sent_[kSentDepthMask][0] == 0u) gl_.DepthMask(GL_TRUE);
    gpu_clock_.mark(smaa_pending ? "scene" : "2d");
    if (smaa_pending && smaa_scene_drawn) {
        apply_smaa(scratch_);
    }
    if (owner_ != nullptr) forget_state(); // its sampler does not stay for the window
    ++cost_.pictures;
    ++pacing_totals_[PacingEvent::Generated];
    cost_.batches += now.size();
    cost_.vertices += vertices.size();
    have_state_ = false;
}

// Where the shown picture is between the previous flip (0) and this one (1) at `when`. Pictures run one step behind
// the game: the first one, drawn as the flip arrives, is already one step in, and the flip's own picture is due one
// step before the next flip is.
float GlBackend::phase_at(std::chrono::steady_clock::time_point when) const {
    double elapsed = std::chrono::duration<double>(when - pacing_.start).count();
    const double interval = std::chrono::duration<double>(pacing_.interval).count();
    const double step = std::chrono::duration<double>(pacing_.step).count();
    if (interval <= 0.0 || step <= 0.0) return 1.0f;
    // A picture always sits exactly on the slot nearest to the moment it is drawn: steady motion moves in whole shares
    // of a flip's move, also when a busy GE made it late (it is shown at its slot instead of being dropped).
    elapsed = std::round(elapsed / step) * step;
    return static_cast<float>(std::clamp((elapsed + step) / interval, 0.0, 1.0));
}

// Which of the flip's in-between pictures is for that moment.
std::size_t GlBackend::picture_index(float phase) const {
    const double pictures = std::chrono::duration<double>(pacing_.interval).count() / std::chrono::duration<double>(pacing_.step).count();
    return static_cast<std::size_t>(std::max(std::lround(static_cast<double>(phase) * pictures) - 1, 0l));
}

void GlBackend::show_final() {
    pacing_.active = false;
    picture_aspect_ = flip_.aspect;
    if (owner_ != nullptr) wait_for(ask_.drawn);
    show(flip_.final_texture, flip_.uv_max[0], flip_.uv_max[1]);
}

void GlBackend::show_between(float phase) {
    RenderTarget shown;
    shown.address = flip_.address;
    shown.width = flip_.width;
    shown.height = flip_.height;
    shown.stride = flip_.stride;
    shown.format = flip_.format;
    const Placed *placed = (owner_ != nullptr ? owner_ : this)->placed_picture(picture_index(phase), true);
    if (placed == nullptr) return;
    // MHF_GPU_LOG=2 (testing aid): each picture several times over, for the GPU to have work without a pause. What it takes is then
    // what the log says; otherwise its waits for the processor count too.
    static const char *const again = std::getenv("MHF_GPU_LOG");
    for (int n = again != nullptr && again[0] == '2' ? 6 : 1; n > 1; --n) render_between(shown, *flip_.now, slots_[flip_.before_slot], *placed, phase);
    render_between(shown, *flip_.now, slots_[flip_.before_slot], *placed, phase);
    picture_aspect_ = flip_.aspect;
    show(scratch_.color, flip_.uv_max[0], flip_.uv_max[1], true);
}

// Called by the GE worker when the next picture is due (and it has no display list to run). Draws the picture for
// this moment, however late it is, and asks to be called again one step later; the flip's own picture closes it.
void GlBackend::tick() {
    submit();
    if (!pacing_.active) {
        redraw_only_ = true; // nothing new to show (the menu is up and no picture came): draw the last one again
        show(last_texture_, last_uv_[0], last_uv_[1]);
        redraw_only_ = false;
        have_state_ = false;
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    float phase = phase_at(now);
    if (owner_ != nullptr) {
        // With nothing else to do, a picture that is a little late still goes out, and the ones after it make up for it.
        const float step = static_cast<float>(std::chrono::duration<double>(pacing_.step).count() / std::chrono::duration<double>(pacing_.interval).count());
        const int slot = static_cast<int>(std::lround(phase / step)) - 1;
        const int next = std::min(slot, std::max(slot_shown_ + 1, slot - 1));
        if (next < slot) phase = static_cast<float>(next + 1) * step;
        slot_shown_ = next;
    }
    // A tick can run a little past its due time and still draw the same phase.
    if (live_->frame_pacing.active() && now > pacing_.next_due) {
        ++pacing_totals_[PacingEvent::TickPastDue];
        const float due_phase = phase_at(pacing_.next_due);
        if (due_phase < 0.999f && phase > due_phase) {
            ++pacing_totals_[phase >= 0.999f ? PacingEvent::IntermediateReplacedByFinal : PacingEvent::IntermediateAdvanced];
        }
    }
    if (phase >= 0.999f) {
        show_final();
        return;
    }
    show_between(phase);
    // The next one at the next slot (anchored to the flip, so waking up a little late does not add up), at once if that
    // slot has already passed, and never after the moment the flip's own picture is due.
    const auto final_due = pacing_.start + pacing_.interval - pacing_.step;
    const double slots = std::chrono::duration<double>(now - pacing_.start).count() /
                         std::chrono::duration<double>(pacing_.step).count();
    const std::chrono::steady_clock::time_point next_slot =
        pacing_.start + pacing_.step * static_cast<std::chrono::steady_clock::rep>(std::floor(slots + 0.5) + 1.0);
    pacing_.next_due = std::min(std::max(owner_ != nullptr ? pacing_.start + pacing_.step * (slot_shown_ + 1) : next_slot, now), final_due);
}

// The same in the middle of a display list, where one batch has ended and the next has not begun: the list is not cut,
// nor any batch, and a texture that changes is made anew (texture_for), so what the flip being shown uses is all there.
void GlBackend::tick_mid_list() {
    const auto now = std::chrono::steady_clock::now();
    if (now < pacing_.next_due) return;
    // Not once the list has begun to draw again what the picture reads as a texture: it would show half drawn.
    for (const std::uint32_t address : flip_.sampled) {
        if (const auto it = targets_.find(address); it != targets_.end() && it->second.last_draw == frame_) return;
    }
    // Nor before it has been worked out: the list goes on meanwhile.
    if (const float phase = phase_at(now); phase < 0.999f && placed_picture(picture_index(phase), false) == nullptr) return;
    ++mid_list_;
    tick();
    mid_list_time_ += std::chrono::steady_clock::now() - now;
}

// At a flip: how many pictures may go out in the middle of the next one's display lists. One more while the drawing thread
// had time to spare; fewer when flips come late or it has none left, and then no more for a while, longer each time.
void GlBackend::pace_mid_list() {
    using namespace std::chrono_literals;
    const auto now = std::chrono::steady_clock::now();
    const auto took = now - mid_list_flip_;
    mid_list_flip_ = now;
    // The pictures in the middle of a list go first: the rest are counted only once there are none of those.
    // With the window thread this one draws none: it is only late when the processor or the GPU cannot keep up.
    next_factor_ = picture_rate_.flip(took, !handed_last_ && mid_list_most_ > 0 && factor_ > 1 ? took : spare_);
    if (factor_ > 1 && !handed_last_ && took < 200ms) { // (a loading screen says nothing)
        spare_usual_ += (spare_ - spare_usual_) / 8;
        if (took > 41ms) mid_list_late_ += 8;
        else if (mid_list_late_ > 0) --mid_list_late_;
        if (mid_list_most_ > 0 && (mid_list_late_ > 16 || spare_usual_ < 500us)) {
            mid_list_late_ = 0;
            --mid_list_most_;
            mid_list_hold_ = mid_list_penalty_;
            mid_list_penalty_ = std::min(mid_list_penalty_ * 2, 150);
            mid_list_calm_ = 0;
        } else if (++mid_list_calm_ == 900) {
            mid_list_penalty_ = 30;
        } else if (mid_list_hold_ > 0) {
            --mid_list_hold_;
        } else if (mid_list_ >= mid_list_most_ && mid_list_most_ < factor_ && spare_usual_ > 3ms) {
            ++mid_list_most_;
            mid_list_hold_ = 10;
        }
    }
    handed_last_ = false;
    mid_list_ = 0;
    spare_ = {};
}

void GlBackend::flush_pictures() {
    end_handed_flip();
    if (pacing_.active) {
        if (live_->frame_pacing.active() && phase_at(pacing_.next_due) < 0.999f) {
            ++pacing_totals_[PacingEvent::IntermediatePreemptedByFlip];
        }
        show_final(); // the next flip came before this one was fully shown
    }
}

// Schedules the in-between pictures, the first one due at once, ending with the flip's own picture. Returns false
// (nothing scheduled) when this flip cannot be interpolated; the caller then shows it as usual. Either way the picture
// is kept for the next flip.
// Matches the draws of this flip with the previous flip's (the second design) and, with
// MHF_INTERP_V2_LOG=1, reports once a second how the matching went: draws, matched, repaired instances, rejected
// pairs, the camera's turn and move, and the cuts.
void GlBackend::match_v2(std::uint32_t shown) {
    interpolation::mark_eligible(recording_, shown);
    v2_ready_ = false;
    v2_prepared_ = false;
    static const bool log = std::getenv("MHF_INTERP_V2_LOG") != nullptr;
    struct Totals {
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        unsigned flips = 0, cuts = 0, continued = 0, off_crowd = 0;
        std::uint64_t crowd_votes = 0, camera_crowd_votes = 0, crowd_voters = 0;
        std::uint64_t eligible = 0, matched = 0, repaired = 0, rejected = 0, crowded = 0, objects = 0, votes = 0, voters = 0;
        float sum_angle = 0;
        float max_angle = 0, max_distance = 0;
        double us = 0;
        std::map<std::string, unsigned> why;
    };
    static Totals totals;
    if (!summaries_before_.empty()) {
        const auto t0 = std::chrono::steady_clock::now();
        const interpolation::Matching &m = matcher_.match(summaries_before_, recording_, cut_thresholds_);
        if (v2_enabled_) {
            v2_older_of_.assign(recording_.size(), -1);
            for (std::size_t i = 0; i < m.newer_of.size(); ++i) {
                if (m.newer_of[i] >= 0) v2_older_of_[static_cast<std::size_t>(m.newer_of[i])] = static_cast<std::int32_t>(i);
            }
            v2_camera_ = m.camera_found ? interpolation::rigid_motion(m.camera) : interpolation::RigidMotion{};
            v2_ready_ = m.cut == nullptr;
        }
        if (log) {
            totals.us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            ++totals.flips;
            totals.eligible += m.eligible_newer;
            totals.matched += m.matched;
            totals.repaired += m.repaired;
            totals.rejected += m.rejected;
            totals.crowded += m.too_many_instances;
            totals.objects += m.objects;
            totals.votes += m.camera_votes;
            totals.voters += m.camera_voters;
            totals.sum_angle += m.camera_angle_degrees;
            if (m.camera_off_crowd) ++totals.off_crowd;
            totals.crowd_votes += m.crowd_votes;
            totals.camera_crowd_votes += m.camera_crowd_votes;
            totals.crowd_voters += m.crowd_voters;
            if (m.continued) ++totals.continued;
            if (m.cut != nullptr) {
                ++totals.cuts;
                ++totals.why[m.cut];
            }
            if (m.camera_found) {
                totals.max_angle = std::max(totals.max_angle, m.camera_angle_degrees);
                totals.max_distance = std::max(totals.max_distance, m.camera_distance);
            }
        }
    } else {
        matcher_.forget_motion();
    }
    if (v2_enabled_) {
        v2_older_.swap(summaries_before_); // each flip's go in the memory of the one before the last
        viewports_now_.swap(recording_viewports_);
        recording_viewports_.clear();
    }
    summaries_before_.swap(recording_);
    recording_.clear();
    if (!log || std::chrono::steady_clock::now() - totals.start < std::chrono::seconds(1) || totals.flips == 0) return;
    std::string why;
    for (const auto &[reason, count] : totals.why) why += " " + reason + " x" + std::to_string(count);
    std::fprintf(stderr, "[interp2] %u flips: %.0f eligible draws, %.1f%% matched, %llu instances repaired (%llu meshes over the cap), %llu rejected, "
                         "%.0f objects, camera votes %.0f%%, turn %.2f deg on average and up to %.1f deg, up to %.1f units, "
                         "%u continued, %u cuts%s, matching %.0f us a flip\n",
                 totals.flips, static_cast<double>(totals.eligible) / totals.flips,
                 totals.eligible != 0 ? 100.0 * static_cast<double>(totals.matched) / static_cast<double>(totals.eligible) : 0.0,
                 static_cast<unsigned long long>(totals.repaired), static_cast<unsigned long long>(totals.crowded),
                 static_cast<unsigned long long>(totals.rejected), static_cast<double>(totals.objects) / totals.flips,
                 totals.voters != 0 ? 100.0 * static_cast<double>(totals.votes) / static_cast<double>(totals.voters) : 0.0,
                 static_cast<double>(totals.sum_angle) / totals.flips, static_cast<double>(totals.max_angle),
                 static_cast<double>(totals.max_distance), totals.continued, totals.cuts,
                 why.c_str(), totals.us / totals.flips);
    // Whether the camera chosen is the motion most objects share (scenery standing still), or another one (the
    // hunter's, a monster's): the second shakes the scenery.
    std::fprintf(stderr, "[interp2]   camera off the crowd in %u of %u flips; objects agreeing: %.1f%% with the camera, %.1f%% with the crowd's\n",
                 totals.off_crowd, totals.flips,
                 totals.crowd_voters != 0 ? 100.0 * static_cast<double>(totals.camera_crowd_votes) / static_cast<double>(totals.crowd_voters) : 0.0,
                 totals.crowd_voters != 0 ? 100.0 * static_cast<double>(totals.crowd_votes) / static_cast<double>(totals.crowd_voters) : 0.0);
    totals = Totals{};
}

bool GlBackend::present_interpolated(RenderTarget &shown, const float uv_max[2]) {
    const auto now = std::chrono::steady_clock::now();
    const auto interval = now - last_flip_;
    last_flip_ = now;

    const GLsizei w = static_cast<GLsizei>(shown.width) * scale_, h = static_cast<GLsizei>(shown.height) * scale_;
    for (int i = 0; i < (window_backend_ != nullptr ? 3 : 2); ++i) ensure_slot(slots_[i], w, h);

    stop_placing();
    match_v2(shown.address);

    // The batches that drew to the picture being shown, and whether anything else wrote to it.
    std::vector<TapeEntry> mine;
    bool self_sampled = false;
    for (TapeEntry &e : tape_) {
        if (e.setup.target != shown.address) continue;
        self_sampled = self_sampled || e.setup.self_sampled;
        mine.push_back(std::move(e));
    }
    const bool copied = touched_.count(shown.address) != 0 || touched_.count(~0u) != 0;

    // Keep this picture for the next flip.
    gpu_clock_.mark("flip");
    if (window_backend_ != nullptr) wait_for_window(); // the slot was in the pictures of the flip before the last
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, shown.fbo);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, slots_[fill_slot_].fbo);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gpu_clock_.mark("keep");

    const auto ms = std::chrono::duration<double, std::milli>(interval).count();
    bool done = false;
    std::vector<int> partner;
    if (!previous_valid_) {
        ++pacing_totals_[PacingEvent::NoPrevious];
    } else if (copied || self_sampled) {
        ++pacing_totals_[PacingEvent::CopyOrSelfSample];
    } else if (ms < 22.0 || ms > 150.0) {
        ++pacing_totals_[ms < 22.0 ? PacingEvent::TooFast : PacingEvent::LongGap];
    } else if (mine.empty() || previous_.empty()) {
        ++pacing_totals_[PacingEvent::EmptyTape];
    } else if (analyze_2d(mine, previous_, partner) > kMaxChangedSprites && !clears_screen(mine)) {
        ++pacing_totals_[PacingEvent::ChangedSprites]; // lists, menus and dialogs: sprites appear, vanish or jump
    } else {
        flip_.partner = std::move(partner);
        recycle(flip_.before);
        flip_.before.swap(previous_);
        flip_.cameras = cameras_;
        flip_.cameras_before.clear();
        for (const Camera &c : cameras_) {
            const Camera *before = continued_camera(c, previous_cameras_);
            flip_.cameras_before.push_back(before != nullptr ? *before : c);
        }
        // Where each point of this flip was in the previous one (objects that move on their own).
        std::size_t points = 0;
        for (const TapeEntry &e : flip_.before) points += e.origins.size() * 2;
        std::size_t capacity = 1024;
        while (capacity < points * 2) capacity <<= 1;
        point_table_.assign(capacity, PointSlot{});
        const std::size_t mask = capacity - 1;
        const auto slot_of = [mask](std::uint64_t key) {
            return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 20u) & mask;
        };
        const auto insert_point = [&](std::uint64_t key, const float *position) {
            for (std::size_t i = slot_of(key);; i = (i + 1) & mask) {
                if (point_table_[i].key == 0) {
                    point_table_[i] = PointSlot{key, position};
                    return;
                }
                if (point_table_[i].key == key) return;
            }
        };
        const auto find_point = [&](std::uint64_t key) -> const float * {
            for (std::size_t i = slot_of(key);; i = (i + 1) & mask) {
                if (point_table_[i].key == key) return point_table_[i].position;
                if (point_table_[i].key == 0) return nullptr;
            }
        };
        for (const TapeEntry &e : flip_.before) {
            for (const Origin &o : e.origins) {
                if (o.x_key != 0) insert_point(o.x_key, o.x_world);
                if (o.y_key != 0 && o.y_key != o.x_key) insert_point(o.y_key, o.y_world);
            }
        }
        for (TapeEntry &e : mine) {
            for (Origin &o : e.origins) {
                if (o.x_key != 0) {
                    const float *was = find_point(o.x_key);
                    o.x_moved = was != nullptr;
                    if (o.x_moved) std::copy(was, was + 3, o.x_before);
                }
                if (o.y_key != 0) {
                    const float *was = find_point(o.y_key);
                    o.y_moved = was != nullptr;
                    if (o.y_moved) std::copy(was, was + 3, o.y_before);
                }
            }
            if (is_effect(e.setup.key)) unpair_jumping_particles(e.origins);
        }
        flip_.sampled.clear();
        for (const auto &[address, rt] : targets_) {
            const GLuint color = rt.color;
            if (color != 0 && std::ranges::any_of(mine, [color](const TapeEntry &e) { return e.setup.texture == color; })) flip_.sampled.push_back(address);
        }
        flip_.address = shown.address;
        flip_.width = shown.width;
        flip_.height = shown.height;
        flip_.stride = shown.stride;
        flip_.format = shown.format;
        flip_.before_slot = last_slot_;
        flip_.final_texture = slots_[fill_slot_].texture;
        flip_.shadow = shadow_pass_;
        ++between_flip_; // its in-between pictures check each draw for the shadows once, the first time
        flip_.shadow.valid = shadow_pass_.valid && shadow_done_frame_ == frame_ && shadow_pass_.address == shown.address;
        flip_.uv_max[0] = uv_max[0];
        flip_.uv_max[1] = uv_max[1];
        flip_.aspect = picture_aspect_;
        pacing_.active = true; // here, unless the window thread takes it (hand_flip)
        pacing_.start = now;
        pacing_.interval = interval;
        pacing_.step = std::chrono::duration_cast<std::chrono::steady_clock::duration>(interval / factor_);
        pacing_.next_due = now; // the first in-between picture goes out at once
        ++pacing_totals_[PacingEvent::Scheduled];
        done = true;
    }
    recycle(previous_);
    previous_.swap(mine);
    if (done) {
        flip_.now = &previous_; // the pictures of this flip draw from it, and the next flip pairs against it
        start_placing(factor_);
        // Not with the projected shadows, which are drawn from what this context has, nor when the flip reads a target the game's
        // next lists draw over.
        if (factor_ > 1 && flip_.sampled.empty() && !live_->shadow.load(std::memory_order_relaxed) && start_window()) hand_flip();
    }
    previous_cameras_ = cameras_;
    previous_valid_ = !copied && !self_sampled && !previous_.empty();
    last_slot_ = fill_slot_;
    fill_slot_ = (fill_slot_ + 1) % (window_backend_ != nullptr ? 3 : 2);

    static const bool log = std::getenv("MHF_INTERP_LOG") != nullptr;
    if (log && window_backend_ != nullptr) window_costs();
    if (log && (pacing_totals_[PacingEvent::Scheduled] + pacing_totals_[PacingEvent::EmptyTape] +
                pacing_totals_[PacingEvent::CopyOrSelfSample] + pacing_totals_[PacingEvent::TooFast] +
                pacing_totals_[PacingEvent::LongGap] + pacing_totals_[PacingEvent::NoPrevious] +
                pacing_totals_[PacingEvent::ChangedSprites]) % 120 == 0) {
        std::fprintf(stderr,
                     "[interp] x%d: interpolated %llu, skipped: first %llu, copy %llu, timing %llu, shape %llu, "
                     "menus %llu; pictures on screen %.0f per second\n",
                     factor_, static_cast<unsigned long long>(pacing_totals_[PacingEvent::Scheduled]),
                     static_cast<unsigned long long>(pacing_totals_[PacingEvent::NoPrevious]),
                     static_cast<unsigned long long>(pacing_totals_[PacingEvent::CopyOrSelfSample]),
                     static_cast<unsigned long long>(pacing_totals_[PacingEvent::TooFast] + pacing_totals_[PacingEvent::LongGap]),
                     static_cast<unsigned long long>(pacing_totals_[PacingEvent::EmptyTape]),
                     static_cast<unsigned long long>(pacing_totals_[PacingEvent::ChangedSprites]),
                     log_time_ == std::chrono::steady_clock::time_point{}
                         ? 0.0
                         : static_cast<double>(shown_ - log_shown_) /
                               std::chrono::duration<double>(now - log_time_).count());
        gpu_clock_.report(std::chrono::duration<double>(now - log_time_).count());
        std::fprintf(stderr, "[interp] per flip: %.1f sends to the GPU, %.1f textures made\n", static_cast<double>(submits_) / 120.0, static_cast<double>(uploads_) / 120.0);
        submits_ = uploads_ = 0;
        log_shown_ = shown_;
        log_time_ = now;
        if (window_backend_ != nullptr) std::fprintf(stderr, "[interp] a thread of their own draws the in-between pictures (%d of the last 120 flips), %.1f ms after the flip\n", handed_flips_,
                         handed_flips_ != 0 ? late_us_ / handed_flips_ / 1000.0 : 0.0);
        late_us_ = 0;
        handed_flips_ = 0;
        if (cost_.shows > 0) {
            const double s = static_cast<double>(cost_.shows);
            std::fprintf(stderr, "[interp] each picture put on the window: %.2f ms in total, %.2f ms of it in the buffer swap\n",
                         cost_.show_us / s / 1000.0, cost_.swap_us / s / 1000.0);
        }
        if (cost_.pictures > 0) {
            const double n = static_cast<double>(cost_.pictures);
            std::fprintf(stderr,
                         "[interp] per in-between picture: calc %.2f ms, upload %.2f ms, state %.2f ms, draw calls %.2f ms "
                         "(%.0f batches, %.0f vertices)\n",
                         cost_.calc_us / n / 1000.0, cost_.upload_us / n / 1000.0, cost_.state_us / n / 1000.0,
                         cost_.draw_us / n / 1000.0, static_cast<double>(cost_.batches) / n,
                         static_cast<double>(cost_.vertices) / n);
            cost_ = {};
        }
    }
    return done;
}

// Draws `source` small and blurs it a few times, wider each time, into blur_texture_[0].
void GlBackend::build_blur(GLuint source, float uv_max_x, float uv_max_y) {
    if (blur_fbo_[0] == 0) {
        gl_.GenTextures(2, blur_texture_);
        gl_.GenFramebuffers(2, blur_fbo_);
        for (int i = 0; i < 2; ++i) {
            gl_.BindTexture(GL_TEXTURE_2D, blur_texture_[i]);
            gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kBlurW, kBlurH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            set_texture_params(true, true, true);
            gl_.BindFramebuffer(GL_FRAMEBUFFER, blur_fbo_[i]);
            gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur_texture_[i], 0);
        }
    }
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.Disable(GL_DEPTH_TEST);
    gl_.Disable(GL_BLEND);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.Viewport(0, 0, kBlurW, kBlurH);
    gl_.BindVertexArray(empty_vao_);
    gl_.ActiveTexture(GL_TEXTURE0);

    // The picture itself, shrunk: with the present shader (which flips), so row 0 of the target is the picture's bottom.
    gl_.BindFramebuffer(GL_FRAMEBUFFER, blur_fbo_[0]);
    gl_.UseProgram(present_program_);
    gl_.Uniform1i(present_tex_, 0);
    gl_.Uniform2f(present_uv_max_, uv_max_x, uv_max_y);
    gl_.BindTexture(GL_TEXTURE_2D, source);
    set_texture_params(true, true, true);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    // Blur: horizontal then vertical, three times, each wider than the last. These passes do not flip.
    gl_.UseProgram(blur_program_);
    gl_.Uniform1i(blur_tex_, 0);
    gl_.Uniform2f(blur_uv_off_, 0.0f, 0.0f);
    gl_.Uniform2f(blur_uv_scale_, 1.0f, 1.0f);
    gl_.Uniform1f(blur_dim_, 1.0f);
    const float widths[3] = {1.0f, 2.0f, 4.0f};
    for (const float width : widths) {
        const float steps[2][2] = {{width / kBlurW, 0.0f}, {0.0f, width / kBlurH}};
        for (const auto &step : steps) {
            gl_.BindFramebuffer(GL_FRAMEBUFFER, blur_fbo_[1]);
            gl_.BindTexture(GL_TEXTURE_2D, blur_texture_[0]);
            gl_.Uniform2f(blur_dir_, step[0], step[1]);
            gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            std::swap(blur_texture_[0], blur_texture_[1]); // the result is blur_texture_[0] again
            std::swap(blur_fbo_[0], blur_fbo_[1]);
        }
    }
    blur_source_ = source;
    blur_ready_ = true;
    have_state_ = false;
}

// Fills the window with the blurred picture, cropped (not stretched) to the window's shape, and darkened.
void GlBackend::draw_blurred_background(int window_w, int window_h) {
    gl_.BindFramebuffer(GL_FRAMEBUFFER, window_fbo_);
    gl_.Viewport(0, 0, window_w, window_h);
    gl_.Disable(GL_BLEND);
    gl_.Disable(GL_DEPTH_TEST);
    gl_.UseProgram(blur_program_);
    gl_.Uniform1i(blur_tex_, 0);
    const float picture = 480.0f / 272.0f, window = static_cast<float>(window_w) / static_cast<float>(window_h);
    float off_x = 0.0f, off_y = 0.0f, scale_x = 1.0f, scale_y = 1.0f;
    if (window > picture) { // wider than the picture: crop its top and bottom
        scale_y = picture / window;
        off_y = (1.0f - scale_y) * 0.5f;
    } else {                // taller: crop its sides
        scale_x = window / picture;
        off_x = (1.0f - scale_x) * 0.5f;
    }
    gl_.Uniform2f(blur_uv_off_, off_x, off_y);
    gl_.Uniform2f(blur_uv_scale_, scale_x, scale_y);
    gl_.Uniform2f(blur_dir_, 0.0f, 0.0f);
    gl_.Uniform1f(blur_dim_, 0.55f);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, blur_texture_[0]);
    set_texture_params(true, true, true);
    gl_.BindVertexArray(empty_vao_);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// The player changed the internal resolution: every render target is drawn again at the new size (what was on it is
// scaled, so the picture does not flash), and what was made for the old size is dropped.
void GlBackend::apply_live_scale() {
    const int wanted = std::clamp(live_->scale.exchange(0), 0, 10);
    if (wanted == 0 || wanted == scale_) return;
    settle_window();
    have_state_ = false;
    const int old_scale = scale_;
    for (auto &entry : targets_) {
        RenderTarget &rt = entry.second;
        const GLuint old_fbo = rt.fbo, old_color = rt.color, old_depth = rt.depth;
        const GLsizei old_w = static_cast<GLsizei>(rt.width) * old_scale, old_h = static_cast<GLsizei>(rt.height) * old_scale;
        rt.fbo = 0; // allocate() must not copy from the old one at the old size
        scale_ = wanted;
        allocate(rt, rt.height);
        scale_ = old_scale;
        const GLsizei new_w = static_cast<GLsizei>(rt.width) * wanted, new_h = static_cast<GLsizei>(rt.height) * wanted;
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, old_fbo);
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, rt.fbo);
        gl_.Disable(GL_SCISSOR_TEST);
        gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl_.BlitFramebuffer(0, 0, old_w, old_h, 0, 0, new_w, new_h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        gl_.DeleteFramebuffers(1, &old_fbo);
        gl_.DeleteTextures(1, &old_color);
        gl_.DeleteTextures(1, &old_depth);
    }
    scale_ = wanted;
    for (Slot &slot : slots_) {
        if (slot.fbo != 0) {
            gl_.DeleteFramebuffers(1, &slot.fbo);
            gl_.DeleteTextures(1, &slot.texture);
        }
        slot = Slot{};
    }
    if (scratch_.fbo != 0) {
        gl_.DeleteFramebuffers(1, &scratch_.fbo);
        gl_.DeleteTextures(1, &scratch_.color);
        gl_.DeleteTextures(1, &scratch_.depth);
    }
    scratch_ = RenderTarget{};
    previous_valid_ = false;
    last_texture_ = 0;
    blur_ready_ = false;
    drop_smaa_targets();
    std::fprintf(stderr, "[gl] internal resolution now %dx%d\n", 480 * scale_, 272 * scale_);
}

// The player changed the frame rate: from the next picture on, the game's flips are followed by the new number of
// in-between pictures (or by none).
void GlBackend::apply_live_fps() {
    const int fps = live_->fps.exchange(0);
    if (fps <= 0) return;
    const int factor = std::clamp((fps + 15) / 30, 1, 6);
    picture_rate_.want(factor);
    next_factor_ = 0;
    if (factor == factor_) return;
    set_factor(factor);
    std::fprintf(stderr, "[gl] frame rate now %d fps\n", factor_ * 30);
}

void GlBackend::set_factor(int factor) {
    end_handed_flip();
    if (pacing_.active) show_final(); // its pictures in between draw from what is let go here
    stop_placing();
    factor_ = factor;
    if (interpolate_ == (factor > 1)) return; // the next flip still pairs with this one
    interpolate_ = factor > 1;
    previous_valid_ = false;
    previous_.clear();
}

void GlBackend::draw_overlay() {
    if (overlay_ == nullptr) return;
    {
        std::lock_guard lock(overlay_->mutex);
        if (overlay_->generation != overlay_generation_) {
            overlay_generation_ = overlay_->generation;
            if (overlay_->visible && !overlay_visible_) overlay_shown_at_ = SDL_GetTicks();
            overlay_visible_ = overlay_->visible && overlay_->width > 0;
            if (overlay_visible_) {
                gl_.BindTexture(GL_TEXTURE_2D, overlay_texture_);
                gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
                gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, overlay_->width, overlay_->height, 0, GL_RGBA,
                               GL_UNSIGNED_BYTE, overlay_->pixels.data());
            }
        }
    }
    if (!overlay_visible_) return;
    const float t = static_cast<float>(SDL_GetTicks() - overlay_shown_at_) / 150.0f;
    const float alpha = std::clamp(t, 0.0f, 1.0f);
    draw_over(overlay_texture_, alpha * (2.0f - alpha)); // ease out
}

// The fps counter, white with a black outline as the game's own text, in the window's top right corner: in the black
// bars when there are some, at the same place whatever the game shows.
void GlBackend::draw_fps(int window_w, int window_h) {
    // Of the PSP's 480 x 272: above the figures the game has in that corner (the zenny in its shops), from y 9 down.
    constexpr int kWidth = 44, kHeight = 10;
    constexpr float kSize = 7.5f, kMargin = 4.0f, kTop = 1.5f, kOutline = 0.6f;
    const int value = fps_.value();
    const float scale = std::min(static_cast<float>(window_w) / 480.0f, static_cast<float>(window_h) / 272.0f);
    if (value < 0 || scale <= 0.0f) return;
    if (value != fps_drawn_ || scale != fps_scale_) {
        if (!fps_painter_) fps_painter_ = std::make_unique<overlay::Painter>(live_->font_folder);
        fps_drawn_ = value;
        fps_scale_ = scale;
        fps_w_ = static_cast<int>(std::ceil(kWidth * scale));
        fps_h_ = static_cast<int>(std::ceil(kHeight * scale));
        overlay::Painter &p = *fps_painter_;
        const std::string text = std::to_string(value) + " FPS";
        p.begin(fps_pixels_, fps_w_, fps_h_, scale);
        const float x = kWidth - kMargin - p.measure(text, kSize, true), y = kTop + kSize * 0.75f;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (dx != 0 || dy != 0)
                    p.text(x + static_cast<float>(dx) * kOutline, y + static_cast<float>(dy) * kOutline, text, kSize, overlay::kBlack, 0.8f, true);
        p.text(x, y, text, kSize, overlay::kWhite, 1.0f, true);
        p.end();
        gl_.ActiveTexture(GL_TEXTURE0);
        gl_.BindTexture(GL_TEXTURE_2D, fps_texture_);
        gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fps_w_, fps_h_, 0, GL_RGBA, GL_UNSIGNED_BYTE, fps_pixels_.data());
    }
    gl_.Viewport(window_w - fps_w_, window_h - fps_h_, fps_w_, fps_h_);
    draw_over(fps_texture_, 1.0f);
}

// Blends a picture (premultiplied) over the window, filling the viewport.
void GlBackend::draw_over(GLuint texture, float alpha) {
    gl_.Disable(GL_DEPTH_TEST);
    gl_.Enable(GL_BLEND);
    gl_.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    gl_.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl_.UseProgram(overlay_program_);
    gl_.Uniform1i(overlay_tex_, 0);
    gl_.Uniform1f(overlay_alpha_, alpha);
    gl_.Uniform2f(overlay_uv_max_, 1.0f, 1.0f);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, texture);
    set_texture_params(true, true, true);
    gl_.BindVertexArray(empty_vao_);
    gl_.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl_.Disable(GL_BLEND);
}

void GlBackend::dump_window(int w, int h) {
    static const char *folder = std::getenv("MHF_GL_DUMP");
    static const unsigned long every = [] {
        const char *v = std::getenv("MHF_GL_DUMP_EVERY");
        return v != nullptr ? std::max(1ul, std::strtoul(v, nullptr, 10)) : 60ul;
    }();
    static const unsigned long from = [] {
        const char *v = std::getenv("MHF_GL_DUMP_FROM"); // first presented frame to dump
        return v != nullptr ? std::strtoul(v, nullptr, 10) : 0ul;
    }();
    if (folder == nullptr || w <= 0 || h <= 0 || shown_ < from || shown_ % every != 0) return;
    if (std::error_code ec; !std::filesystem::is_directory(folder, ec)) return; // made and removed to say when
    gl_.PixelStorei(GL_PACK_ALIGNMENT, 1);
#if defined(MHF_GLES)
    // Read as RGBA, the one format OpenGL ES must give back, and written without the alpha.
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * h * 4u);
    gl_.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgb.data());
    for (std::size_t i = 0, n = static_cast<std::size_t>(w) * h; i < n; ++i) {
        rgb[i * 3u] = rgb[i * 4u];
        rgb[i * 3u + 1u] = rgb[i * 4u + 1u];
        rgb[i * 3u + 2u] = rgb[i * 4u + 2u];
    }
#else
    // As RGB directly: the interpolation test dumps every picture, and a conversion here slows it under sanitizers.
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * h * 3u);
    gl_.ReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
#endif
    char path[1024];
    std::snprintf(path, sizeof path, "%s/gl_%06llu.ppm", folder, static_cast<unsigned long long>(shown_));
    if (std::FILE *f = std::fopen(path, "wb")) {
        std::fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; --y) std::fwrite(rgb.data() + static_cast<std::size_t>(y) * w * 3u, 1, static_cast<std::size_t>(w) * 3u, f);
        std::fclose(f);
    }
}

} // namespace

std::unique_ptr<gpu::Backend> make_gl_backend(SDL_Window *window, int scale, psprecomp::GuestMemory &memory,
                                              TextureFilter texture_filter, OverlayImage *overlay, int target_fps,
                                              LiveSettings *live) {
    if (const char *v = std::getenv("MHF_FPS")) target_fps = std::atoi(v); // testing aid
    // The game flips at 30 fps: the output rate is a whole multiple of it, from 1x (as the game) to 6x (180 fps).
    const int factor = std::clamp((target_fps + 15) / 30, 1, 6);
    auto backend = std::make_unique<GlBackend>(window, scale, memory, texture_filter, overlay, factor, live);
    if (!backend->init()) return nullptr;
    return backend;
}

} // namespace mhf::psp
