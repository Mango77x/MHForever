// The calls of OpenGL 4.5 that gl_draw.cpp is written with, made of those OpenGL ES 3.2 has (Android).
//
// 4.5 changes an object by its name; ES changes the one that is bound. A unit and two bindings are kept for that, which
// nothing draws with. Included by gl_draw.cpp alone, in its own namespace.
#pragma once

#define GL_ES_FUNCTIONS(X)                                                                                                                                                      \
    X(decltype(&::glTexParameteri), glTexParameteri) X(PFNGLACTIVETEXTUREPROC, glActiveTexture) X(PFNGLTEXSTORAGE2DPROC, glTexStorage2D) X(PFNGLTEXSTORAGE3DPROC, glTexStorage3D) \
    X(decltype(&::glTexSubImage2D), glTexSubImage2D) X(PFNGLTEXSUBIMAGE3DPROC, glTexSubImage3D) X(PFNGLCOMPRESSEDTEXSUBIMAGE2DPROC, glCompressedTexSubImage2D)                   \
    X(PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC, glCompressedTexSubImage3D) X(PFNGLGENSAMPLERSPROC, glGenSamplers) X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                         \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) X(PFNGLFRAMEBUFFERTEXTURELAYERPROC, glFramebufferTextureLayer) X(PFNGLDRAWBUFFERSPROC, glDrawBuffers)               \
    X(decltype(&::glReadBuffer), glReadBuffer) X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer) X(PFNGLCLEARBUFFERFVPROC, glClearBufferfv) X(PFNGLCLEARBUFFERIVPROC, glClearBufferiv) \
    X(PFNGLCLEARBUFFERFIPROC, glClearBufferfi) X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange) X(PFNGLBUFFERSUBDATAPROC, glBufferSubData) X(PFNGLUNIFORM1FVPROC, glUniform1fv) X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(decltype(&::glGetIntegerv), glGetIntegerv) \
    X(PFNGLBINDVERTEXBUFFERPROC, glBindVertexBuffer) X(PFNGLVERTEXATTRIBIFORMATPROC, glVertexAttribIFormat) X(PFNGLVERTEXATTRIBBINDINGPROC, glVertexAttribBinding)               \
    X(PFNGLVERTEXBINDINGDIVISORPROC, glVertexBindingDivisor) X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) X(decltype(&::glFinish), glFinish)

#define DECLARE(type, name) type name = nullptr;
GL_ES_FUNCTIONS(DECLARE)
#undef DECLARE

// What this driver can do beyond ES 3.2.
struct {
    bool s3tc = false, rgtc = false, norm16 = false, float_linear = false, anisotropy = false, mirror_clamp = false, depth_clamp = false, srgb_control = false;
    GLint draw_buffers = 4, block_size = 16384;
    PFNGLBUFFERSTORAGEPROC buffer_storage = nullptr;
} es;

void gl_es_start() {
#define LOAD(type, name) \
    if (!(name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name)))) throw std::runtime_error("the graphics driver has no " #name);
    GL_ES_FUNCTIONS(LOAD)
#undef LOAD
    // MHF_GL_PLAIN=1: as if it had none of them, to try what takes their place.
    const bool plain = std::getenv("MHF_GL_PLAIN") != nullptr;
    const auto has = [plain](const char* name) { return !plain && SDL_GL_ExtensionSupported(name); };
    es.s3tc = has("GL_EXT_texture_compression_s3tc") && (has("GL_EXT_texture_compression_s3tc_srgb") || has("GL_NV_sRGB_formats") || has("GL_EXT_texture_sRGB"));
    es.rgtc = has("GL_EXT_texture_compression_rgtc"), es.norm16 = has("GL_EXT_texture_norm16"), es.float_linear = has("GL_OES_texture_float_linear");
    es.anisotropy = has("GL_EXT_texture_filter_anisotropic"), es.mirror_clamp = has("GL_EXT_texture_mirror_clamp_to_edge"), es.depth_clamp = has("GL_EXT_depth_clamp"), es.srgb_control = has("GL_EXT_sRGB_write_control");
    if (has("GL_EXT_buffer_storage")) es.buffer_storage = reinterpret_cast<PFNGLBUFFERSTORAGEPROC>(SDL_GL_GetProcAddress("glBufferStorageEXT"));
    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &es.draw_buffers), glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &es.block_size);
    es.block_size = std::min(es.block_size, 65536);
    std::printf("OpenGL ES: s3tc %d rgtc %d norm16 %d float filter %d anisotropy %d mirror clamp %d depth clamp %d srgb control %d mapped stream %d blocks of %d\n", es.s3tc, es.rgtc, es.norm16, es.float_linear, es.anisotropy,
                es.mirror_clamp, es.depth_clamp, es.srgb_control, es.buffer_storage != nullptr, es.block_size);
}

