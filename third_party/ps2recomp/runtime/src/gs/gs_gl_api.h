#pragma once

// The OpenGL 3.3 functions the renderer uses, found at run time on the context the host made.

#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL_opengl.h>

#include <functional>

#define PS2_GL_FUNCTIONS(X) \
    X(ActiveTexture) X(AttachShader) X(BindBuffer) X(BindFramebuffer) X(BindSampler) X(BindTexture) \
    X(BindVertexArray) X(BlendEquationSeparate) X(BlendFuncSeparate) X(BlitFramebuffer) X(BufferData) X(Clear) \
    X(ClearColor) X(ClearDepth) X(ClientWaitSync) X(ColorMask) X(CompileShader) X(CreateProgram) X(CreateShader) \
    X(DeleteFramebuffers) X(DeleteSync) X(DeleteTextures) X(DepthFunc) X(DepthMask) X(Disable) X(DrawArrays) \
    X(DrawBuffer) X(Enable) X(EnableVertexAttribArray) X(FenceSync) X(Flush) X(FramebufferTexture2D) \
    X(GenBuffers) X(GenFramebuffers) X(GenSamplers) X(GenTextures) X(GenVertexArrays) X(GetError) \
    X(GetProgramInfoLog) X(GetProgramiv) X(GetShaderInfoLog) X(GetShaderiv) X(GetString) X(GetUniformLocation) \
    X(LinkProgram) X(ReadPixels) X(SamplerParameteri) X(Scissor) X(ShaderSource) X(TexImage2D) X(TexParameteri) \
    X(TexSubImage2D) X(Uniform1f) X(Uniform1i) X(Uniform2f) X(Uniform2i) X(Uniform3f) X(Uniform3i) X(Uniform4f) X(Uniform4fv) \
    X(UseProgram) X(VertexAttribPointer) X(Viewport) X(WaitSync)

namespace ps2_gl
{
#define X(name) inline decltype(&::gl##name) name = nullptr;
    PS2_GL_FUNCTIONS(X)
#undef X

    // `find` gives a function by name (SDL_GL_GetProcAddress). False when one is missing.
    inline bool load(const std::function<void *(const char *)> &find)
    {
        bool all = true;
#define X(name)                                                              \
    name = reinterpret_cast<decltype(name)>(find("gl" #name));               \
    all = all && name != nullptr;
        PS2_GL_FUNCTIONS(X)
#undef X
        return all;
    }
}
