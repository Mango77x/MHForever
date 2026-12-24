#pragma once

// The window's side of the graphics card: two OpenGL contexts that share their objects, one for the console's renderer on
// its own thread and one that shows its pictures and what the program draws over them.

#include "runtime/gs/gs_gpu_renderer.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mhf::ps2 {

class Screen {
public:
    // For the window (an SDL_Window made for OpenGL). Throws std::runtime_error when the card cannot do it.
    explicit Screen(void* window);
    ~Screen();
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

    [[nodiscard]] std::unique_ptr<GSGpuRenderer> make_renderer(int scale);

    // An image over the picture (premultiplied RGBA), at these fractions of the window, with the rest darkened by `dim`
    // (0 to 1). Empty pixels take it down.
    void set_overlay(const std::vector<std::uint32_t>& pixels, int width, int height, const float place[4], float dim);

    // How many pictures a second the screen the window is on shows; 0 when it does not say.
    [[nodiscard]] float refresh_rate() const;

    // Shows `picture` as a television would, 4:3 (`stretch` times as wide), in a window of this many pixels.
    void present(const GSGpuRenderer::Picture& picture, float stretch, int window_width, int window_height);
    // The same into a PPM file, for tests: a hidden window has nothing to read back.
    bool dump(const std::string& path, const GSGpuRenderer::Picture& picture, float stretch, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mhf::ps2
