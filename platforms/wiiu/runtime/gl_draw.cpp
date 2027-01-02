// Draws what GX2 was asked for with OpenGL 4.5.
//
// A picture the game draws to lives in a texture found by its address in the game's memory; one it only reads is decoded
// from that memory, again when the game says it wrote there.
#include <SDL3/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL_opengl.h>
#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <stdexcept>
#include <unordered_map>

#include "../../../games/mh3u_wiiu/hud_size.hpp"
#include "between.hpp"
#include "graphics.hpp"
#include "guest.hpp"
#include "host/cores.hpp"
#include "play_host.hpp"
#include "side_context.hpp"
#include "texture_blocks.hpp"

// All that is used is asked for by name: no library of the system's is linked for it.
#define GL_FUNCTIONS(X)                                                                                                                                                         \
    X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri) X(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf) X(PFNGLSAMPLERPARAMETERFVPROC, glSamplerParameterfv)                  \
    X(PFNGLBINDSAMPLERPROC, glBindSampler) X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) X(PFNGLCOPYIMAGESUBDATAPROC, glCopyImageSubData)                                      \
    X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) X(PFNGLCOMPILESHADERPROC, glCompileShader)                                                \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) X(PFNGLGETATTACHEDSHADERSPROC, glGetAttachedShaders)                            \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLUNIFORM2FPROC, glUniform2f)   \
    X(PFNGLBINDBUFFERRANGEPROC, glBindBufferRange) X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase) X(PFNGLBINDBUFFERPROC, glBindBuffer)                                            \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) X(PFNGLDRAWARRAYSINSTANCEDPROC, glDrawArraysInstanced)                                                                       \
    X(PFNGLDRAWELEMENTSINSTANCEDBASEVERTEXPROC, glDrawElementsInstancedBaseVertex) X(PFNGLBLENDFUNCSEPARATEIPROC, glBlendFuncSeparatei)                                         \
    X(PFNGLBLENDEQUATIONSEPARATEIPROC, glBlendEquationSeparatei) X(PFNGLBLENDCOLORPROC, glBlendColor) X(PFNGLENABLEIPROC, glEnablei)                                            \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers) X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) X(PFNGLDISABLEIPROC, glDisablei) X(PFNGLCOLORMASKIPROC, glColorMaski)       \
    X(PFNGLSTENCILFUNCSEPARATEPROC, glStencilFuncSeparate) X(PFNGLSTENCILOPSEPARATEPROC, glStencilOpSeparate) X(PFNGLSTENCILMASKSEPARATEPROC, glStencilMaskSeparate)            \
    X(PFNGLDEPTHRANGEFPROC, glDepthRangef) X(PFNGLFENCESYNCPROC, glFenceSync) X(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync) X(PFNGLDELETESYNCPROC, glDeleteSync)                 \
    X(PFNGLUNIFORM4FPROC, glUniform4f) X(PFNGLUNIFORM1FPROC, glUniform1f) X(PFNGLDELETESHADERPROC, glDeleteShader) X(decltype(&::glBindTexture), glBindTexture)                 \
    X(decltype(&::glBlendFunc), glBlendFunc) X(decltype(&::glColorMask), glColorMask) X(decltype(&::glCullFace), glCullFace) X(decltype(&::glDeleteTextures), glDeleteTextures) \
    X(decltype(&::glDepthFunc), glDepthFunc) X(decltype(&::glDepthMask), glDepthMask) X(decltype(&::glDisable), glDisable) X(decltype(&::glDrawArrays), glDrawArrays)           \
    X(decltype(&::glEnable), glEnable) X(decltype(&::glFlush), glFlush) X(decltype(&::glFrontFace), glFrontFace) X(decltype(&::glGenTextures), glGenTextures)                   \
    X(decltype(&::glGetError), glGetError) X(decltype(&::glGetString), glGetString) X(decltype(&::glGetTexLevelParameteriv), glGetTexLevelParameteriv)                          \
    X(decltype(&::glPixelStorei), glPixelStorei) X(decltype(&::glPolygonOffset), glPolygonOffset) X(decltype(&::glReadPixels), glReadPixels)                                    \
    X(decltype(&::glScissor), glScissor) X(decltype(&::glViewport), glViewport)
// Those OpenGL ES lacks: gl_es.hpp makes most of them of others.
#define GL_DESKTOP_FUNCTIONS(X)                                                                                                                                      \
    X(PFNGLCREATETEXTURESPROC, glCreateTextures) X(PFNGLTEXTURESTORAGE3DPROC, glTextureStorage3D) X(PFNGLTEXTURESTORAGE2DPROC, glTextureStorage2D)                   \
    X(PFNGLTEXTURESUBIMAGE2DPROC, glTextureSubImage2D) X(PFNGLTEXTURESUBIMAGE3DPROC, glTextureSubImage3D)                                                            \
    X(PFNGLCOMPRESSEDTEXTURESUBIMAGE2DPROC, glCompressedTextureSubImage2D) X(PFNGLCOMPRESSEDTEXTURESUBIMAGE3DPROC, glCompressedTextureSubImage3D)                    \
    X(PFNGLTEXTUREVIEWPROC, glTextureView) X(PFNGLTEXTUREPARAMETERIPROC, glTextureParameteri) X(PFNGLTEXTUREPARAMETERIVPROC, glTextureParameteriv)                   \
    X(PFNGLBINDTEXTUREUNITPROC, glBindTextureUnit) X(PFNGLCREATESAMPLERSPROC, glCreateSamplers) X(PFNGLTEXTUREBARRIERPROC, glTextureBarrier)                         \
    X(PFNGLCREATEFRAMEBUFFERSPROC, glCreateFramebuffers) X(PFNGLNAMEDFRAMEBUFFERTEXTURELAYERPROC, glNamedFramebufferTextureLayer)                                    \
    X(PFNGLNAMEDFRAMEBUFFERDRAWBUFFERSPROC, glNamedFramebufferDrawBuffers) X(PFNGLBLITNAMEDFRAMEBUFFERPROC, glBlitNamedFramebuffer)                                  \
    X(PFNGLNAMEDFRAMEBUFFERTEXTUREPROC, glNamedFramebufferTexture) X(PFNGLCLEARNAMEDFRAMEBUFFERFVPROC, glClearNamedFramebufferfv)                                    \
    X(PFNGLCLEARNAMEDFRAMEBUFFERFIPROC, glClearNamedFramebufferfi) X(PFNGLCLEARNAMEDFRAMEBUFFERIVPROC, glClearNamedFramebufferiv)                                    \
    X(PFNGLCHECKNAMEDFRAMEBUFFERSTATUSPROC, glCheckNamedFramebufferStatus) X(PFNGLUNIFORM1IVPROC, glUniform1iv) X(PFNGLCREATEBUFFERSPROC, glCreateBuffers)           \
    X(PFNGLNAMEDBUFFERSTORAGEPROC, glNamedBufferStorage) X(PFNGLMAPNAMEDBUFFERRANGEPROC, glMapNamedBufferRange) X(PFNGLCREATEVERTEXARRAYSPROC, glCreateVertexArrays) \
    X(PFNGLCLIPCONTROLPROC, glClipControl) X(PFNGLVIEWPORTINDEXEDFPROC, glViewportIndexedf) X(PFNGLPRIMITIVERESTARTINDEXPROC, glPrimitiveRestartIndex)               \
    X(PFNGLNAMEDFRAMEBUFFERREADBUFFERPROC, glNamedFramebufferReadBuffer)

