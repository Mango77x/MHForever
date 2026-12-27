#pragma once

// PSP Graphics Engine: display-list processor and software renderer (docs/05-runtime-hle.md §6).
//
// The software renderer is the reference implementation: it draws straight into guest VRAM, so every framebuffer
// effect a game relies on (render to texture, block transfers, reading back) behaves like the hardware. A Vulkan
// backend will later replace the drawing part behind the same state.

#include "backend.hpp"
#include "four.hpp"
#include "psprecomp/guest_memory.hpp"

#include <array>
#include <cstring>
#include <cstdint>
#include <functional>
#include <vector>

namespace mhf::psp::gpu {

struct Matrix43 {
    std::array<float, 12> m{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; // column-major 4x3 (as uploaded)
};
struct Matrix44 {
    std::array<float, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

// A matrix with its columns in fours, so that a product is four equal sums the compiler can do at once.
struct Columns {
    float c[4][4]{};
    void set(const Matrix43 &m) {
        for (std::size_t i = 0; i < 4; ++i) {
            for (std::size_t j = 0; j < 3; ++j) c[i][j] = m.m[i * 3 + j];
        }
    }
    void set(const Matrix44 &m) {
        for (std::size_t i = 0; i < 4; ++i) {
            for (std::size_t j = 0; j < 4; ++j) c[i][j] = m.m[i * 4 + j];
        }
    }
    // A position (w = 1), and a direction, which the translation does not move.
    [[nodiscard]] Four point(const float in[3]) const {
        return Four::all(in[0]) * Four::load(c[0]) + Four::all(in[1]) * Four::load(c[1]) + Four::all(in[2]) * Four::load(c[2]) + Four::load(c[3]);
    }
    [[nodiscard]] Four direction(const float in[3]) const {
        return Four::all(in[0]) * Four::load(c[0]) + Four::all(in[1]) * Four::load(c[1]) + Four::all(in[2]) * Four::load(c[2]);
    }
};

struct Vertex {
    float x{}, y{}, z{}, w{1};  // clip space (or screen space in through mode)
    float u{}, v{};             // texture coordinates (normalized, or texels in through mode)
    float r{}, g{}, b{}, a{};   // primary color 0..255
    float sr{}, sg{}, sb{};     // secondary (specular) color
    float fog{1};
    // For frame interpolation in backends: the position before the view matrix, and the guest address the vertex was
    // read from (0 when it was made up by clipping, or for lines and points).
    float world[3]{};
    bool has_world{};
    std::uint32_t source{};
};

// Called for SIGNAL and FINISH commands: (is_finish, value).
using ListEvent = std::function<void(bool finish, std::uint32_t value)>;

class Ge {
public:
    explicit Ge(psprecomp::GuestMemory &memory);

    struct ListResult {
        std::uint32_t pc{};
        bool ended{};
        bool stalled{};
    };
    // Executes commands from `pc` until END or until `stall` (0 = none) is reached.
    ListResult run(std::uint32_t pc, std::uint32_t stall, const ListEvent &on_event);

    // Statistics for logs and tests.
    struct Stats {
        std::uint64_t commands{}, primitives{}, vertices{}, pixels{}, transfers{};
        // Host time inside drawing commands: decoding and transforming vertices, and the rest (assembling primitives,
        // clipping, handing triangles to the backend).
        std::uint64_t transform_ns{}, assemble_ns{};
    };
    [[nodiscard]] const Stats &stats() const noexcept { return stats_; }
    [[nodiscard]] std::uint32_t reg(std::uint32_t cmd) const noexcept { return regs_[cmd & 0xFF]; }

    // Hardware drawing: with a backend installed, rasterization goes there instead of guest VRAM.
    void set_backend(Backend *backend) noexcept { backend_ = backend; }
    [[nodiscard]] Backend *backend() const noexcept { return backend_; }
    // For tests: every vertex through decode_vertex() and transform(), and every triangle's vertices to the screen again.
    void set_reference_vertices(bool on) noexcept { reference_vertices_ = on; }