// Which kind each texture is: 4.5 knows by itself. Two threads make and use them.
constexpr GLenum kEditUnit = GL_TEXTURE0 + 40;
std::mutex kinds_mutex;
std::unordered_map<GLuint, GLenum> kinds;
GLenum kind_of_texture(GLuint texture) {
    const std::lock_guard lock(kinds_mutex);
    const auto found = kinds.find(texture);
    return found == kinds.end() ? GL_TEXTURE_2D : found->second;
}
GLenum edit(GLuint texture) {
    const GLenum kind = kind_of_texture(texture);
    glActiveTexture(kEditUnit), glBindTexture(kind, texture);
    return kind;
}
void glCreateTextures(GLenum kind, GLsizei n, GLuint* out) {
    glGenTextures(n, out);
    const std::lock_guard lock(kinds_mutex);
    for (GLsizei i = 0; i < n; ++i) kinds[out[i]] = kind;
}
void glTextureStorage2D(GLuint t, GLsizei levels, GLenum format, GLsizei w, GLsizei h) { glTexStorage2D(edit(t), levels, format, w, h); }
void glTextureStorage3D(GLuint t, GLsizei levels, GLenum format, GLsizei w, GLsizei h, GLsizei d) { glTexStorage3D(edit(t), levels, format, w, h, d); }
void glTextureSubImage2D(GLuint t, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void* p) { glTexSubImage2D(edit(t), level, x, y, w, h, format, type, p); }
void glCompressedTextureSubImage2D(GLuint t, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLsizei n, const void* p) { glCompressedTexSubImage2D(edit(t), level, x, y, w, h, format, n, p); }
void glTextureSubImage3D(GLuint t, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum format, GLenum type, const void* p) {
    if (const GLenum kind = edit(t); kind == GL_TEXTURE_CUBE_MAP) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(z), level, x, y, w, h, format, type, p);
    else glTexSubImage3D(kind, level, x, y, z, w, h, d, format, type, p);
}
void glCompressedTextureSubImage3D(GLuint t, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum format, GLsizei n, const void* p) {
    if (const GLenum kind = edit(t); kind == GL_TEXTURE_CUBE_MAP) glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(z), level, x, y, w, h, format, n, p);
    else glCompressedTexSubImage3D(kind, level, x, y, z, w, h, d, format, n, p);
}
void glTextureParameteri(GLuint t, GLenum name, GLint value) { glTexParameteri(edit(t), name, value); }
void glTextureParameteriv(GLuint t, GLenum name, const GLint* v) {
    const GLenum kind = edit(t);
    if (name != GL_TEXTURE_SWIZZLE_RGBA) return glTexParameteri(kind, name, *v);
    glTexParameteri(kind, GL_TEXTURE_SWIZZLE_R, v[0]), glTexParameteri(kind, GL_TEXTURE_SWIZZLE_G, v[1]), glTexParameteri(kind, GL_TEXTURE_SWIZZLE_B, v[2]), glTexParameteri(kind, GL_TEXTURE_SWIZZLE_A, v[3]);
}
void glBindTextureUnit(GLuint unit, GLuint t) { glActiveTexture(GL_TEXTURE0 + unit), glBindTexture(kind_of_texture(t), t); }
void glCreateSamplers(GLsizei n, GLuint* out) { glGenSamplers(n, out); }

// A framebuffer is changed as the one to read from; only its list of buffers needs it to be the one drawn to.
void glCreateFramebuffers(GLsizei n, GLuint* out) { glGenFramebuffers(n, out); }
void glNamedFramebufferTextureLayer(GLuint f, GLenum at, GLuint t, GLint level, GLint layer) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, f);
    const GLenum kind = kind_of_texture(t);
    if (kind == GL_TEXTURE_2D || kind == GL_TEXTURE_CUBE_MAP) glFramebufferTexture2D(GL_READ_FRAMEBUFFER, at, kind == GL_TEXTURE_2D ? kind : GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(layer), t, level);
    else glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, at, t, level, layer);
}
void glNamedFramebufferTexture(GLuint f, GLenum at, GLuint t, GLint level) { glNamedFramebufferTextureLayer(f, at, t, level, 0); }
void glNamedFramebufferDrawBuffers(GLuint f, GLsizei n, const GLenum* buffers) { glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f), glDrawBuffers(std::min(n, es.draw_buffers), buffers); }
void glNamedFramebufferReadBuffer(GLuint f, GLenum buffer) { glBindFramebuffer(GL_READ_FRAMEBUFFER, f), glReadBuffer(buffer); }
GLenum glCheckNamedFramebufferStatus(GLuint f, GLenum) { return glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f), glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER); }
void glBlitNamedFramebuffer(GLuint from, GLuint to, GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield what, GLenum filter) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to), glBlitFramebuffer(a, b, c, d, e, f, g, h, what, filter);
}
void glClearNamedFramebufferfv(GLuint f, GLenum what, GLint i, const GLfloat* v) { glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f), glClearBufferfv(what, i, v); }
void glClearNamedFramebufferiv(GLuint f, GLenum what, GLint i, const GLint* v) { glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f), glClearBufferiv(what, i, v); }
void glClearNamedFramebufferfi(GLuint f, GLenum what, GLint i, GLfloat depth, GLint stencil) { glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f), glClearBufferfi(what, i, depth, stencil); }

void glCreateBuffers(GLsizei n, GLuint* out) { glGenBuffers(n, out); }
void glCreateVertexArrays(GLsizei n, GLuint* out) { glGenVertexArrays(n, out); }
void glNamedBufferStorage(GLuint b, GLsizeiptr size, const void* data, GLbitfield flags) {
    glBindBuffer(GL_COPY_WRITE_BUFFER, b);
    if (flags && es.buffer_storage) es.buffer_storage(GL_COPY_WRITE_BUFFER, size, data, flags);
    else glBufferData(GL_COPY_WRITE_BUFFER, size, data, flags ? GL_STREAM_DRAW : GL_STATIC_DRAW);
}
