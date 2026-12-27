#pragma once

// Hardware drawing behind the GE (docs/05-runtime-hle.md §6).
//
// The Ge class keeps doing everything the PSP does before rasterization (list processing, vertex decoding,
// transform, lighting, near-plane clipping, viewport mapping). With a backend installed, the resulting screen-space
// primitives go to the backend instead of the software rasterizer; the backend reads the rest of the draw state
// (textures, blending, tests, framebuffer) from the GE registers through the Ge it is given.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace mhf::psp::gpu {

class Ge;
struct Vertex;

// What a drawing command is, for frame interpolation: what it reads (its identity from one frame to the next) and the
// matrices it is drawn with (column-major, as the GE holds them: world and view 4x3, the projection 4x4).
struct DrawInfo {
    std::uint32_t vertex_address{}, index_address{}, vertex_type{}, texture_address{}, count{};
    // The layer the draw is in, for a display list that starts with a table of layers (how Monster Hunter sorts its
    // 2D, see Ge::run): the entry it was reached from. kNoLayer before the first of them, or without a table.
    std::uint32_t layer{kNoLayer};
    static constexpr std::uint32_t kNoLayer = 0xFFFFu;
    std::uint8_t primitive{};
    bool through{}; // 2D: screen coordinates, no matrices
    bool clear{};   // clear mode
    std::uint32_t target{}; // the framebuffer drawn into (its offset in VRAM)
    std::array<float, 12> world{}, view{};
    std::array<float, 16> projection{};
    std::array<float, 8> viewport{}; // x, y, z scale; x, y, z centre; the screen offset x, y
};

class Backend {
public:
    virtual ~Backend() = default;

    // Screen-space vertices: x, y in framebuffer pixels, z in 0..65535, w = 1/w for perspective correction (1 in
    // through mode), u, v normalized (through mode: texels), colors 0..255, fog 0..1.
    virtual void triangle(const Ge &ge, const Vertex &a, const Vertex &b, const Vertex &c) = 0;
    // A 3D triangle as the GE has it before clipping and culling (clip-space vertices, with their world positions),
    // for frame interpolation; triangle() follows for what of it reaches the screen.
    virtual void triangle_unclipped(const Ge &ge, const Vertex &a, const Vertex &b, const Vertex &c) {
        (void)ge;
        (void)a;
        (void)b;
        (void)c;
    }
    // The 3D triangles of a command that need no clipping, all at once: three `corners` each, which are indexes into `clip` (the
    // vertices as triangle_unclipped() takes them) and `screen` (as triangle() does). The ones outside the GE's drawing area
    // (`outside`, one per triangle) only go to the first. The same as calling the two for each in turn, which is what it does here.
    struct Triangles {
        const Vertex *clip{}, *screen{};
        const std::uint32_t *corners{};
        const std::uint8_t *outside{};
        std::size_t count{};    // triangles
        std::size_t vertices{}; // how many there are to index
    };
    virtual void triangles(const Ge &ge, const Triangles &all);
    // A drawing command starts (called even when nothing of it reaches the screen).
    virtual void draw_started(const DrawInfo &draw) { (void)draw; }
    // Axis-aligned rectangle between two corners; color, depth and fog come from `b`.
    virtual void sprite(const Ge &ge, const Vertex &a, const Vertex &b) = 0;
    // A block transfer (GE copy between memory rectangles) has been performed in guest memory.
    virtual void block_transfer(std::uint32_t src, std::uint32_t src_stride, std::uint32_t sx, std::uint32_t sy,
                                std::uint32_t dst, std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy,
                                std::uint32_t width, std::uint32_t height, std::uint32_t bytes_per_pixel) = 0;
    // The current display list has ended (or stalled): submit pending work.
    virtual void flush() = 0;
    // The game asked to show the framebuffer at `address` (VRAM, as given to sceDisplaySetFrameBuf).
    virtual void present(std::uint32_t address, std::uint32_t stride, std::uint32_t pixel_format) = 0;

    // For backends that show more than one picture per flip (frame interpolation): when `tick` should be called next
    // (on the steady clock), or nothing. Called on the thread that owns the backend, between display lists. `waited`: how
    // long that thread has just had nothing to do. `tick_time`: how long the pictures drawn on the backend's own account
    // inside a display list have taken, in total.
    [[nodiscard]] virtual std::optional<std::chrono::steady_clock::time_point> next_wakeup() const { return std::nullopt; }
    virtual void tick() {}
    virtual void waited(std::chrono::steady_clock::duration time) { (void)time; }
    [[nodiscard]] virtual std::chrono::steady_clock::duration tick_time() const { return {}; }
};

} // namespace mhf::psp::gpu
