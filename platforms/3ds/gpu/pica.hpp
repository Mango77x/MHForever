#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace mhf::ctr {

class GuestMemory;

// The 3DS's GPU, the PICA200, in software (docs/15-mh4u-plan.md, M2): command lists write its registers and start
// draws; a draw fetches vertices, runs the vertex shader, clips, and fills triangles through the texture units, the
// combiners and the output merger into buffers in guest memory.
class Pica {
public:
    using Vec4 = std::array<float, 4>;

    struct Counters {
        std::uint64_t lists{};
        std::uint64_t draws{};
        std::uint64_t triangles{};
        std::uint64_t pixels{};
        std::uint64_t skipped{}; // draws left out: a geometry shader, or a buffer outside memory
    };

    // `to_virtual` turns the physical addresses the GPU works with into the guest's.
    Pica(GuestMemory& memory, std::function<std::uint32_t(std::uint32_t)> to_virtual);

    // Runs the command list at a physical address, `size` bytes long.
    void run_list(std::uint32_t physical, std::uint32_t size);

    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }

    struct Emitter;

    // One shader unit: its program, operand descriptors and uniforms (pica_shader.cpp).
    struct ShaderUnit {
        std::array<std::uint32_t, 512> program{};
        std::array<std::uint32_t, 128> descriptors{};
        std::array<Vec4, 96> floats{};
        std::array<std::array<std::uint8_t, 4>, 4> integers{};
        std::uint16_t bools{};
        std::uint32_t entry{};
        std::uint32_t program_index{};
        std::uint32_t descriptor_index{};
        std::uint32_t float_index{};
        std::uint32_t float_words{};
        bool float_wide{};
        std::array<std::uint32_t, 4> float_staging{};

        void upload_float(std::uint32_t word);
        void configure(std::uint32_t offset, std::uint32_t value); // a write to the unit's block of registers
        // Runs the program over `input`, leaving the output registers in `output`. A geometry shader also fills
        // `emitter` with the triangles it emits.
        void run(const std::array<Vec4, 16>& input, std::array<Vec4, 16>& output, Emitter* emitter = nullptr) const;
    };

    // What a geometry shader emits: up to three vertices at a time, a triangle when setemit says the next one ends it.
    struct Emitter {
        std::array<std::array<Vec4, 16>, 3> slots{};
        std::uint32_t slot{};
        bool completes{};
        std::vector<std::array<std::array<Vec4, 16>, 3>> triangles;
    };

    struct Vertex {
        Vec4 clip{};
        Vec4 color{};
        std::array<std::array<float, 2>, 3> uv{};
        float uv0_w{};
        Vec4 quaternion{}; // the surface's orientation and where the eye is from it, for fragment lighting
        std::array<float, 3> view{};
    };

    // Fragment lighting (pica_lighting.cpp): the tables, each entry a value and the step to the next.
    struct LightTables {
        std::array<std::array<std::array<float, 2>, 256>, 24> entries{};
        void write(std::uint32_t& index_register, std::uint32_t value);
    };

    // What a draw's registers say about its lights.
    struct Lighting {
        struct Lookup {
            bool on{};
            std::uint32_t input{};
            bool absolute{};
            float scale{};
        };
        struct Light {
            std::array<float, 3> specular0, specular1, diffuse, ambient, position, direction, spot;
            bool directional, two_sided, geometric0, geometric1, distance, spotlight, shadowed;
            float distance_bias, distance_scale;
            std::uint32_t number;
        };
        std::array<Light, 8> lights;
        std::uint32_t light_count;
        std::array<float, 3> global_ambient;
        std::uint32_t config;
        Lookup distribution0, distribution1, fresnel, spotlight;
        std::array<Lookup, 3> reflect; // red, green, blue
        bool fresnel_primary, fresnel_secondary, clamp_highlights;
        std::uint32_t bump, bump_unit; // 0 none, 1 normal map, 2 tangent map
        bool bump_rebuild;
        bool shadow, shadow_invert, shadow_primary, shadow_secondary, shadow_alpha;
        std::uint32_t shadow_unit;

        // False when the draw has no lighting.
        bool read(const std::array<std::uint32_t, 0x300>& regs);
        void shade(const LightTables& tables, const Vec4& quaternion, const std::array<float, 3>& view, const std::array<Vec4, 4>& textures,
                   Vec4& diffuse, Vec4& specular) const;
    };

    // Fog's table of 128 entries, a factor and the step to the next.
    struct FogTable {
        std::array<std::array<float, 2>, 128> entries{};
        void write(std::uint32_t& index_register, std::uint32_t value);
    };

    // The procedural texture, texture 3 (pica_proctex.cpp): its tables, and the registers of a draw.
    struct ProcTex {
        std::array<std::array<std::array<float, 2>, 128>, 3> maps{}; // noise, color map, alpha map: a value and a step
        std::array<Vec4, 256> colors{};
        std::array<Vec4, 256> steps{};
        std::uint32_t config{};
        std::uint32_t noise_u{};
        std::uint32_t noise_v{};
        std::uint32_t frequency{};
        std::uint32_t lut{};
        std::uint32_t offset{};

        void write(std::uint32_t& index_register, std::uint32_t value);
        [[nodiscard]] float lookup(std::size_t map, float coordinate) const;
        [[nodiscard]] Vec4 sample(float u, float v) const;
    };

    static float float24(std::uint32_t raw);

    struct DrawState; // what a draw reads from the registers, once (pica_raster.cpp)

private:
    void write(std::uint32_t reg, std::uint32_t value, std::uint32_t mask);
    void flush_immediate();
    void draw(bool indexed);
    // `list` takes the vertices three at a time, whatever the registers' topology says: a geometry shader's triangles.
    void draw_vertices(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& order, bool list = false);
    [[nodiscard]] bool prepare(DrawState& state);

    GuestMemory& memory_;
    std::function<std::uint32_t(std::uint32_t)> to_virtual_;
    std::array<std::uint32_t, 0x300> regs_{};
    ShaderUnit vs_;
    ShaderUnit gs_;
    ProcTex proctex_;
    LightTables light_tables_;
    FogTable fog_table_;
    std::array<Vec4, 16> fixed_{};
    std::array<std::uint32_t, 3> fixed_staging_{};
    std::uint32_t fixed_words_{};
    std::array<Vec4, 16> immediate_{};
    std::uint32_t immediate_next_{};
    std::vector<std::array<Vec4, 16>> immediate_vertices_;
    bool jump_{};
    std::uint32_t jump_address_{};
    std::uint32_t jump_size_{};
    Counters counters_;
};

} // namespace mhf::ctr
