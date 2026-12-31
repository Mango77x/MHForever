// An OpenGL context that shows nothing and shares its objects with the window's: one for the thread that draws and one for
// the thread that makes programs, while the window belongs to the thread that shows the pictures.
#pragma once
#include <SDL3/SDL.h>

namespace mhf::wiiu {
class SideContext {
public:
    bool make(SDL_Window* window, SDL_GLContext own);  // with the window's context current, which it stays
    bool use();                                        // by the thread that keeps it
    void leave();

private:
#if defined(__ANDROID__)
    void *display_ = nullptr, *context_ = nullptr, *surface_ = nullptr;
#else
    SDL_Window* unseen_ = nullptr;
    SDL_GLContext context_ = nullptr;
#endif
};
}  // namespace mhf::wiiu
