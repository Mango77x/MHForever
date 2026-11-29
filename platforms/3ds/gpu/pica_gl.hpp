#pragma once

#include "pica.hpp"
#include "screen_layout.hpp"
#include "texture_pack.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mhf::ctr {

// The PICA200's fill stage on OpenGL 3.3 (docs/15-mh4u-plan.md, G2). Vertices come shaded from Pica; here triangles are
// drawn into textures that stand for the buffers the title draws to, through one fragment shader that does what the
// combiners, fragment lighting, fog and the procedural texture do in pica_raster.cpp. A buffer only goes back to guest
// memory when something reads it there, and what the screens show goes from here to the window without passing by it.
class PicaGl final : public Pica::Backend {
public:
    // `window` is the SDL_Window, made for OpenGL. Throws std::runtime_error when the driver cannot do it. `scale`
    // multiplies the size of everything drawn.
    PicaGl(void* window, GuestMemory& memory, std::function<std::uint32_t(std::uint32_t)> to_virtual, int scale);
    ~PicaGl() override;

    void begin_list() override;
    void end_list() override;
    Pica::TableRows capture(Pica::ProcTex& proctex, Pica::LightTables& lights, Pica::FogTable& fog) override;
    void draw(const Pica::DrawInput& input) override;
    Pica::Vertex* vertex_room(std::size_t count) override;
    void flush(std::uint32_t physical, std::uint32_t size) override;
    void invalidate(std::uint32_t physical, std::uint32_t size) override;
    bool transfer(const Pica::Transfer& transfer) override;

    // Whether the framebuffer at an address is a picture kept here.
    [[nodiscard]] bool shows(std::uint32_t physical) const;
    // One of the screens: the framebuffer's address when shows() says so, or else `width` x `height` RGB bytes.
    struct Screen {
        std::uint32_t physical{};
        const std::uint8_t* rgb{};
        int width{};
        int height{};
    };
    // Shows the screens where `placement` puts them (screen_layout.hpp) and swaps the window.
    void present(const Screen& top, const Screen& bottom, const ScreenPlacement& placement);
    // The picture of a framebuffer as RGB bytes, top row first, at the size it was drawn.
    std::vector<std::uint8_t> read_screen(std::uint32_t physical, int& width, int& height);
    // The next present() also writes the whole window, as it is shown, to a PPM file (developers).
    void dump_window(const std::string& path);
    // Textures from a pack in Azahar's format in place of the title's, and the title's written out as Azahar names them
    // (texture_pack.hpp). Either may be null; both must outlive this.
    void set_texture_pack(TexturePack* pack);
    void set_texture_dump(TextureDump* dump);
    // What the graphics card was asked to do since the last call, for developers.
    std::string take_stats();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mhf::ctr
