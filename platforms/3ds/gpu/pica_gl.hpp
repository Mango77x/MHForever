#pragma once

#include "pica.hpp"

#include <cstdint>
#include <memory>

namespace mhf::ctr {

// The PICA200's fill stage on OpenGL 3.3 (docs/15-mh4u-plan.md, G2). Vertices come shaded from Pica; here triangles are
// drawn into textures that stand for the buffers the title draws to, through one fragment shader that does what the
// combiners, fragment lighting, fog and the procedural texture do in pica_raster.cpp. A buffer only goes back to guest
// memory when something reads it there.
class PicaGl final : public Pica::Backend {
public:
    // `window` is the SDL_Window, made for OpenGL. Throws std::runtime_error when the driver cannot do it. `scale`
    // multiplies the size of everything drawn.
    PicaGl(void* window, GuestMemory& memory, std::function<std::uint32_t(std::uint32_t)> to_virtual, int scale);
    ~PicaGl() override;

    void begin_list() override;
    void draw(const Pica::DrawInput& input) override;
    void flush(std::uint32_t physical, std::uint32_t size) override;
    void invalidate(std::uint32_t physical, std::uint32_t size) override;

    // Shows `width` x `height` pixels, red in the low byte, top row first, over the whole window.
    void present(const std::uint32_t* pixels, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mhf::ctr