namespace mhf::wiiu {
namespace {
#define DECLARE(type, name) type name = nullptr;
GL_FUNCTIONS(DECLARE)
#if !defined(MHF_GLES)
GL_DESKTOP_FUNCTIONS(DECLARE)
#endif
#undef DECLARE
#if defined(MHF_GLES)
constexpr bool kES = true;
#include "gl_es.hpp"
#else
constexpr bool kES = false;
#endif

SDL_Window* window = nullptr;
SDL_GLContext context = nullptr;
GLuint vertex_array = 0;
int draws = 0, frame_number = 0;
uint32_t pass = 0;  // over the picture's draws: one, and one for each picture between it and the one before
bool dump_next = false, list_next = false, listed = false;
int hidden_from = 0, hidden_to = 0;
uint64_t hidden_program = 0;  // the first eight digits of a program's name

struct Format {
    GLenum internal = 0, format = 0, type = 0;
    bool depth = false;
    int blocks = 0;  // 1 to 5: the game's blocks, which this driver does not read, made into pixels
};
#if defined(MHF_GLES)
// The blocks of desktop cards where the driver has them, and else what takes their place.
Format blocks_of(uint32_t f) {
    const int kind = static_cast<int>(f & 63) - 0x30;
    if (kind <= 3 ? es.s3tc : es.rgtc) return {};
    if (kind == 4) return {f & 0x200 ? GLenum{GL_R8_SNORM} : GLenum{GL_R8}, GL_RED, f & 0x200 ? GLenum{GL_BYTE} : GLenum{GL_UNSIGNED_BYTE}, false, 4};
    if (kind == 5) return {f & 0x200 ? GLenum{GL_RG8_SNORM} : GLenum{GL_RG8}, GL_RG, f & 0x200 ? GLenum{GL_BYTE} : GLenum{GL_UNSIGNED_BYTE}, false, 5};
    return {f & 0x400 ? GLenum{GL_SRGB8_ALPHA8} : GLenum{GL_RGBA8}, GL_RGBA, GL_UNSIGNED_BYTE, false, kind};
}
// Small colours the other way round, as ES takes them.
void turn_colours(std::vector<uint8_t>& pixels, GLenum type) {
    for (size_t i = 0; i + 1 < pixels.size(); i += 2) {
        uint16_t v;
        std::memcpy(&v, &pixels[i], 2);
        if (type == GL_UNSIGNED_SHORT_5_6_5) v = static_cast<uint16_t>(v << 11 | (v & 0x7e0) | v >> 11);
        else if (type == GL_UNSIGNED_SHORT_5_5_5_1) v = static_cast<uint16_t>((v & 31) << 11 | (v >> 5 & 31) << 6 | (v >> 10 & 31) << 1 | v >> 15);
        else v = static_cast<uint16_t>((v & 15) << 12 | (v & 0xf0) << 4 | (v >> 4 & 0xf0) | v >> 12);
        std::memcpy(&pixels[i], &v, 2);
    }
}
constexpr GLenum k565 = GL_UNSIGNED_SHORT_5_6_5, k5551 = GL_UNSIGNED_SHORT_5_5_5_1, k4444 = GL_UNSIGNED_SHORT_4_4_4_4;
#else
constexpr GLenum k565 = GL_UNSIGNED_SHORT_5_6_5_REV, k5551 = GL_UNSIGNED_SHORT_1_5_5_5_REV, k4444 = GL_UNSIGNED_SHORT_4_4_4_4_REV;
#endif
Format format_of(uint32_t f, bool depth) {
    if (depth) {
        if ((f & 63) == 0x11) return {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, true};
        if ((f & 63) == 0x1c) return {GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, true};
        if ((f & 63) == 5) return {GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, true};
        return {GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, true};
    }
#if defined(MHF_GLES)
    if (is_block_format(f))
        if (const Format own = blocks_of(f); own.blocks) return own;
#endif
    switch (f) {
    case 0x001: return {GL_R8, GL_RED, GL_UNSIGNED_BYTE};
    case 0x201: return {GL_R8_SNORM, GL_RED, GL_BYTE};
    case 0x007: return {GL_RG8, GL_RG, GL_UNSIGNED_BYTE};
    case 0x207: return {GL_RG8_SNORM, GL_RG, GL_BYTE};
    case 0x005: return {GL_R16, GL_RED, GL_UNSIGNED_SHORT};
    case 0x806: return {GL_R16F, GL_RED, GL_HALF_FLOAT};
    case 0x008: return {GL_RGB565, GL_RGB, k565};
    case 0x00a: return {GL_RGB5_A1, GL_RGBA, k5551};
    case 0x00b: return {GL_RGBA4, GL_RGBA, k4444};
    case 0x00f: return {GL_RG16, GL_RG, GL_UNSIGNED_SHORT};
    case 0x810: return {GL_RG16F, GL_RG, GL_HALF_FLOAT};
    case 0x80e: return {GL_R32F, GL_RED, GL_FLOAT};
    case 0x816: return {GL_R11F_G11F_B10F, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV};
    case 0x019: return {GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV};
    case 0x01a: return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
    case 0x21a: return {GL_RGBA8_SNORM, GL_RGBA, GL_BYTE};
    case 0x41a: return {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE};
    case 0x81e: return {GL_RG32F, GL_RG, GL_FLOAT};
    case 0x01f: return {GL_RGBA16, GL_RGBA, GL_UNSIGNED_SHORT};
    case 0x21f: return {GL_RGBA16_SNORM, GL_RGBA, GL_SHORT};
    case 0x820: case 0x81f: return {GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT};
    case 0x823: return {GL_RGBA32F, GL_RGBA, GL_FLOAT};
    case 0x031: return {GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 0, 0};
    case 0x431: return {GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT, 0, 0};
    case 0x032: return {GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, 0, 0};
    case 0x432: return {GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT, 0, 0};
    case 0x033: return {GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, 0, 0};
    case 0x433: return {GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT, 0, 0};
    case 0x034: return {GL_COMPRESSED_RED_RGTC1, 0, 0};
    case 0x234: return {GL_COMPRESSED_SIGNED_RED_RGTC1, 0, 0};
    case 0x035: return {GL_COMPRESSED_RG_RGTC2, 0, 0};
    case 0x235: return {GL_COMPRESSED_SIGNED_RG_RGTC2, 0, 0};
    default: break;
    }
    static std::map<uint32_t, bool> said;
    if (!said[f]) std::printf("a picture format not made yet: %03x\n", f), said[f] = true;
    return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
}

// Targets ---------------------------------------------------------------------------------------------------------------
struct Target {
    GLuint texture = 0;
    uint32_t width = 0, height = 0, slices = 1, format = 0;
    Format gl;
    GLenum kind = GL_TEXTURE_2D_ARRAY;
    struct View {
        GLuint texture = 0;
        uint32_t version = 0;
    };
    std::map<uint32_t, View> views;  // by kind and swizzle
    uint32_t version = 1;            // changes when something is drawn there
    uint64_t written = 0;            // and when, counting all that is drawn
    uint32_t swizzle = 0;            // how the texture itself is read (ES)
    int left = 0;                      // the picture in which another surface took its place
};
std::unordered_map<uint32_t, Target> targets;
void wrote(Target& t) {
    static uint64_t writes = 0;
    ++t.version, t.written = ++writes;
}
// The game uses one piece of memory for several surfaces in every picture. Those not in use wait here for their turn.
std::unordered_multimap<uint32_t, Target> waiting;
void set_aside(uint32_t image, Target& t) {
    if (t.texture) t.left = frame_number, waiting.emplace(image, std::move(t));
    t = {};
}
std::map<std::array<uint64_t, 9>, GLuint> framebuffers;

Target& target_for(const Surface& s, bool depth) {
    Target& t = targets[s.image];
    const uint32_t slices = std::max(s.depth, 1u);
    if (t.texture && t.width == s.width && t.height == s.height && t.slices >= slices && t.format == s.format && t.gl.depth == depth) return t;
    set_aside(s.image, t);
    for (auto [i, end] = waiting.equal_range(s.image); i != end; ++i) {
        const Target& w = i->second;
        if (w.width != s.width || w.height != s.height || w.slices < slices || w.format != s.format || w.gl.depth != depth) continue;
        t = std::move(i->second), waiting.erase(i);
        return t;
    }
    t.width = s.width, t.height = s.height, t.slices = slices, t.format = s.format, t.gl = format_of(s.format, depth);
    // ES cannot count on seeing an array's one slice as a picture, so there it is one.
    if (kES && slices == 1) t.kind = GL_TEXTURE_2D;
    glCreateTextures(t.kind, 1, &t.texture);
    if (t.kind == GL_TEXTURE_2D) glTextureStorage2D(t.texture, 1, t.gl.internal, static_cast<GLsizei>(s.width), static_cast<GLsizei>(s.height));
    else glTextureStorage3D(t.texture, 1, t.gl.internal, static_cast<GLsizei>(s.width), static_cast<GLsizei>(s.height), static_cast<GLsizei>(slices));
    if (options.graphics) std::printf("target %08x: %ux%ux%u format %03x\n", s.image, s.width, s.height, slices, s.format);
    return t;
}

GLuint framebuffer(const std::array<uint64_t, 9>& key) {  // texture | slice << 32; the ninth is the depth
    GLuint& f = framebuffers[key];
    if (f) return f;
    glCreateFramebuffers(1, &f);
    GLenum buffers[8];
    for (int i = 0; i < 8; ++i) {
        buffers[i] = key[i] ? GL_COLOR_ATTACHMENT0 + i : GL_NONE;
        if (key[i]) glNamedFramebufferTextureLayer(f, GL_COLOR_ATTACHMENT0 + i, static_cast<GLuint>(key[i]), 0, static_cast<GLint>(key[i] >> 32));
    }
    if (key[8]) {
        GLint internal = 0;
#if defined(MHF_GLES)
        const GLenum kind = edit(static_cast<GLuint>(key[8]));
#else
        constexpr GLenum kind = GL_TEXTURE_2D_ARRAY;
        glBindTexture(kind, static_cast<GLuint>(key[8]));
#endif
        glGetTexLevelParameteriv(kind, 0, GL_TEXTURE_INTERNAL_FORMAT, &internal);
        const bool stencil = internal == GL_DEPTH24_STENCIL8 || internal == GL_DEPTH32F_STENCIL8;
        glNamedFramebufferTextureLayer(f, stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, static_cast<GLuint>(key[8]), 0, static_cast<GLint>(key[8] >> 32));
    }
    glNamedFramebufferDrawBuffers(f, 8, buffers);
    glNamedFramebufferReadBuffer(f, key[0] ? GL_COLOR_ATTACHMENT0 : GL_NONE);
    const GLenum status = glCheckNamedFramebufferStatus(f, GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) std::printf("a framebuffer that does not fit together: %04x\n", status);
    return f;
}
GLuint framebuffer_of(const Target& t, uint32_t slice) {
    std::array<uint64_t, 9> key{};
    key[t.gl.depth ? 8 : 0] = t.texture | static_cast<uint64_t>(slice) << 32;
    return framebuffer(key);
}

// Textures --------------------------------------------------------------------------------------------------------------
void set_swizzle(GLuint texture, uint32_t components) {
    static const GLint names[] = {GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA, GL_ZERO, GL_ONE, GL_ZERO, GL_ZERO};
    const GLint v[4] = {names[components >> 24 & 7], names[components >> 16 & 7], names[components >> 8 & 7], names[components & 7]};
    glTextureParameteriv(texture, GL_TEXTURE_SWIZZLE_RGBA, v);
}
struct Decoded {
    int used = 0;
    GLuint texture = 0;
    uint32_t version = 0;
    uint64_t hash = 0;
};
std::unordered_map<uint64_t, Decoded> decoded;
std::vector<uint8_t> scratch;

GLenum kind_of(const Surface& s) {
    switch (s.dimension) {
    case 2: return GL_TEXTURE_3D;
    case 3: return GL_TEXTURE_CUBE_MAP;
    case 5: return GL_TEXTURE_2D_ARRAY;
    default: return GL_TEXTURE_2D;
    }
}
Dimension dimension_of(const Surface& s) { return s.dimension == 2 ? Dimension::Volume : s.dimension == 3 ? Dimension::Cube : s.dimension == 5 ? Dimension::Array : Dimension::Flat; }

void upload(GLuint texture, const Texture& t, const Format& f, GLenum kind) {
    const uint32_t bits = format_bits(t.format), levels = std::max(t.levels, 1u);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (uint32_t level = 0; level < levels; ++level) {
        const SurfaceShape shape = surface_shape(t.format, t.tile_mode, t.width, std::max(t.height, 1u), std::max(t.depth, 1u), level, t.dimension == 2);
        const uint32_t width = std::max(t.width >> level, 1u), height = std::max(t.height >> level, 1u), slices = t.dimension == 2 ? std::max(t.depth >> level, 1u) : std::max(t.depth, 1u);
        const uint32_t columns = is_block_format(t.format) ? (width + 3) / 4 : width, rows = is_block_format(t.format) ? (height + 3) / 4 : height;
        const uint32_t from = level == 0 ? t.image : t.mipmaps + (level > 1 ? t.mip_offset[level - 1] : 0);
        if (!from || (level && !t.mipmaps)) break;
        SurfaceShape own = shape;
        if (level == 0 && t.pitch) own.pitch = t.pitch;
        const uint32_t swizzle = level && level >= (t.swizzle >> 16) ? 0 : t.swizzle;
        for (uint32_t slice = 0; slice < slices; ++slice) {
            scratch.resize(static_cast<size_t>(columns) * rows * bits / 8);
            untile(P(from), scratch.data(), own, bits, swizzle, slice, columns, rows, t.use & 4);
            if (f.blocks) {
                static std::vector<uint8_t> blocks;
                blocks.swap(scratch), scratch.resize(static_cast<size_t>(width) * height * (f.blocks <= 3 ? 4 : f.blocks == 4 ? 1 : 2));
                decode_blocks(f.blocks, t.format & 0x200, blocks.data(), scratch.data(), width, height);
            }
#if defined(MHF_GLES)
            if (f.type == k565 || f.type == k5551 || f.type == k4444) turn_colours(scratch, f.type);
#endif
            const GLsizei w = static_cast<GLsizei>(width), h = static_cast<GLsizei>(height), n = static_cast<GLsizei>(scratch.size());
            const GLint l = static_cast<GLint>(level), z = static_cast<GLint>(slice);
            if (kind == GL_TEXTURE_2D) {
                if (f.format) glTextureSubImage2D(texture, l, 0, 0, w, h, f.format, f.type, scratch.data());
                else glCompressedTextureSubImage2D(texture, l, 0, 0, w, h, f.internal, n, scratch.data());
            } else if (f.format) glTextureSubImage3D(texture, l, 0, 0, z, w, h, 1, f.format, f.type, scratch.data());
            else glCompressedTextureSubImage3D(texture, l, 0, 0, z, w, h, 1, f.internal, n, scratch.data());
        }
    }
}

// `drawn_to`: it is one of the pictures being drawn to at the same time.
GLuint texture_for(const Texture& t, [[maybe_unused]] bool drawn_to) {
    if (!t.image) return 0;
    const GLenum kind = kind_of(t);
    if (const auto found = targets.find(t.image); found != targets.end() && found->second.width == t.width && found->second.height == t.height) {
        Target& target = found->second;
        const uint32_t key = (t.components & 7) | (t.components >> 8 & 7) << 3 | (t.components >> 16 & 7) << 6 | (t.components >> 24 & 7) << 9 | t.first_slice << 12 | (kind == GL_TEXTURE_2D ? 0u : kind == GL_TEXTURE_CUBE_MAP ? 1u : 2u) << 24;
        const GLuint first = kind == GL_TEXTURE_2D ? std::min(t.first_slice, target.slices - 1) : 0, count = std::min(kind == GL_TEXTURE_2D ? 1 : kind == GL_TEXTURE_CUBE_MAP ? 6 : target.slices, target.slices);
        Format own = target.gl.depth ? target.gl : format_of(t.format, false);
        if (format_bits(t.format) != format_bits(target.format)) own = target.gl;
        const GLenum seen_as = kind == GL_TEXTURE_3D ? GL_TEXTURE_2D_ARRAY : kind;
        if (kES && !drawn_to && seen_as == target.kind && own.internal == target.gl.internal) {  // as it is
            if (target.swizzle != (t.components | 0x80000000)) target.swizzle = t.components | 0x80000000, set_swizzle(target.texture, t.components);
            return target.texture;
        }
        Target::View& view = target.views[key];
        if (!kES) {
            if (view.texture) return view.texture;
#if !defined(MHF_GLES)
            glGenTextures(1, &view.texture), glTextureView(view.texture, seen_as, target.texture, own.internal, 0, 1, first, count);
#endif
            set_swizzle(view.texture, t.components);
            return view.texture;
        }
        // ES: a copy, made again when the picture has changed.
        const GLsizei w = static_cast<GLsizei>(target.width), h = static_cast<GLsizei>(target.height);
        if (!view.texture) {
            glCreateTextures(seen_as, 1, &view.texture);
            if (seen_as == GL_TEXTURE_2D_ARRAY) glTextureStorage3D(view.texture, 1, own.internal, w, h, static_cast<GLsizei>(count));
            else glTextureStorage2D(view.texture, 1, own.internal, w, h);
            set_swizzle(view.texture, t.components);
        }
        if (view.version != target.version) {
            view.version = target.version;
            for (GLuint i = 0; i < count; ++i) glCopyImageSubData(target.texture, target.kind, 0, 0, 0, static_cast<GLint>(first + i), view.texture, seen_as, 0, 0, 0, static_cast<GLint>(i), w, h, 1);
        }
        return view.texture;
    }
    const uint64_t key = XXH3_64bits(static_cast<const Surface*>(&t), sizeof(Surface)) ^ t.components * 0x9e3779b97f4a7c15ull;
    Decoded& d = decoded[key];
    d.used = frame_number;
    const uint32_t version = memory_version(t.image, t.image_size) + (t.mip_size ? memory_version(t.mipmaps, t.mip_size) : 0);
    if (d.texture && d.version == version) return d.texture;
    const uint64_t hash = XXH3_64bits_withSeed(P(t.image), t.image_size, t.mip_size && t.mipmaps ? XXH3_64bits(P(t.mipmaps), t.mip_size) : 0);
    d.version = version;
    if (d.texture && d.hash == hash) return d.texture;
    d.hash = hash;
    const Timed timed(Spent::Textures);
    const Format f = format_of(t.format, false);
    if (!d.texture) {
        glCreateTextures(kind, 1, &d.texture);
        const GLsizei levels = static_cast<GLsizei>(std::min(std::max(t.levels, 1u), static_cast<uint32_t>(std::bit_width(std::max({t.width, t.height, 1u})))));
        if (kind == GL_TEXTURE_2D || kind == GL_TEXTURE_CUBE_MAP) glTextureStorage2D(d.texture, levels, f.internal, static_cast<GLsizei>(t.width), static_cast<GLsizei>(std::max(t.height, 1u)));
        else glTextureStorage3D(d.texture, levels, f.internal, static_cast<GLsizei>(t.width), static_cast<GLsizei>(t.height), static_cast<GLsizei>(std::max(t.depth, 1u)));
        set_swizzle(d.texture, t.components);
        if (options.graphics) std::printf("texture %08x: %ux%ux%u levels %u format %03x tiles %u pitch %u swizzle %x\n", t.image, t.width, t.height, t.depth, t.levels, t.format, t.tile_mode, t.pitch, t.swizzle);
    }
    upload(d.texture, t, f, kind);
    return d.texture;
}

// `rough`: ES does not smooth this kind of texture, and gives black when asked to.
GLuint sampler_for(const Sampler& s, bool compares, bool rough) {
    static std::map<std::array<uint32_t, 4>, GLuint> all;
    GLuint& g = all[{s.word, s.lod | (compares ? 0x8000u : 0), std::bit_cast<uint32_t>(s.bias), rough}];
    if (g) return g;
    glCreateSamplers(1, &g);
#if defined(MHF_GLES)
    static const GLint mirror = es.mirror_clamp ? GL_MIRROR_CLAMP_TO_EDGE : GL_MIRRORED_REPEAT;
#else
    constexpr GLint mirror = GL_MIRROR_CLAMP_TO_EDGE;
#endif
    static const GLint clamps[] = {GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, mirror, GL_CLAMP_TO_BORDER, mirror, GL_CLAMP_TO_BORDER, mirror};
    glSamplerParameteri(g, GL_TEXTURE_WRAP_S, clamps[s.word & 7]), glSamplerParameteri(g, GL_TEXTURE_WRAP_T, clamps[s.word >> 3 & 7]), glSamplerParameteri(g, GL_TEXTURE_WRAP_R, clamps[s.word >> 6 & 7]);
    const uint32_t mip = s.word >> 13 & 3;
    const bool smooth = s.word >> 11 & 3 && !rough;
    glSamplerParameteri(g, GL_TEXTURE_MAG_FILTER, s.word >> 9 & 3 && !rough ? GL_LINEAR : GL_NEAREST);
    glSamplerParameteri(g, GL_TEXTURE_MIN_FILTER, mip == 0 ? (smooth ? GL_LINEAR : GL_NEAREST) : mip == 1 ? (smooth ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST) : (smooth ? GL_LINEAR_MIPMAP_LINEAR : rough ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_LINEAR));
    glSamplerParameterf(g, GL_TEXTURE_MIN_LOD, static_cast<float>(s.lod & 0x7fff) / 256.0f), glSamplerParameterf(g, GL_TEXTURE_MAX_LOD, static_cast<float>(s.lod >> 16) / 256.0f);
#if defined(MHF_GLES)
    if (es.anisotropy)
#else
    glSamplerParameterf(g, GL_TEXTURE_LOD_BIAS, s.bias);
#endif
        glSamplerParameterf(g, GL_TEXTURE_MAX_ANISOTROPY_EXT, static_cast<float>(1 << (s.word >> 18 & 7)));
    static const float borders[4][4] = {{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1, 1}, {0, 0, 0, 0}};
    glSamplerParameterfv(g, GL_TEXTURE_BORDER_COLOR, borders[s.word >> 16 & 3]);
    if (compares) glSamplerParameteri(g, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE), glSamplerParameteri(g, GL_TEXTURE_COMPARE_FUNC, GL_NEVER + (s.word >> 21 & 7));
    return g;
}

bool is_rough([[maybe_unused]] const Texture& t, [[maybe_unused]] bool compares) {
#if defined(MHF_GLES)
    const auto found = targets.find(t.image);
    const Format f = found != targets.end() ? found->second.gl : format_of(t.format, false);
    if (f.depth) return !compares;
    if (f.internal == GL_R32F || f.internal == GL_RG32F || f.internal == GL_RGBA32F) return !es.float_linear;
#endif
    return false;
}

GLuint stream = 0;  // see kStream

// Shaders ---------------------------------------------------------------------------------------------------------------
struct Program {
    GLuint name = 0;
    uint32_t textures = 0, shadows = 0, vertex_blocks = 0, pixel_blocks = 0, geometry_blocks = 0, buffers = 0, by_vertex = 0, by_instance = 0;
    bool writes_depth = false, making = false, bones = false;
    uint64_t key = 0;
    uint32_t reach[16]{};  // how far into a vertex of each buffer its numbers go
    GLuint shape = 0;     // ES: the vertex array with its attributes
    mutable float bias[18]{};  // ES: what the shader was last told
    std::atomic<bool> made{false};  // by the maker
};
std::unordered_map<uint64_t, Program> programs;
struct Code {
    uint32_t version = 0;
    uint64_t hash = 0;
    std::vector<uint32_t> words;
};
std::unordered_map<uint64_t, Code> codes;
const Code& code_at(uint32_t address, uint32_t size) {
    Code& c = codes[static_cast<uint64_t>(address) << 32 | size];
    const uint32_t version = memory_version(address, size) + 1;
    if (c.version == version) return c;
    c.version = version, c.hash = XXH3_64bits(P(address), size), c.words.resize(size / 4);
    std::memcpy(c.words.data(), P(address), size / 4 * 4);  // the chip's own order in memory
    return c;
}

// Makes the programs on a thread of its own, where the driver has no way to do so in the background: many phones.
class Maker {
public:
    bool on() const { return thread_.joinable(); }
    void start(SideContext context) {
        thread_ = std::thread([this, context]() mutable { run(context); });
    }
    void stop() {
        if (!on()) return;
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_all(), thread_.join();
    }
    void add(Program& p) {
        glFlush();  // its shaders' text has to be there for the other context
        {
            const std::lock_guard lock(mutex_);
            waiting_.push_back(&p);
        }
        changed_.notify_all();
    }
    void wait(Program& p) {
        std::unique_lock lock(mutex_);
        if (const auto at = std::ranges::find(waiting_, &p); at != waiting_.end()) waiting_.erase(at), waiting_.push_front(&p);
        changed_.wait(lock, [&] { return p.made.load() || stopping_; });
    }
    ~Maker() { stop(); }

private:
    void run(SideContext& context) {
        if (!context.use()) std::printf("the programs' own context does not work\n");
        for (std::unique_lock lock(mutex_);;) {
            changed_.wait(lock, [this] { return stopping_ || !waiting_.empty(); });
            if (stopping_) break;
            Program& p = *waiting_.front();
            waiting_.pop_front(), lock.unlock();
            GLuint shaders[3]{};
            GLsizei count = 0;
            GLint ok = 0;
            glGetAttachedShaders(p.name, 3, &count, shaders);
            for (GLsizei i = 0; i < count; ++i) glCompileShader(shaders[i]);
            glLinkProgram(p.name), glGetProgramiv(p.name, GL_LINK_STATUS, &ok);
            const GLsync done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glClientWaitSync(done, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000), glDeleteSync(done);
            lock.lock();
            p.made = true, changed_.notify_all();
        }
        context.leave();
    }
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Program*> waiting_;
    bool stopping_ = false;
} maker;

GLuint compile(GLenum kind, const std::string& text, uint64_t key) {
    const GLuint s = glCreateShader(kind);
    const char* p = text.c_str();
    glShaderSource(s, 1, &p, nullptr);
    if (!maker.on()) glCompileShader(s);
    if (options.graphics) std::ofstream(options.data + "/shader_" + std::to_string(key) + (kind == GL_VERTEX_SHADER ? ".vert" : kind == GL_GEOMETRY_SHADER ? ".geom" : ".frag"), std::ios::binary) << text;
    return s;
}

// Whether the driver, which makes programs in the background when it can, is done with this one. `now`: wait for it.
constexpr GLenum kCompletionStatus = 0x91B1;
bool makes_in_background = false;
// What a picture may spend on programs; those that can wait are left for the next one.
bool spent_enough() {
    static uint64_t before = 0;
    static int picture = -1;
    const uint64_t spent = Timed::total[static_cast<int>(Spent::Shaders)];
    if (picture != frame_number) picture = frame_number, before = spent;
    return makes_in_background && spent - before > kTicksPerSecond * 4 / 1000;
}
bool ready(Program& p, bool now) {
    if (!p.making) return p.name;
    GLint done = 1, ok = 0;
    if (!now && spent_enough()) return false;
    if (maker.on()) {
        if (!now) done = p.made;
        else maker.wait(p);
    } else if (!now) glGetProgramiv(p.name, kCompletionStatus, &done);
    if (!done) return false;
    const Timed timed(Spent::Shaders);
    p.making = false;
    glGetProgramiv(p.name, GL_LINK_STATUS, &ok);
    if (ok) return true;
    GLuint shaders[3]{};
    GLsizei count = 0;
    char log[1500] = "";
    glGetProgramInfoLog(p.name, sizeof log, nullptr, log);
    std::printf("a program the driver refuses (%016llx): %s\n", static_cast<unsigned long long>(p.key), log);
    glGetAttachedShaders(p.name, 3, &count, shaders);
    for (GLsizei i = 0; i < count; ++i) log[0] = 0, glGetShaderInfoLog(shaders[i], sizeof log, nullptr, log), std::printf("%s\n", log);
    glDeleteProgram(p.name), p.name = 0;
    return false;
}
// The program of a draw, or null: not translated, or, unless it is needed `now`, still being made.
const Program* program_for(const GraphicsState& s, int vertices_in, bool now) {
    if (!s.vertex_shader || !s.pixel_shader || !s.fetch_shader) return nullptr;
    const uint32_t vs = s.vertex_shader, ps = s.pixel_shader, fs = l32(s.fetch_shader + 12), attributes = l32(s.fetch_shader + 16);
    const Code& vc = code_at(l32(vs + 0xd4), l32(vs + 0xd0));
    const Code& pc = code_at(l32(ps + 0xa8), l32(ps + 0xa4));
    uint64_t parts[6] = {vc.hash, pc.hash, XXH3_64bits(P(fs + 32), 32 * attributes), XXH3_64bits(P(vs), 0xd0), XXH3_64bits(P(ps), 0xa4), 0};
    const uint32_t gs = s.mode == 2 ? s.geometry_shader : 0;
    for (int i = 0; i < 18; ++i) parts[5] = parts[5] * 7 + static_cast<uint64_t>(dimension_of(s.textures[i]));
    if (gs) {
        const uint64_t more[4] = {code_at(l32(gs + 0x50), l32(gs + 0x4c)).hash, code_at(l32(gs + 0x58), l32(gs + 0x54)).hash, XXH3_64bits(P(gs), 0x4c), static_cast<uint64_t>(vertices_in)};
        parts[5] ^= XXH3_64bits(more, sizeof more);
    }
    bool loose = false;
    for (uint32_t i = 0; i < attributes; ++i) loose |= s.attributes[l32(fs + 32 + 32 * i + 4) & 15].stride & 3;
    parts[5] ^= loose;
    const uint64_t key = XXH3_64bits(parts, sizeof parts);
    if (!now && spent_enough() && !programs.contains(key)) return nullptr;
    const auto [found, fresh] = programs.try_emplace(key);
    Program& p = found->second;
    p.key = key;
    if (!fresh) return ready(p, now) ? &p : nullptr;
    const Timed timed(Spent::Shaders);

    ShaderInput v, f;
    v.loose = loose, v.code = vc.words.data(), v.words = vc.words.size(), f.code = pc.words.data(), f.words = pc.words.size();
    for (uint32_t i = 0; i < std::min(l32(vs + 0x40), 32u); ++i) v.inputs.push_back(l32(vs + 0x44 + 4 * i) & 255);
    for (uint32_t i = 0; i < attributes; ++i) {
        const uint32_t a = fs + 32 + 32 * i;
        v.attributes.push_back({l32(a), l32(a + 4), l32(a + 8), l32(a + 12), l32(a + 16), l32(a + 20), l32(a + 24), l32(a + 28)});
        const uint32_t buffer = l32(a + 4) & 15;
        p.buffers |= 1u << buffer, (v.attributes.back().per_instance ? p.by_instance : p.by_vertex) |= 1u << buffer;
        p.reach[buffer] = std::max(p.reach[buffer], l32(a + 8) + 16);
    }
    // spi_vs_out_config: how many parameters, less one; then what each is
    const uint32_t outputs = ((l32(gs ? gs + 0x18 : vs + 8) >> 1) & 31) + 1, names = gs ? gs + 0x20 : vs + 0x10;
    for (uint32_t i = 0; i < std::min(outputs, 40u); ++i) v.semantics.push_back(l32(names + 4 * (i / 4)) >> (8 * (i % 4)) & 255);
    f.semantics = v.semantics;
#if defined(MHF_GLES)
    v.most_vectors = f.most_vectors = static_cast<uint32_t>(es.block_size) / 16;
#endif
    const uint32_t control = l32(ps + 8), inputs = std::min(l32(ps + 16), 32u);
    for (uint32_t i = 0; i < inputs; ++i) f.interpolated.push_back(l32(ps + 20 + 4 * i));
    for (const uint32_t c : f.interpolated)
        if (c >> 10 & 1) v.flat.push_back(c & 255);
    if (control >> 8 & 1) f.position_register = static_cast<int>(control >> 10 & 31);
    for (int i = 0; i < 18; ++i) f.dimensions[i] = dimension_of(s.textures[i]);
    const ShaderText vt = gs ? translate_vertex_shader_for_geometry(v) : translate_vertex_shader(v), pt = translate_pixel_shader(f);
    ShaderText gt;
    if (gs) {
        ShaderInput g;
        const Code& main = code_at(l32(gs + 0x50), l32(gs + 0x4c));
        const Code& copy = code_at(l32(gs + 0x58), l32(gs + 0x54));
        g.code = main.words.data(), g.words = main.words.size(), g.copy = copy.words.data(), g.copy_words = copy.words.size();
        g.flat = v.flat, g.most_vectors = v.most_vectors;
        g.semantics = v.semantics, g.ring_size = vt.ring_size, g.vertices_in = vertices_in, g.shape_out = static_cast<int>(l32(gs + 4)), g.vertex_words = static_cast<int>(l32(gs + 0x14));
        gt = translate_geometry_shader(g);
    }
    if (!vt.problem.empty() || !pt.problem.empty() || !gt.problem.empty()) {
        std::printf("a shader not translated: %s | %s | %s\n", vt.problem.c_str(), gt.problem.c_str(), pt.problem.c_str());
        return nullptr;
    }
    const GLuint name = glCreateProgram();
    glAttachShader(name, compile(GL_VERTEX_SHADER, vt.text, key)), glAttachShader(name, compile(GL_FRAGMENT_SHADER, pt.text, key));
    if (gs) glAttachShader(name, compile(GL_GEOMETRY_SHADER, gt.text, key));
    if (!maker.on()) glLinkProgram(name);
#if defined(MHF_GLES)
    // Where each number of a vertex is: the buffers themselves change from draw to draw.
    glCreateVertexArrays(1, &p.shape), glBindVertexArray(p.shape);
    for (GLuint i = 0; i < std::min<size_t>(v.attributes.size(), 16); ++i) {
        const Attribute& a = v.attributes[i];
        int bits = 0, count = 0;
        if (!attribute_shape(a.format, bits, count)) continue;
        glVertexAttribIFormat(i, bits == 10 ? 1 : count, bits == 8 ? GL_UNSIGNED_BYTE : bits == 16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, a.offset);
        glVertexAttribBinding(i, a.buffer), glEnableVertexAttribArray(i);
        if (a.per_instance) glVertexBindingDivisor(a.buffer, 1);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, stream);
#endif
    p.name = name, p.textures = pt.textures, p.shadows = pt.shadows, p.vertex_blocks = vt.blocks, p.pixel_blocks = pt.blocks, p.geometry_blocks = gt.blocks, p.writes_depth = pt.writes_depth, p.bones = vt.looked_up >> 1 & 1, p.making = true;
    if (maker.on()) maker.add(p);
    return ready(p, now || !makes_in_background) ? &p : nullptr;
}

// Data that changes with every draw goes through one long buffer, a third of it for each picture under way ----------------
constexpr size_t kStream = kES ? 96 << 20 : 192 << 20;
constexpr size_t kBeyond = 65536;  // blocks are bound longer than they are
uint8_t* stream_memory = nullptr;
size_t stream_at = 0;
GLsync fences[3]{};
[[maybe_unused]] std::vector<std::pair<size_t, size_t>> unsent;
size_t reserve(size_t size) {
    const size_t third = kStream / 3;
    size_t at = (stream_at + 255) & ~size_t{255};
    if (at / third != (at + size) / third || at + size > kStream) at = (at / third + 1) % 3 * third;
    if (at / third != stream_at / third || at < stream_at) {
        fences[stream_at / third] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        GLsync& f = fences[at / third];
        if (f) glClientWaitSync(f, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000), glDeleteSync(f), f = nullptr;
    }
    stream_at = at + size;
#if defined(MHF_GLES)
    if (!es.buffer_storage) {
        if (!unsent.empty() && at >= unsent.back().first && at - unsent.back().first - unsent.back().second < 256) unsent.back().second = at + size - unsent.back().first;
        else unsent.emplace_back(at, size);
    }
#endif
    return at;
}
// Without memory shared with the graphics card, what was written goes there before the draw.
void send_stream() {
#if defined(MHF_GLES)
    if (unsent.empty()) return;
    glBindBuffer(GL_COPY_WRITE_BUFFER, stream);
    for (const auto& [at, size] : unsent) glBufferSubData(GL_COPY_WRITE_BUFFER, static_cast<GLintptr>(at), static_cast<GLsizeiptr>(size), stream_memory + at);
    unsent.clear();
#endif
}
struct Cached {
    GLuint buffer = 0;
    uint32_t version = 0;
    int used = 0, since = 0;  // the pictures it was last drawn in and last changed in
    size_t streamed = 0;
    uint32_t pass = 0;  // the one it was streamed for
    uint32_t from = 0, to = 0;  // the part of it that is there
};
std::unordered_map<uint64_t, Cached> vertex_buffers;

const GLenum kBlend[] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE,
                         GL_ONE, GL_ONE, GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR, GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR, GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA};
const GLenum kEquation[] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_MIN, GL_MAX, GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_ADD};
void toggle(GLenum what, bool on) { on ? glEnable(what) : glDisable(what); }
void write_gamma(bool on) {
#if defined(MHF_GLES)
    if (!es.srgb_control) return;  // always, in a picture of that kind
#endif
    toggle(GL_FRAMEBUFFER_SRGB, on);
}
// The picture being read, three bytes a point.
std::vector<uint8_t> read_picture(size_t w, size_t h) {
    std::vector<uint8_t> four(w * h * 4), three(w * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1), glReadPixels(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, four.data());
    for (size_t i = 0; i < w * h; ++i) std::memcpy(&three[3 * i], &four[4 * i], 3);
    return three;
}

