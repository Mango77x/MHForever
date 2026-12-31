#include "side_context.hpp"

#if defined(__ANDROID__)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

namespace mhf::wiiu {
#if defined(__ANDROID__)
// An app has one window: the others draw with a surface of one pixel that is nowhere.
bool SideContext::make(SDL_Window*, SDL_GLContext) {
    const EGLDisplay display = eglGetCurrentDisplay();
    const EGLContext own = eglGetCurrentContext();
    if (display == EGL_NO_DISPLAY || own == EGL_NO_CONTEXT) return false;
    EGLint id = 0, count = 0;
    eglQueryContext(display, own, EGL_CONFIG_ID, &id);
    const EGLint wanted[] = {EGL_CONFIG_ID, id, EGL_NONE};
    EGLConfig config{};
    if (eglChooseConfig(display, wanted, &config, 1, &count) != EGL_TRUE || count < 1) return false;
    const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 2, EGL_NONE};
    const EGLContext context = eglCreateContext(display, config, own, version);
    if (context == EGL_NO_CONTEXT) return false;
    const EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    display_ = display, context_ = context, surface_ = eglCreatePbufferSurface(display, config, size);  // none is fine too, where the driver allows it
    return true;
}
bool SideContext::use() { return eglMakeCurrent(display_, surface_, surface_, context_) == EGL_TRUE; }
void SideContext::leave() { eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT), eglReleaseThread(); }
#else
bool SideContext::make(SDL_Window* window, SDL_GLContext own) {
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    unseen_ = SDL_CreateWindow("", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    context_ = unseen_ ? SDL_GL_CreateContext(unseen_) : nullptr;
    return context_ && SDL_GL_MakeCurrent(window, own);
}
bool SideContext::use() { return SDL_GL_MakeCurrent(unseen_, context_); }
void SideContext::leave() { SDL_GL_MakeCurrent(unseen_, nullptr); }
#endif
}  // namespace mhf::wiiu