    // The current texture (level 0), for backends.
    struct TextureInfo {
        std::uint32_t address{}, stride{}, format{}, width{}, height{}, bytes{};
        bool swizzled{};
    };
    [[nodiscard]] TextureInfo texture_info() const;
    // Decodes level 0 into width*height ABGR8888 texels (CLUT, swizzling and DXT resolved).
    void decode_texture(std::uint32_t *out) const;
    // Hash of the texture bytes, and of the palette for indexed formats; changes when the texture would look different.
    // `texels` (optional) gets the hash of its bytes alone, without the palette.
    [[nodiscard]] std::uint64_t texture_hash(std::uint64_t *texels = nullptr) const;
    // A hash of the colours the palette gives a 4-bit or 8-bit texture (0 for any other): what tells apart the same texture
    // drawn with several palettes.
    [[nodiscard]] std::uint64_t palette_hash() const;
    // For texture packs (frontend/texture_pack.hpp): guest memory as the host sees it (nullptr unless all `length`
    // bytes are mapped), and the palette as the loads left it, with the bytes the last load wrote and the most any
    // load wrote.
    [[nodiscard]] const std::uint8_t *guest_bytes(std::uint32_t address, std::uint32_t length) const noexcept {
        return host(address, length);
    }
    [[nodiscard]] const std::uint8_t *clut_bytes() const noexcept { return reinterpret_cast<const std::uint8_t *>(clut_.data()); }
    [[nodiscard]] std::uint32_t clut_last_bytes() const noexcept { return clut_last_bytes_; }
    [[nodiscard]] std::uint32_t clut_max_bytes() const noexcept { return clut_max_bytes_; }
    // Incremented whenever the palette is reloaded.
    [[nodiscard]] std::uint64_t clut_generation() const noexcept { return clut_generation_; }
    // The colour (ABGR8888) entry `index` of the palette gives, as the current CLUT format reads it.
    [[nodiscard]] std::uint32_t clut_lookup(std::uint32_t index) const;
    // The current camera, for backends that place vertices again (frame interpolation).
    [[nodiscard]] const Matrix43 &view_matrix() const noexcept { return view_; }
    [[nodiscard]] const Matrix44 &proj_matrix() const noexcept { return proj_; }
    // Incremented whenever the view or projection matrix, the viewport or the screen offset is written.
    [[nodiscard]] std::uint64_t camera_generation() const noexcept { return camera_generation_; }

private:
    ListResult run_commands(std::uint32_t pc, std::uint32_t stall, const ListEvent &on_event);
    void execute(std::uint32_t word, std::uint32_t pc);
    void draw_primitive(std::uint32_t data);
    void draw_bezier_or_spline(std::uint32_t cmd, std::uint32_t data);
    void block_transfer(std::uint32_t data);
    void load_clut(std::uint32_t data);