// The television's screen and the GamePad's. The console shows a picture at a refresh, up to three after it was made: until
// then it waits here, so each screen has room for several.
constexpr int kShown = 20;  // for the most pictures a second
struct Shown {
    GLuint textures[kShown]{};
    uint32_t width = 0, height = 0, sized = 0;  // sized: which of them have their memory
    int at = 0;
    bool fresh = false;
} screens[2];
struct Picture {
    uint64_t due = 0;
    GLsync whole = nullptr;  // passed when the graphics card is done with it
    struct {
        GLuint texture = 0;
        uint32_t width = 0, height = 0;
    } screens[2];
};

// `from` is a framebuffer for the screens' textures; like `into`, one of the caller's own context.
void compose(const Picture& picture, GLuint into, int w, int h, GLuint from) {
    Place places[2];
    const int first = screen_places(w, h, places);  // which of them lies under the other
    const float black[4]{};
    glDisable(GL_SCISSOR_TEST), write_gamma(false), glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearNamedFramebufferfv(into, GL_COLOR, 0, black);
    for (const int i : {first, 1 - first}) {
        const auto& s = picture.screens[i];
        const Place& p = places[i];
        if (!s.texture || !p.w) continue;
        glNamedFramebufferTextureLayer(from, GL_COLOR_ATTACHMENT0, s.texture, 0, 0);
        glBlitNamedFramebuffer(from, into, 0, 0, static_cast<GLint>(s.width), static_cast<GLint>(s.height), p.x, h - p.y, p.x + p.w, h - p.y - p.h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
}

#if defined(MHF_GLES)
#define kOverVersion "#version 320 es\nprecision highp float;\n"
#else
#define kOverVersion "#version 450\n"
#endif

// Android takes the window's surface away while the app is behind others and gives it a new one when it comes back. SDL makes
// the context current again only on the thread that handles events: the presenter looks before each picture.
#if defined(__ANDROID__)
struct WindowSurface {
    std::atomic<bool> behind = false, came_back = false;
    void* bound = nullptr;
    static bool SDLCALL watch(void* self, SDL_Event* event) {
        auto& s = *static_cast<WindowSurface*>(self);
        if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND) s.behind = true;
        if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND) s.came_back = true, s.behind = false;
        return true;
    }
    void start() { SDL_AddEventWatch(&WindowSurface::watch, this); }
    bool ready(SDL_GLContext own) {
        if (behind) return false;
        void* const now = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_ANDROID_SURFACE_POINTER, nullptr);
        if (!now) return false;
        if (came_back.exchange(false) || now != bound) {
            SDL_GL_MakeCurrent(window, nullptr);  // SDL skips making current what it takes to be so already
            SDL_GL_MakeCurrent(window, own), SDL_GL_SetSwapInterval(0);
            bound = now;
        }
        return true;
    }
};
#else
struct WindowSurface {
    void start() {}
    bool ready(SDL_GLContext) { return true; }
};
#endif

