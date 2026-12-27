#pragma once

#include <memory>

struct SDL_Window;

namespace mhf::psp {

// Windows only: puts the pictures OpenGL draws on the window through a DXGI flip-model swap chain (WGL_NV_DX_interop2) in place of
// SwapBuffers. SwapBuffers copies into the desktop's own picture of the window, and to do so waits for the GPU to finish each one: at
// 180 pictures per second and a high resolution, that wait is longer than what is left to draw the next. This one hands the picture
// over and goes on.
//
// Used by one thread, with its OpenGL context current. From the first picture on, the window takes no SwapBuffers.
class DxWindow {
public:
    // Null when the driver cannot do it, or is not one this has been tested with: SwapBuffers then.
    static std::unique_ptr<DxWindow> open(SDL_Window *window);
    virtual ~DxWindow() = default;

    // The framebuffer the next picture is drawn to, as if it were the window's, for a window of this size. 0: it failed.
    virtual unsigned begin(int width, int height) = 0;
    // Shows it. False: it failed, for good.
    virtual bool present() = 0;
};

} // namespace mhf::psp