    // Vertex pipeline.
    struct DecodedVertex {
        float pos[3]{}, uv[2]{}, color[4]{255, 255, 255, 255}, normal[3]{}, weights[8]{};
        bool has_color{};
        bool has_normal{};
    };
    [[nodiscard]] DecodedVertex decode_vertex(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t vertex_size() const;
    [[nodiscard]] Vertex transform(const DecodedVertex &in) const;
    void light(const float world_pos[3], const float world_normal[3], Vertex &out, const DecodedVertex &in) const;
    // Lighting's values that do not change within a draw (registers are only written between draws), worked out once
    // by draw_primitive instead of once per vertex: the same operations in the same order, so the colours are the same.
    struct LightSetup {
        float ambient[4]{}, diffuse[4]{}, specular[4]{}, emissive[4]{}, global[4]{};
        std::uint32_t update{};
        bool reverse_normal{}, separate{};
        float shininess{};
        struct Light {
            bool on{};
            unsigned kind{}, comp{};
            float lp[3]{}, ld[3]{}, att[3]{}, cutoff{}, spot_exp{};
            float lac[4]{}, ldc[4]{}, lsc[4]{};
            float direction[3]{}; // a directional light's L, normalized
            // Its ambient and diffuse colours times the material's, when no vertex brings its own (fast_light).
            float ambient_part[4]{}, diffuse_part[4]{};
        } lights[4];
        float base[4]{}; // what the colour starts from, likewise
    };
    void prepare_lighting();
    LightSetup light_setup_;
    // light(), with three colours worked out at once.
    void fast_light(const float world_pos[3], const float world_normal[3], Vertex &out, const float *color) const;

    // The same vertices as decode_vertex() and transform(), in the same order of operations, with what does not change
    // within a draw (the vertex format, the registers, the matrices) worked out once for all of them. Vertices with morph
    // targets or outside memory still go through the two above.
    struct VertexSetup {
        std::uint32_t vertex_type{~0u}; // the format the next ones were worked out for
        std::uint32_t size{}, tc_at{}, color_at{}, normal_at{}, pos_at{}, weight_at{};
        unsigned tc{}, color{}, normal{}, pos{}, weight{}, weights{}, map{}, map_source{};
        bool through{}, morphs{}, lighting{}, fog{};
        float scale_u{}, scale_v{}, offset_u{}, offset_v{}, fog1{}, fog2{};
        float material[4]{};
        float view_scale[3]{}, view_centre[3]{}, screen_offset[2]{}; // the viewport
        Columns world, view, proj, texgen;
        Columns bones[8];
    };
    // Monster Hunter draws a busy village in more than eight thousand pieces of a handful of vertices: what one draw worked
    // out is kept for the next ones, until a command changes what it came from (a bit per group here; `bones`: one each).
    enum : std::uint32_t { kNewRegisters = 1u, kNewWorld = 2u, kNewView = 4u, kNewProjection = 8u, kNewTexgen = 16u, kNewAll = 31u };
    std::uint32_t changed_{kNewAll}, changed_bones_{0xFFu};
    VertexSetup setup_;
    void update_setup();
    void fast_vertex(const VertexSetup &s, const std::uint8_t *p, Vertex &out) const;
    void fast_vertices(std::uint32_t vaddr, std::uint32_t iaddr, unsigned index_format, unsigned count);
    // verts_ on the screen, each worked out once however many triangles share it, and whether it can be drawn without
    // clipping (a triangle with a vertex that is not in front of the near plane goes to draw_triangle).
    enum class Place : std::uint8_t { Clip, Outside, Inside };
    void place_vertices(unsigned count);
    void draw_placed(unsigned a, unsigned b, unsigned c);
    void send_corners(); // the triangles draw_placed() has collected, to the backend

    // Rasterizer.
    void draw_triangle(const Vertex &a, const Vertex &b, const Vertex &c);
    void draw_triangle_screen(const Vertex &a, const Vertex &b, const Vertex &c);
    void draw_sprite(const Vertex &a, const Vertex &b);
    void draw_line(const Vertex &a, const Vertex &b);
    void draw_point(const Vertex &p);
    [[nodiscard]] Vertex to_screen(const Vertex &clip) const;
    void shade_pixel(int x, int y, float z, float u, float v, const float color[4], const float secondary[3], float fog);

    // Textures.
    void sample_texture(float u, float v, float out[4]) const;
    [[nodiscard]] std::uint32_t fetch_texel(int level, int x, int y) const;

    // Framebuffer access.
    [[nodiscard]] std::uint32_t read_pixel(int x, int y) const;
    void write_pixel(int x, int y, std::uint32_t abgr, std::uint32_t write_mask);


    Backend *backend_{};
    std::uint64_t clut_generation_{};
    mutable std::array<std::uint64_t, 4> palette_hash_{}; // palette_hash's last answer and what it was worked out from
    std::uint32_t clut_last_bytes_{}, clut_max_bytes_{};
    std::uint64_t camera_generation_{};

    // Direct access to guest RAM and EDRAM for the hot paths (vertices, texels, pixels): no bounds exceptions, an
    // address outside both reads 0 and ignores writes, like the open bus of the real GE would at worst.
    std::uint8_t *ram_{};
    std::uint32_t ram_size_{};
    std::uint8_t *vram_{};
    [[nodiscard]] std::uint8_t *host(std::uint32_t address, std::uint32_t length) const noexcept {
        const std::uint32_t c = address & 0x1FFFFFFFu;
        const std::uint32_t r = c - 0x08000000u;
        if (r < ram_size_ && length <= ram_size_ - r) return ram_ + r;
        const std::uint32_t v = c - 0x04000000u;
        if (v < 0x00800000u) {
            const std::uint32_t o = v & 0x001FFFFFu; // four mirrors of the 2 MiB EDRAM
            if (length <= 0x00200000u - o) return vram_ + o;
        }
        return nullptr;
    }
    [[nodiscard]] std::uint8_t rd8(std::uint32_t a) const noexcept {
        const std::uint8_t *p = host(a, 1);
        return p != nullptr ? *p : 0u;
    }
    [[nodiscard]] std::uint16_t rd16(std::uint32_t a) const noexcept {
        std::uint16_t v = 0;
        if (const std::uint8_t *p = host(a, 2)) std::memcpy(&v, p, 2);
        return v;
    }
    [[nodiscard]] std::uint32_t rd32(std::uint32_t a) const noexcept {
        std::uint32_t v = 0;
        if (const std::uint8_t *p = host(a, 4)) std::memcpy(&v, p, 4);
        return v;
    }
    void wr8(std::uint32_t a, std::uint8_t v) const noexcept {
        if (std::uint8_t *p = host(a, 1)) *p = v;
    }
    void wr16(std::uint32_t a, std::uint16_t v) const noexcept {
        if (std::uint8_t *p = host(a, 2)) std::memcpy(p, &v, 2);
    }
    void wr32(std::uint32_t a, std::uint32_t v) const noexcept {
        if (std::uint8_t *p = host(a, 4)) std::memcpy(p, &v, 4);
    }
    std::array<std::uint32_t, 256> regs_{};
    Matrix43 world_, view_, texgen_;
    std::array<Matrix43, 8> bones_{};
    Matrix44 proj_;
    unsigned world_i_{}, view_i_{}, proj_i_{}, texgen_i_{}, bone_i_{};
    std::array<float, 8> morph_{1, 0, 0, 0, 0, 0, 0, 0};
    std::uint32_t base_{}, offset_{};
    std::uint32_t layers_start_{}, layers_end_{}, layer_{DrawInfo::kNoLayer}; // the list's table of layers (see run)
    static constexpr std::uint32_t kMaxLayers = 256u;
    std::vector<std::uint32_t> call_stack_;
    std::array<std::uint32_t, 256> clut_{};
    std::vector<Vertex> verts_; // draw_primitive's vertices, kept between draws so that a draw allocates nothing
    std::vector<Vertex> placed_; // verts_ on the screen (place_vertices)
    std::vector<Place> places_;
    std::size_t placed_count_{};
    std::vector<std::uint32_t> corners_; // triangles for the backend, three vertices each, and which are outside
    std::vector<std::uint8_t> outside_;
    bool reference_vertices_{};
    Stats stats_;
};

// float24 → float (GE "float" parameters carry the top 24 bits of an IEEE single).
[[nodiscard]] float float24(std::uint32_t data);

} // namespace mhf::psp::gpu