// Shows each picture at its time, on a thread and with a context of its own: the game does not wait for the window, and
// what the game takes for a picture does not show in how even they are.
class Presenter {
public:
    void start(SDL_GLContext own) {
        thread_ = std::thread([this, own] { run(own); });
    }
    ~Presenter() { stop(); }
    void stop() {
        if (!thread_.joinable()) return;
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_one(), thread_.join();
    }
    void add(const Picture& picture, int w, int h) {
        {
            const std::lock_guard lock(mutex_);
            pictures_.push_back(picture), width_ = w, height_ = h;
        }
        changed_.notify_one();
    }
    void clear() {  // their textures are about to go
        const std::lock_guard lock(mutex_);
        for (const Picture& p : pictures_) glDeleteSync(p.whole);
        pictures_.clear(), last_ = {};
    }
    void overlay(std::vector<uint32_t> pixels, int width, int height, const float place[4], float dim) {
        const std::lock_guard lock(mutex_);
        over_.pixels = std::move(pixels), over_.width = width, over_.height = height, over_.dim = dim, over_.changed = true;
        if (place) std::copy(place, place + 4, over_.place);
    }
    void again(int w, int h) {
        {
            const std::lock_guard lock(mutex_);
            again_ = true, width_ = w, height_ = h;
        }
        changed_.notify_one();
    }
    std::atomic<int> shown = 0;
    void write_next(const std::string& file) {  // the window as the next picture leaves it
        const std::lock_guard lock(mutex_);
        file_ = file;
    }

private:
    void run(SDL_GLContext own) {
        static WindowSurface surface;
        surface.start(), host::use_cores(host::Cores::Fast);
        SDL_GL_MakeCurrent(window, own), SDL_GL_SetSwapInterval(0);
        GLuint from = 0;
        glCreateFramebuffers(1, &from);
        for (std::unique_lock lock(mutex_);;) {
            changed_.wait(lock, [this] { return stopping_ || again_ || !pictures_.empty(); });
            if (stopping_) break;
            if (std::exchange(again_, false)) {
                if (!surface.ready(own)) continue;
                show(last_, from), lock.unlock();
                SDL_GL_SwapWindow(window);
                lock.lock();
                continue;
            }
            const uint64_t due = pictures_.front().due, now = system_ticks();
            if (now < due) {
                lock.unlock();
                // In short steps: the game's time may stand still, and the menu wants to be shown.
                SDL_DelayPrecise(std::min<uint64_t>((due - now) * 1000000000 / kTicksPerSecond, 20000000));
                lock.lock();
                continue;
            }
            const Picture picture = pictures_.front();
            pictures_.pop_front();
            if (!pictures_.empty() && pictures_.front().due <= now) {  // too late for this one
                glDeleteSync(picture.whole);
                continue;
            }
            if (!surface.ready(own)) {
                glDeleteSync(picture.whole), last_ = picture;
                continue;
            }
            glClientWaitSync(picture.whole, 0, 100000000), glDeleteSync(picture.whole);
            last_ = picture, show(picture, from), ++shown;
            lock.unlock();
            SDL_GL_SwapWindow(window);
            lock.lock();
        }
        SDL_GL_MakeCurrent(window, nullptr);
    }
    // Both screens and what lies over them, in the window and, when asked for, in a file.
    void show(const Picture& picture, GLuint from) {
        compose(picture, 0, width_, height_, from), draw_over();
        if (file_.empty()) return;
        const int w = width_, h = height_;
        GLuint whole = 0, into = 0;
        glCreateTextures(GL_TEXTURE_2D, 1, &whole), glTextureStorage2D(whole, 1, GL_RGBA8, w, h), glCreateFramebuffers(1, &into), glNamedFramebufferTexture(into, GL_COLOR_ATTACHMENT0, whole, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, into), compose(picture, into, w, h, from), draw_over();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, into);
        const std::vector<uint8_t> pixels = read_picture(static_cast<size_t>(w), static_cast<size_t>(h));
        glBindFramebuffer(GL_FRAMEBUFFER, 0), glDeleteFramebuffers(1, &into), glDeleteTextures(1, &whole);
        std::ofstream out(utf8_path(std::exchange(file_, {})), std::ios::binary);
        out << "P6\n" << w << " " << h << "\n255\n";
        for (int y = h; y-- > 0;) out.write(reinterpret_cast<const char*>(pixels.data()) + static_cast<std::ptrdiff_t>(y) * w * 3, w * 3);
    }
    void draw_over() {
        if (!over_.program) {
            over_.program = glCreateProgram();
            for (const auto& [kind, text] : {std::pair{GL_VERTEX_SHADER, kOverVersion "layout(location = 0) uniform vec4 place; out vec2 at;\n"
                                                                         "void main() { at = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)); vec2 p = mix(place.xy, place.zw, at); gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0); }"},
                                             std::pair{GL_FRAGMENT_SHADER, kOverVersion "layout(binding = 0) uniform sampler2D picture; layout(location = 1) uniform float dim; in vec2 at; out vec4 colour;\n"
                                                                           "void main() { colour = dim > 0.0 ? vec4(0.0, 0.0, 0.0, dim) : texture(picture, at); }"}}) {
                const GLuint shader = glCreateShader(static_cast<GLenum>(kind));
                glShaderSource(shader, 1, &text, nullptr), glCompileShader(shader), glAttachShader(over_.program, shader), glDeleteShader(shader);
            }
            glLinkProgram(over_.program), glCreateVertexArrays(1, &over_.shape);
        }
        if (std::exchange(over_.changed, false)) {
            if (over_.texture) glDeleteTextures(1, &over_.texture), over_.texture = 0;
            if (!over_.pixels.empty()) {
                glCreateTextures(GL_TEXTURE_2D, 1, &over_.texture), glTextureStorage2D(over_.texture, 1, GL_RGBA8, over_.width, over_.height);
                glTextureSubImage2D(over_.texture, 0, 0, 0, over_.width, over_.height, GL_RGBA, GL_UNSIGNED_BYTE, over_.pixels.data());
                glTextureParameteri(over_.texture, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTextureParameteri(over_.texture, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE), glTextureParameteri(over_.texture, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
        }
        if (!over_.texture) return;
        glViewport(0, 0, width_, height_), glBindVertexArray(over_.shape), glUseProgram(over_.program), glBindTextureUnit(0, over_.texture);
        glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        if (over_.dim > 0) glUniform4f(0, 0, 0, 1, 1), glUniform1f(1, over_.dim), glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glUniform4f(0, over_.place[0], over_.place[1], over_.place[2], over_.place[3]), glUniform1f(1, 0), glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_BLEND);
    }
    struct {
        std::vector<uint32_t> pixels;
        int width = 0, height = 0;
        float place[4]{}, dim = 0;
        bool changed = false;
        GLuint texture = 0, program = 0, shape = 0;
    } over_;
    Picture last_;
    std::string file_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Picture> pictures_;
    int width_ = 0, height_ = 0;
    bool stopping_ = false, again_ = false;
} presenter;
}  // namespace

