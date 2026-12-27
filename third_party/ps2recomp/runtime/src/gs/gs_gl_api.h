#pragma once

// The OpenGL functions the renderer uses, found at run time on the context the host made: OpenGL 3.3, or OpenGL ES 3.0
// (MHF_GLES), which has one of them under another shape.

#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL_opengl.h>

#include <cstring>
#include <functional>
#include <string>

#define PS2_GL_FUNCTIONS(X) \
    X(ActiveTexture) X(AttachShader) X(BindBuffer) X(BindFramebuffer) X(BindSampler) X(BindTexture) \
    X(BindVertexArray) X(BlendEquationSeparate) X(BlendFuncSeparate) X(BlitFramebuffer) X(BufferData) X(Clear) \
    X(ClearColor) X(ClientWaitSync) X(ColorMask) X(CompileShader) X(CompressedTexImage2D) X(CreateProgram) X(CreateShader) \
    X(DeleteFramebuffers) X(DeleteSync) X(DeleteTextures) X(DepthFunc) X(DepthMask) X(Disable) X(DrawArrays) \
    X(Enable) X(EnableVertexAttribArray) X(FenceSync) X(Flush) X(FramebufferTexture2D) \
    X(GenBuffers) X(GenFramebuffers) X(GenSamplers) X(GenTextures) X(GenVertexArrays) X(GenerateMipmap) X(GetError) \
    X(GetProgramInfoLog) X(GetProgramiv) X(GetShaderInfoLog) X(GetShaderiv) X(GetString) X(GetUniformLocation) \
    X(LinkProgram) X(ReadPixels) X(SamplerParameteri) X(Scissor) X(ShaderSource) X(TexImage2D) X(TexParameteri) \
    X(TexSubImage2D) X(Uniform1f) X(Uniform1i) X(Uniform2f) X(Uniform2i) X(Uniform3f) X(Uniform3i) X(Uniform4f) X(Uniform4fv) \
    X(UseProgram) X(VertexAttribPointer) X(Viewport) X(WaitSync)

// Not every OpenGL ES has these: null then, all of them.
#define PS2_GL_TIMER_FUNCTIONS(X) X(BeginQuery) X(EndQuery) X(GenQueries) X(GetQueryObjectuiv) X(GetQueryObjectui64v)

#if defined(MHF_GLES)
#define PS2_GL_OWN_FUNCTIONS(X) X(ClearDepthf)
#else
#define PS2_GL_OWN_FUNCTIONS(X) X(ClearDepth)
#endif

namespace ps2_gl
{
#define X(name) inline decltype(&::gl##name) name = nullptr;
    PS2_GL_FUNCTIONS(X)
    PS2_GL_OWN_FUNCTIONS(X)
    PS2_GL_TIMER_FUNCTIONS(X)
#undef X

#if defined(MHF_GLES)
    inline void ClearDepth(double depth) { ClearDepthf(static_cast<GLfloat>(depth)); }
#endif

    // `find` gives a function by name (SDL_GL_GetProcAddress). False when one is missing.
    inline bool load(const std::function<void *(const char *)> &find)
    {
        bool all = true;
#define X(name)                                                              \
    name = reinterpret_cast<decltype(name)>(find("gl" #name));               \
    all = all && name != nullptr;
        PS2_GL_FUNCTIONS(X)
        PS2_GL_OWN_FUNCTIONS(X)
#undef X
        if (!all)
            return false;
#if defined(MHF_GLES)
        const auto *extensions = reinterpret_cast<const char *>(GetString(GL_EXTENSIONS));
        const bool timers = extensions && std::strstr(extensions, "GL_EXT_disjoint_timer_query") != nullptr;
        constexpr const char *kSuffix = "EXT";
#else
        constexpr bool timers = true;
        constexpr const char *kSuffix = "";
#endif
        bool found = timers;
#define X(name)                                                                                                 \
    name = timers ? reinterpret_cast<decltype(name)>(find((std::string("gl" #name) + kSuffix).c_str())) : nullptr; \
    found = found && name != nullptr;
        PS2_GL_TIMER_FUNCTIONS(X)
#undef X
        if (!found)
            BeginQuery = nullptr;
        return true;
    }
}