void gl_start() {
    window = host_open();
    if (!(context = SDL_GL_CreateContext(window))) throw std::runtime_error(std::string(kES ? "no OpenGL ES 3.2: " : "no OpenGL 4.5: ") + SDL_GetError());
#define LOAD(type, name) \
    if (!(name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name)))) throw std::runtime_error("the graphics driver has no " #name);
    GL_FUNCTIONS(LOAD)
#if !defined(MHF_GLES)
    GL_DESKTOP_FUNCTIONS(LOAD)
#endif
#undef LOAD
#if defined(MHF_GLES)
    gl_es_start();
#endif
    // The window is the presenter's; the drawing has a context that shows nothing.
    static SideContext draws_with, makes_with;
    if (!draws_with.make(window, context)) throw std::runtime_error(std::string("no second OpenGL context: ") + SDL_GetError());
    makes_in_background = !(kES && std::getenv("MHF_GL_PLAIN")) && (SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") || SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile"));
    std::printf("OpenGL: %s%s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)), makes_in_background ? "" : ", no programs in the background");
    if (makes_in_background)
        for (const char* name : {"glMaxShaderCompilerThreadsKHR", "glMaxShaderCompilerThreadsARB"})
            if (const auto threads = reinterpret_cast<void(APIENTRY*)(GLuint)>(SDL_GL_GetProcAddress(name))) {
                threads(static_cast<GLuint>(std::clamp(SDL_GetNumLogicalCPUCores() / 2, 1, 8)));
                break;
            }
    if (kES && !makes_in_background && makes_with.make(window, context)) maker.start(makes_with);
    SDL_GL_MakeCurrent(window, nullptr);
    if (!draws_with.use()) throw std::runtime_error(std::string("the drawing's OpenGL context does not work: ") + SDL_GetError());
    glCreateVertexArrays(1, &vertex_array), glBindVertexArray(vertex_array);
    glCreateBuffers(1, &stream);
    constexpr GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(stream, kStream + kBeyond, nullptr, flags);
#if defined(MHF_GLES)
    static std::vector<uint8_t> unshared;
    if (es.buffer_storage) stream_memory = static_cast<uint8_t*>(glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, kStream + kBeyond, flags));
    else unshared.resize(kStream), stream_memory = unshared.data();
#else
    stream_memory = static_cast<uint8_t*>(glMapNamedBufferRange(stream, 0, kStream, flags));
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS), glEnable(GL_PROGRAM_POINT_SIZE);
    glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
#endif
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, stream);
    presenter.start(context);
}

// What a draw between two pictures gives its vertex shader (between.hpp) instead of the game's own block.
static constexpr int kMovedBlock = 1;
static const between::Rows* moved = nullptr;
static bool drew_bones = false;
static const uint8_t* vertex_block(const GraphicsState& s, int i) { return moved && i == kMovedBlock ? reinterpret_cast<const uint8_t*>(moved->data()) : P(s.vertex_blocks[i].address); }

// HUD scale (games/mh3u_wiiu/hud_size.hpp): the HUD of the television's picture shrinks into its corners.
std::atomic<int> hud_size = 100;
std::atomic<bool> hud_shrinks = false;
namespace hud = mh3u_wiiu::hud;

// The shader's numbers, when a draw may be of the HUD.
static std::optional<hud::Numbers> hud_numbers(const GraphicsState& s, uint32_t mode) {
    if (!hud_shrinks || hud_size >= 100 || s.depth_test || (mode != 1 && mode != 6) || s.viewport[2] < 1280) return std::nullopt;
    const Block& b = s.vertex_blocks[1];
    if (!b.address || b.size != 0x600 || !s.attributes[0].address) return std::nullopt;
    hud::Numbers n;
    std::memcpy(n.data(), vertex_block(s, 1), sizeof n);
    return n;
}

static void set_viewport(const GraphicsState& s, hud::Corner corner) {
    const hud::Area a = hud::shrink({s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]}, corner, static_cast<float>(hud_size) / 100);
#if defined(MHF_GLES)
    glViewport(static_cast<GLint>(std::lround(a.x)), static_cast<GLint>(std::lround(a.y)), static_cast<GLsizei>(std::lround(a.w)), static_cast<GLsizei>(std::lround(a.h)));
#else
    glViewportIndexedf(0, a.x, a.y, a.w, a.h);
#endif
}

static void draw(const GraphicsState& s, uint32_t mode, uint32_t count, uint32_t first, uint32_t instances, uint32_t index_type, uint32_t indices, bool indexed) {
    ++draws;
    if (!count || !s.rasterize) return;
    // What is not made yet stays out of the picture for a moment, but for the passes over the whole screen: without one of
    // them there is no picture.
    const Program* p = program_for(s, mode == 1 ? 1 : mode == 2 || mode == 3 || mode == 0x12 ? 2 : 3, count <= 4);
    if (!p) return;
    drew_bones = p->bones;
    // Where to
    std::array<uint64_t, 9> key{};
    Target* into[9]{};
    const uint32_t outputs = l32(s.pixel_shader + 0x94);  // cb_shader_mask
    bool gamma = false;
    for (int i = 0; i < 8; ++i)
        if (s.colour[i].image && (outputs >> (4 * i) & 15) && (s.channels >> (4 * i) & 15) && s.colour_writes) {
            Target& t = target_for(s.colour[i], false);
            into[i] = &t, key[i] = t.texture | static_cast<uint64_t>(s.colour[i].slice) << 32, gamma |= t.gl.internal == GL_SRGB8_ALPHA8;
        }
    if (s.depth.image && (s.depth_test || s.stencil_test)) into[8] = &target_for(s.depth, true), key[8] = into[8]->texture | static_cast<uint64_t>(s.depth.slice) << 32;
    if (key == std::array<uint64_t, 9>{}) return;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer(key));
    write_gamma(gamma);
    glUseProgram(p->name);
    if (listed) {
        std::printf("draw %d program %llx mode %u count %u into %llx/%llx %gx%g depth %d%d how %u channels %x blend %x (%u %u) alpha %d %u %.2f stencil %d cull %d%d", draws, static_cast<unsigned long long>(p->key), mode, count,
                    static_cast<unsigned long long>(key[0]), static_cast<unsigned long long>(key[8]), s.viewport[2], s.viewport[3], s.depth_test, s.depth_write, s.depth_how, s.channels & 15, s.blend_on & 1, s.blend[0].source, s.blend[0].target,
                    s.alpha_test, s.alpha_how, s.alpha_value, s.stencil_test, s.cull_front, s.cull_back);
        for (int i = 0; i < 18; ++i)
            if (p->textures >> i & 1) std::printf(" T%d %x %ux%u %x (%x)", i, s.textures[i].image, s.textures[i].width, s.textures[i].height, s.textures[i].format, s.samplers[i].word);
        std::printf(" offset %d %g %g view %g %g %g %g half %d clip %d", s.offset_on, s.offset_units, s.offset_factor, s.viewport[0], s.viewport[1], s.viewport[4], s.viewport[5], s.half_depth, s.depth_clip);
        for (uint32_t i = 0, fetch = l32(s.fetch_shader + 12); i < l32(s.fetch_shader + 16); ++i) {  // colours in bytes: the mean and the highest of each channel
            const uint32_t at = fetch + 32 * (i + 1);
            std::printf(" A%u %x %x %x %x", l32(at), l32(at + 4), l32(at + 8), l32(at + 12), l32(at + 24));
            const Block& b = s.attributes[l32(at + 4) & 15];
            if ((l32(at + 12) & 31) != 10 || !b.stride || !b.address) continue;
            uint32_t sum[4]{}, top[4]{}, n = 0;
            for (uint32_t v = 0; v < 4000 && (v + 1) * b.stride <= b.size; ++v, ++n)
                for (int k = 0; k < 4; ++k) {
                    const uint32_t c = P(b.address + v * b.stride + l32(at + 8))[k];
                    sum[k] += c, top[k] = std::max(top[k], c);
                }
            if (n) std::printf(" colours of %u: mean %u %u %u %u highest %u %u %u %u", n, sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n, top[0], top[1], top[2], top[3]);
        }
        for (int i = 0; i < 16; ++i)
            if (p->vertex_blocks >> i & 1) {
                std::printf(" B%d %x %x %llx", i, s.vertex_blocks[i].address, s.vertex_blocks[i].size, static_cast<unsigned long long>(XXH3_64bits(P(s.vertex_blocks[i].address), s.vertex_blocks[i].size)));
                for (uint32_t k = 0; k < std::min(s.vertex_blocks[i].size, 256u) && s.vertex_blocks[i].address; k += 4) std::printf(" %08x", l32(s.vertex_blocks[i].address + k));
            }
        for (int i = 0; i < 16; ++i)
            if (p->pixel_blocks >> i & 1) {
                std::printf(" P%d %x", i, s.pixel_blocks[i].size);
                for (uint32_t k = 0; k < std::min(s.pixel_blocks[i].size, 144u) && s.pixel_blocks[i].address; k += 4) std::printf(" %08x", l32(s.pixel_blocks[i].address + k));
            }
        std::printf("\n");
    }
    if ((draws >= hidden_from && draws < hidden_to) || (hidden_program && p->key >> 32 == hidden_program)) return;
    // How
#if defined(MHF_GLES)
    glUniform2f(41, s.half_depth ? 2.0f : 1.0f, s.half_depth ? -1.0f : 0.0f);
    if (es.depth_clamp) toggle(GL_DEPTH_CLAMP, !s.depth_clip);
#else
    glClipControl(GL_UPPER_LEFT, s.half_depth ? GL_ZERO_TO_ONE : GL_NEGATIVE_ONE_TO_ONE);
    toggle(GL_DEPTH_CLAMP, !s.depth_clip);
#endif
    set_viewport(s, hud::Corner::None);
    glDepthRangef(s.half_depth ? (s.viewport[4] + s.viewport[5]) / 2 : s.viewport[4], s.viewport[5]);
    glEnable(GL_SCISSOR_TEST), glScissor(static_cast<GLint>(s.scissor[0]), static_cast<GLint>(s.scissor[1]), static_cast<GLsizei>(std::min(s.scissor[2], 16384u)), static_cast<GLsizei>(std::min(s.scissor[3], 16384u)));
    toggle(GL_DEPTH_TEST, s.depth_test), glDepthMask(s.depth_write), glDepthFunc(GL_NEVER + s.depth_how);
    toggle(GL_CULL_FACE, s.cull_front || s.cull_back), glCullFace(s.cull_front && s.cull_back ? GL_FRONT_AND_BACK : s.cull_front ? GL_FRONT : GL_BACK), glFrontFace(s.clockwise != kES ? GL_CW : GL_CCW);
    toggle(GL_POLYGON_OFFSET_FILL, s.offset_on), glPolygonOffset(s.offset_factor, s.offset_units);
    toggle(GL_STENCIL_TEST, s.stencil_test);
    if (s.stencil_test) {
        static const GLenum ops[] = {GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
        for (int i = 0; i < 2; ++i) {
            const auto& t = s.stencil[s.two_sided ? i : 0];
            const GLenum face = i ? GL_BACK : GL_FRONT;
            glStencilFuncSeparate(face, GL_NEVER + (t.how & 7), t.reference, t.mask), glStencilOpSeparate(face, ops[t.fail & 7], ops[t.depth_fail & 7], ops[t.pass & 7]), glStencilMaskSeparate(face, t.write);
        }
    }
    for (GLuint i = 0; i < 8; ++i) {
        if (!key[i]) continue;
        const auto& b = s.blend[i];
        const uint32_t channels = s.channels >> (4 * i) & 15;
        glColorMaski(i, channels & 1, channels >> 1 & 1, channels >> 2 & 1, channels >> 3 & 1);
        if (!(s.blend_on >> i & 1)) {
            glDisablei(GL_BLEND, i);
            continue;
        }
        glEnablei(GL_BLEND, i);
        glBlendFuncSeparatei(i, kBlend[b.source % 21], kBlend[b.target % 21], kBlend[(b.separate ? b.alpha_source : b.source) % 21], kBlend[(b.separate ? b.alpha_target : b.target) % 21]);
        glBlendEquationSeparatei(i, kEquation[b.how & 7], kEquation[(b.separate ? b.alpha_how : b.how) & 7]);
    }
    glBlendColor(s.blend_colour[0], s.blend_colour[1], s.blend_colour[2], s.blend_colour[3]);
    glUniform2f(40, s.alpha_test ? static_cast<float>(s.alpha_how) : 7.0f, s.alpha_value);
    // With what
    // A pass that reads the picture it draws over: what the passes before it drew has to be there. ES reads a copy of it.
    [[maybe_unused]] bool own = false;
    [[maybe_unused]] float bias[18]{};
    for (GLuint i = 0; i < 18; ++i) {
        if (!(p->textures >> i & 1)) continue;
        const Texture& t = s.textures[i];
        const auto same = [&](const Surface& c) { return c.image && c.image == t.image; };
        const bool drawn_to = std::ranges::any_of(s.colour, same), compares = p->shadows >> i & 1;
        own |= drawn_to, bias[i] = s.samplers[i].bias;
        glBindTextureUnit(i, texture_for(t, drawn_to || (into[8] && same(s.depth)))), glBindSampler(i, sampler_for(s.samplers[i], compares, is_rough(t, compares)));
    }
    for (int i = 0; i < 9; ++i)
        if (into[i] && (i < 8 || s.depth_write || s.stencil_test)) wrote(*into[i]);
#if defined(MHF_GLES)
    if (p->textures && std::memcmp(p->bias, bias, sizeof bias)) std::memcpy(p->bias, bias, sizeof bias), glUniform1fv(48, 18, bias);
#else
    if (own) glTextureBarrier();
#endif
    const auto bind_block = [&](GLuint at, const Block& b, const uint8_t* numbers) {
        const uint32_t size = std::max(b.size, 16u);
        const size_t to = reserve(size);
        if (b.address) std::memcpy(stream_memory + to, numbers, b.size);
#if defined(MHF_GLES)
        glBindBufferRange(GL_UNIFORM_BUFFER, at, stream, static_cast<GLintptr>(to), es.block_size);  // at least what the shader says
#else
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, at, stream, static_cast<GLintptr>(to), size);
#endif
    };
    for (GLuint i = 0; i < 16; ++i) {
        if (p->vertex_blocks >> i & 1) bind_block(i, s.vertex_blocks[i], vertex_block(s, static_cast<int>(i)));
        if (p->pixel_blocks >> i & 1) bind_block(16 + i, s.pixel_blocks[i], P(s.pixel_blocks[i].address));
        if (p->geometry_blocks >> i & 1) bind_block(48 + i, s.geometry_blocks[i], P(s.geometry_blocks[i].address));
    }
#if defined(MHF_GLES)
    glBindVertexArray(p->shape);
    const auto bind_nothing = [](GLuint i, size_t at) { glBindVertexBuffer(i, stream, static_cast<GLintptr>(at), 0); };
    const auto bind_vertices = [&](GLuint i, GLuint buffer, size_t at, uint32_t) { glBindVertexBuffer(i, buffer, static_cast<GLintptr>(at), static_cast<GLsizei>(s.attributes[i].stride)); };
#else
    const auto bind_nothing = [](GLuint, size_t) {};
    const auto bind_vertices = [](GLuint i, GLuint buffer, size_t at, uint32_t size) { glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 32 + i, buffer, static_cast<GLintptr>(at), size); };
#endif
    // The shape
    static const GLenum modes[] = {GL_TRIANGLES, GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_FAN, GL_TRIANGLE_STRIP};
    const bool quads = mode == 0x13;
    const GLenum shape = quads ? GL_TRIANGLES : mode < 7 ? modes[mode] : mode == 0x12 ? GL_LINE_LOOP : GL_TRIANGLE_STRIP;
    const GLsizei copies = static_cast<GLsizei>(std::max(instances, 1u));
    // Its vertices: the game's buffers are shared by many shapes, a megabyte and more, and each draw uses a small part.
    uint32_t lowest = 0, highest = count ? count - 1 : 0, total = count;
    size_t at = 0;
    if (indexed || quads) {
        const bool wide = index_type == 1 || index_type == 9, swapped = index_type >= 4;
        const uint32_t restart = wide ? s.restart : s.restart & 0xffff;
        const auto index = [&](uint32_t i) -> uint32_t {
            if (!indexed) return i;
            if (wide) return swapped ? l32(indices + 4 * i) : __builtin_bswap32(l32(indices + 4 * i));
            return swapped ? l16(indices + 2 * i) : __builtin_bswap16(static_cast<uint16_t>(l16(indices + 2 * i)));
        };
        lowest = ~0u, highest = 0;
        const auto used = [&](uint32_t v) { return lowest = std::min(lowest, v), highest = std::max(highest, v), v; };
        if (quads) total = count / 4 * 6;
        at = reserve(total * 4ull);
        auto* out = reinterpret_cast<uint32_t*>(stream_memory + at);
        if (quads)
            for (uint32_t q = 0; q < count / 4; ++q)
                for (const uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) *out++ = used(index(4 * q + k));
        else
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t v = index(i);
                *out++ = v == restart ? 0xffffffff : used(v);
            }
        if (lowest > highest) lowest = highest = 0;
    }
    const auto part_of = [&](GLuint i, const Block& b, uint32_t size) -> std::pair<uint32_t, uint32_t> {
        const uint32_t bit = 1u << i;
        if (p->by_vertex & p->by_instance & bit) return {0, size};
        const bool each = p->by_instance & bit;
        const int64_t base = each ? 0 : static_cast<int32_t>(first);
        const int64_t from = (each ? 0 : lowest + base) * b.stride, to = (each ? copies - 1 : highest + base) * b.stride + p->reach[i];
        if (from < 0 || from >= size) return {0, size};
        return {static_cast<uint32_t>(from) & ~255u, static_cast<uint32_t>(std::min<int64_t>((to + 3) & ~3ll, size))};
    };
    GLint strides[16];
    for (GLuint i = 0; i < 16; ++i) {
        const Block& b = s.attributes[i];
        strides[i] = static_cast<GLint>(b.stride);
        if (!(p->buffers >> i & 1)) continue;
        if (!b.address || !b.size) {
            if (kES) {  // which draws nothing at all with a buffer missing
                const size_t none = reserve(16);
                std::memset(stream_memory + none, 0, 16), bind_nothing(i, none);
            }
            continue;
        }
        Cached& v = vertex_buffers[static_cast<uint64_t>(b.address) << 32 | b.size];
        // What changes from picture to picture goes through the stream; what stays gets a buffer of its own.
        const uint32_t version = memory_version(b.address, b.size) + 1, size = (b.size + 3) & ~3u;
        if (v.version != version || !v.since) {
            v.version = version, v.since = frame_number + 1;
            if (v.buffer) glDeleteBuffers(1, &v.buffer), v.buffer = 0;
        }
        const bool stays = frame_number > v.since + 4 || size > kStream / 16;
        if (!v.buffer && !stays) {
            const auto [from, to] = part_of(i, b, size);
            if (v.pass != pass || v.since == frame_number + 1 || from < v.from || to > v.to) {
                // Bound where its first byte would be, which has to be inside the stream.
                size_t place = reserve(to - from);
                if (place < from) reserve(from), place = reserve(to - from);
                v.streamed = place - from, v.from = from, v.to = to, v.pass = pass;
                std::memcpy(stream_memory + place, P(b.address + from), to - from);
            }
            v.used = frame_number + 1;
            bind_vertices(i, stream, v.streamed, static_cast<uint32_t>(std::min<size_t>(size, kStream - v.streamed)));
            continue;
        }
        v.used = frame_number + 1;
        if (!v.buffer) glCreateBuffers(1, &v.buffer), glNamedBufferStorage(v.buffer, size, P(b.address), 0);
        bind_vertices(i, v.buffer, 0, size);
    }
#if !defined(MHF_GLES)
    glUniform1iv(0, 16, strides);
#endif
    const std::optional<hud::Numbers> numbers = hud_numbers(s, mode);
    const Block& corners = s.attributes[0];
    if (numbers && mode == 1 && !indexed && corners.stride >= 16 && static_cast<uint64_t>(first + count) * corners.stride <= corners.size && hud::is_sprites(*numbers)) {
        hud::Box box;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t v = corners.address + (first + i) * corners.stride;
            hud::add_sprite(box, *numbers, float_at(v), float_at(v + 4), float_at(v + 8), float_at(v + 12));
        }
        set_viewport(s, hud::corner(box));
    }
    if (!indexed && !quads) return send_stream(), glDrawArraysInstanced(shape, static_cast<GLint>(first), static_cast<GLsizei>(count), copies);
#if defined(MHF_GLES)
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
#else
    glEnable(GL_PRIMITIVE_RESTART), glPrimitiveRestartIndex(0xffffffff);
#endif
    send_stream();
    const auto draw_part = [&](uint32_t from, uint32_t to) {
        glDrawElementsInstancedBaseVertex(shape, static_cast<GLsizei>(to - from), GL_UNSIGNED_INT, reinterpret_cast<const void*>(at + 4ull * from), copies, static_cast<GLint>(first));
    };
    if (!numbers || mode != 6 || corners.stride < 12) return draw_part(0, total);
    // Strip by strip, those with the same corner together.
    const auto* order = reinterpret_cast<const uint32_t*>(stream_memory + at);
    hud::Corner now = hud::Corner::None;
    uint32_t drawn = 0;
    for (uint32_t from = 0, to = 0; from < total; from = to + 1) {
        hud::Box box;
        bool whole = true;
        for (to = from; to < total && order[to] != 0xffffffff; ++to) {
            const uint64_t v = (static_cast<uint64_t>(order[to]) + first) * corners.stride;
            const uint32_t place = corners.address + static_cast<uint32_t>(v);
            whole = whole && v + 12 <= corners.size && hud::add_vertex(box, *numbers, float_at(place), float_at(place + 4), float_at(place + 8));
        }
        const hud::Corner corner = whole && to > from ? hud::corner(box) : hud::Corner::None;
        if (corner == now) continue;
        if (from > drawn) draw_part(drawn, from);
        set_viewport(s, now = corner), drawn = from;
    }
    draw_part(drawn, total);
}
int probe[2] = {-1, -1};  // a point whose colour and depth are said after each listed draw
static void draw_one(const GraphicsState& s, uint32_t mode, uint32_t count, uint32_t first, uint32_t instances, uint32_t index_type, uint32_t indices, bool indexed) {
    draw(s, mode, count, first, instances, index_type, indices, indexed);
    if (!listed || probe[0] < 0) return;
    float depth = -1, colour[4]{};
    static float before[5]{};
    glReadPixels(probe[0], probe[1], 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth), glReadPixels(probe[0], probe[1], 1, 1, GL_RGBA, GL_FLOAT, colour), glGetError();
    if (depth != before[4] || std::memcmp(before, colour, 16)) std::printf("probe after %d: depth %.9f colour %.3f %.3f %.3f %.3f\n", draws, depth, colour[0], colour[1], colour[2], colour[3]);
    std::memcpy(before, colour, 16), before[4] = depth;
}

std::atomic<int> shown_rate = 60;
std::atomic<bool> own_rate = false;
static int steps() { return std::max(shown_rate / (own_rate ? 60 : 30), 1); }               // pictures shown for each of the game's
static int shown_count() { return std::min(5 + 3 * (steps() - 1), kShown); }  // and those that may be waiting

static void clear_colour_now(const Buffer& b, const float colour[4]) {
    if (!b.image) return;
    Target& t = target_for(b, false);
    wrote(t);
    glDisable(GL_SCISSOR_TEST), glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE), write_gamma(false);
    for (uint32_t i = 0; i < std::max(b.slices, 1u); ++i) glClearNamedFramebufferfv(framebuffer_of(t, b.slice + i), GL_COLOR, 0, colour);
}
static void clear_depth_now(const Buffer& b, float depth, uint32_t stencil, uint32_t what) {
    if (!b.image) return;
    Target& t = target_for(b, true);
    wrote(t);
    glDisable(GL_SCISSOR_TEST), glDepthMask(GL_TRUE), glStencilMaskSeparate(GL_FRONT_AND_BACK, 0xff);
    const bool has_stencil = t.gl.format == GL_DEPTH_STENCIL;
    const GLint value = static_cast<GLint>(stencil & 255);
    for (uint32_t i = 0; i < std::max(b.slices, 1u); ++i) {
        const GLuint f = framebuffer_of(t, b.slice + i);
        if ((what & 3) == 3 && has_stencil) glClearNamedFramebufferfi(f, GL_DEPTH_STENCIL, 0, depth, value);
        else {
            if (what & 1) glClearNamedFramebufferfv(f, GL_DEPTH, 0, &depth);
            if (what & 2 && has_stencil) glClearNamedFramebufferiv(f, GL_STENCIL, 0, &value);
        }
    }
}
static void copy_now(const Surface& from, uint32_t from_slice, const Surface& to, uint32_t to_level, uint32_t to_slice, bool depth) {
    const auto found = targets.find(from.image);
    if (found == targets.end() || to_level) {
        static int said = 0;
        if (said++ < 5) std::printf("a copy not made yet: %08x to %08x level %u (%ux%u format %03x)\n", from.image, to.image, to_level, from.width, from.height, from.format);
        return;
    }
    const Target source = found->second;
    if (to.image == from.image) return;
    Target& t = target_for(to, depth || source.gl.depth);
    if (t.gl.internal != source.gl.internal && t.gl.depth) {  // a depth buffer read as a colour keeps its own kind
        Surface own = to;
        own.format = source.format;
        set_aside(to.image, t);
        Target& again = target_for(own, true);
        wrote(again);
        glCopyImageSubData(source.texture, source.kind, 0, 0, 0, static_cast<GLint>(from_slice), again.texture, again.kind, 0, 0, 0, static_cast<GLint>(to_slice),
                           static_cast<GLsizei>(std::min(source.width, again.width)), static_cast<GLsizei>(std::min(source.height, again.height)), 1);
        return;
    }
    wrote(t);
    if (t.width == source.width && t.height == source.height && t.gl.internal == source.gl.internal)
        glCopyImageSubData(source.texture, source.kind, 0, 0, 0, static_cast<GLint>(from_slice), t.texture, t.kind, 0, 0, 0, static_cast<GLint>(to_slice), static_cast<GLsizei>(t.width),
                           static_cast<GLsizei>(t.height), 1);
    else {
        glDisable(GL_SCISSOR_TEST), write_gamma(false);
        glBlitNamedFramebuffer(framebuffer_of(source, from_slice), framebuffer_of(t, to_slice), 0, 0, static_cast<GLint>(source.width), static_cast<GLint>(source.height), 0, 0, static_cast<GLint>(t.width),
                               static_cast<GLint>(t.height), source.gl.depth ? GL_DEPTH_BUFFER_BIT : GL_COLOR_BUFFER_BIT, source.gl.depth ? GL_NEAREST : GL_LINEAR);
    }
}

static void show_now(const Buffer& b, uint32_t screen) {
    // 3 Ultimate copies each picture into one of three buffers and shows the oldest of them, two pictures behind, so that the
    // graphics chip is surely done with it. Here it is done: the newest of those lately shown goes on the screen.
    struct Ring {
        uint32_t image = 0, when = 0;
    };
    static Ring rings[2][3];
    static uint32_t shows[2]{};
    auto& ring = rings[screen == 4];
    const uint32_t when = ++shows[screen == 4];
    auto place = std::ranges::find(ring, b.image, &Ring::image);
    if (place == std::end(ring)) place = std::ranges::min_element(ring, {}, &Ring::when);
    *place = {b.image, when};
    auto found = targets.find(b.image);
    if (found == targets.end()) return;
    for (const Ring& r : ring)
        if (const auto other = targets.find(r.image); when - r.when < 4 && other != targets.end() && other->second.written > found->second.written && other->second.width == found->second.width &&
                                                      other->second.height == found->second.height)
            found = other;
    const Target& t = found->second;
    Shown& s = screens[screen == 4];
    if (s.width != t.width || s.height != t.height) {
        presenter.clear(), glDeleteTextures(kShown, s.textures);
        s = {{}, t.width, t.height};
        glCreateTextures(GL_TEXTURE_2D_ARRAY, kShown, s.textures);
    }
    if (!s.fresh) s.at = (s.at + 1) % shown_count(), s.fresh = true;
    if (!(s.sized >> s.at & 1)) s.sized |= 1u << s.at, glTextureStorage3D(s.textures[s.at], 1, GL_RGBA8, static_cast<GLsizei>(t.width), static_cast<GLsizei>(t.height), 1);
    std::array<uint64_t, 9> key{};
    key[0] = s.textures[s.at];
    glDisable(GL_SCISSOR_TEST), write_gamma(false), glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBlitNamedFramebuffer(framebuffer_of(t, b.slice), framebuffer(key), 0, 0, static_cast<GLint>(t.width), static_cast<GLint>(t.height), 0, 0, static_cast<GLint>(s.width), static_cast<GLint>(s.height), GL_COLOR_BUFFER_BIT,
                           GL_NEAREST);
}

// With pictures between the game's (between.hpp) nothing is drawn as the game asks for it: its orders are kept until the
// picture is whole, and carried out once for each of those pictures and once more as they are. The console's graphics chip
// works behind the game too, so what an order points at stays as it is until then.
namespace {
struct Order {
    std::function<void()> run;
    int drawn = -1;  // which of the picture's draws
};
std::vector<Order> orders;
struct Draws {
    std::vector<between::Drawn> all;
    bool whole = false;
};
Draws older, newer;
between::Pairs pairs;


template <class F>
void order(F&& f) {
    if (steps() > 1) orders.push_back({std::forward<F>(f)});
    else f();
}
// What the picture's draws look like, for the next one to be compared with.
between::Drawn look(const GraphicsState& s, uint32_t mode, uint32_t count, uint32_t first, uint32_t indices) {
    between::Drawn d;
    const Block &b = s.vertex_blocks[kMovedBlock], &corners = s.attributes[0];
    if (!b.address || b.size != between::kBlockSize) return d;
    std::memcpy(d.rows.data(), P(b.address), between::kBlockSize);
    d.world = s.depth_test, d.label = !d.world && mode == 1 && !indices && between::is_label(d.rows);
    if (d.world) {
        const uint32_t what[] = {s.vertex_shader, s.pixel_shader, s.geometry_shader, mode, count, first, indices, corners.address, s.attributes[1].address, s.textures[0].image, s.colour[0].image, s.depth.image};
        d.key = XXH3_64bits(what, sizeof what);
    } else if (d.label) {  // what it says: the letters are written anew for every picture, each time somewhere else
        const uint64_t from = static_cast<uint64_t>(first) * corners.stride, size = static_cast<uint64_t>(count) * corners.stride;
        d.label = corners.address && from + size <= corners.size;
        if (d.label) d.key = XXH3_64bits_withSeed(P(corners.address + static_cast<uint32_t>(from)), size, s.textures[0].image);
    }
    return d;
}
}  // namespace

void gl_draw(const GraphicsState& s, uint32_t mode, uint32_t count, uint32_t first, uint32_t instances, uint32_t index_type, uint32_t indices, bool indexed) {
    if (steps() == 1) return draw_one(s, mode, count, first, instances, index_type, indices, indexed);
    orders.push_back({[=] { draw_one(s, mode, count, first, instances, index_type, indices, indexed); }, static_cast<int>(newer.all.size())});
    newer.all.push_back(look(s, mode, count, first, indexed ? indices : 0));
}
void gl_clear_colour(const Buffer& b, const float colour[4]) {
    order([b, c = std::array{colour[0], colour[1], colour[2], colour[3]}] { clear_colour_now(b, c.data()); });
}
void gl_clear_depth(const Buffer& b, float depth, uint32_t stencil, uint32_t what) {
    order([=] { clear_depth_now(b, depth, stencil, what); });
}
void gl_copy(const Surface& from, uint32_t from_slice, const Surface& to, uint32_t to_level, uint32_t to_slice, bool depth) {
    order([=] { copy_now(from, from_slice, to, to_level, to_slice, depth); });
}
void gl_show(const Buffer& b, uint32_t screen) {
    order([=] { show_now(b, screen); });
}
// Carries out the picture's orders; `t`: this much of the way from the picture before, or as they are.
static void carry_out(std::optional<float> t) {
    ++pass;
    between::Rows rows;
    for (const Order& o : orders) {
        moved = t && o.drawn >= 0 && pairs.blend(older.all, newer.all, static_cast<size_t>(o.drawn), *t, rows) ? &rows : nullptr;
        drew_bones = false, o.run();
        if (!t && o.drawn >= 0) newer.all[static_cast<size_t>(o.drawn)].bones = drew_bones;
    }
    moved = nullptr;
}

void gl_dump_next() { dump_next = true; }
void gl_list_next() { list_next = true; }  // says every draw of the next picture
void gl_probe(int x, int y) { probe[0] = x, probe[1] = y; }
void gl_hide(int from, int to) { hidden_from = from, hidden_to = to; }
void gl_without(uint32_t program) { hidden_program = program; }
// The screens as they are now, to be shown at that time.
static void present(uint64_t due) {
    Picture picture{due, glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), {}};
    for (int i = 0; i < 2; ++i) picture.screens[i] = {screens[i].textures[screens[i].at], screens[i].width, screens[i].height}, screens[i].fresh = false;
    glFlush();
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    presenter.add(picture, w, h);
}
static void write_screens(const std::string& name) {
    std::array<uint64_t, 9> key{};
    for (int i = 0; i < 2; ++i) {
        const Shown& s = screens[i];
        if (!s.width) continue;
        key[0] = s.textures[s.at];
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer(key));
        const std::vector<uint8_t> pixels = read_picture(s.width, s.height);
        std::ofstream out(utf8_path(options.dump + name + (i ? "_pad.ppm" : "_tv.ppm")), std::ios::binary);
        out << "P6\n" << s.width << " " << s.height << "\n255\n";
        out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    }
}
void gl_swap(uint64_t due, uint64_t since) {
    if (!host_frame()) return stop(0);
    ++frame_number;
    listed = list_next, list_next = false;
    if (frame_number % 256 == 0) {  // what has not been drawn for a while goes
        std::erase_if(vertex_buffers, [](auto& each) {
            Cached& v = each.second;
            if (frame_number - v.used < 600) return false;
            if (v.buffer) glDeleteBuffers(1, &v.buffer);
            return true;
        });
        std::erase_if(waiting, [](auto& each) {
            Target& t = each.second;
            if (frame_number - t.left < 1800) return false;
            std::erase_if(framebuffers, [&](const auto& f) {
                if (std::none_of(f.first.begin(), f.first.end(), [&](uint64_t k) { return static_cast<GLuint>(k) == t.texture; })) return false;
                glDeleteFramebuffers(1, &f.second);
                return true;
            });
            for (const auto& [key, view] : t.views) glDeleteTextures(1, &view.texture);
            glDeleteTextures(1, &t.texture);
            return true;
        });
        std::erase_if(decoded, [](auto& each) {
            if (frame_number - each.second.used < 3600) return false;
            glDeleteTextures(1, &each.second.texture);
            return true;
        });
    }
    const bool wanted = !options.dump.empty() && (dump_next || (options.every && frame_number % options.every == 0));
    dump_next = false;
    char name[64];
    std::snprintf(name, sizeof name, "/frame%06d", frame_number);
    if (const int n = steps(); !orders.empty()) {
        const bool listing = std::exchange(listed, false);
        // Each goes before the picture itself, as far apart as the screen's refreshes; one whose time has passed is not made.
        if (n > 1 && older.whole && pairs.match(older.all, newer.all))
            for (int i = 1; i < n; ++i) {
                const uint64_t time = due - (due - since) * static_cast<uint64_t>(n - i) / static_cast<uint64_t>(n);
                if (time <= system_ticks() && !wanted) continue;
                carry_out(probe[0] >= 0 ? static_cast<float>(probe[0]) / 100 : static_cast<float>(i) / static_cast<float>(n));
                if (wanted) write_screens(name + ("_before" + std::to_string(n - i)));
                present(time);
            }
        listed = listing, draws = 0;
        carry_out({}), orders.clear();
        std::swap(older, newer), older.whole = true, newer.all.clear();
    } else older.whole = false, newer.all.clear(), ++pass;
    if (wanted) {
        write_screens(name);
        presenter.write_next(options.dump + name + "_window.ppm");
        std::printf("picture %d (%d shown): %d draws, %zu programs, %zu textures, %zu vertex buffers, %zu targets (%zu waiting), GL error %x\n", frame_number, presenter.shown.load(), draws, programs.size(), decoded.size(), vertex_buffers.size(), targets.size(), waiting.size(), glGetError());
    }
    draws = 0;
    present(due);
}
void gl_overlay(std::vector<uint32_t> pixels, int width, int height, const float place[4], float dim) { presenter.overlay(std::move(pixels), width, height, place, dim); }
void gl_show_again(int w, int h) {
    static int shots = 0;
    if (dump_next && !options.dump.empty()) presenter.write_next(options.dump + "/menu" + std::to_string(++shots) + ".ppm");
    dump_next = false, presenter.again(w, h);
}
}  // namespace mhf::wiiu
