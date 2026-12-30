#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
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
    ~Pica();

    // Runs the command list at a physical address, `size` bytes long.
    void run_list(std::uint32_t physical, std::uint32_t size);

    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }

    struct Emitter;

    // An instruction's operands, worked out once from its descriptor rather than for every vertex.
    struct Operand {
        std::uint8_t file{};     // inputs, temporaries, uniforms
        std::uint8_t index{};
        std::uint8_t relative{}; // 0, or which address register plus one
        bool plain{};            // no swizzle and no sign to apply
        bool negate{};
        std::array<std::uint8_t, 4> swizzle{};
        std::array<std::uint8_t, 16> shuffle{}; // the swizzle as a byte shuffle, for the vector path
        std::uint32_t sign{};                   // 0x80000000 when negated
    };
    struct Decoded {
        Operand a, b, c;
        std::uint8_t dest{};
        std::uint8_t mask{};
        std::uint32_t word{}; // the instruction itself, so that a copy made to run needs no program of its own
    };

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
        std::shared_ptr<const std::vector<Decoded>> decoded; // shared between the copies of a program waiting to run

        // Before running, once the program and descriptors are in.
        void decode();
        // What running needs, from a unit that has decoded: the uniforms and the decoded program, not the program's
        // words or descriptors, which a draw waiting for its vertices would copy for nothing.
        void copy_for_run(const ShaderUnit& from);
        void upload_float(std::uint32_t word);
        void configure(std::uint32_t offset, std::uint32_t value); // a write to the unit's block of registers
        // Runs the program over `input`, leaving the output registers in `output`. A geometry shader also adds the
        // triangles it emits to `emitter`, and goes on with the registers its last run left there and in `output`.
        void run(const std::array<Vec4, 16>& input, std::array<Vec4, 16>& output, Emitter* emitter = nullptr) const;
        // Four vertices at once, each lane of the vectors one vertex: the same results as four run() calls, or false
        // (and nothing to use) when the vertices would take different branches, or the processor cannot.
        using Registers4 = std::array<std::array<Vec4, 16>, 4>;
        bool run4(const Registers4& input, Registers4& output) const;
        // The same, one instruction at a time over plain floats: the reference the vector path has to match bit for bit.
        void run_scalar(const std::array<Vec4, 16>& input, std::array<Vec4, 16>& output, Emitter* emitter) const;
    };

    // The geometry unit: what it emits, up to three vertices at a time and a triangle when setemit says the next one
    // ends it, and the registers it keeps from one run to the next. Programs count on them: the first run of a group of
    // particles only leaves the camera in the temporaries, for the runs that draw the particles.
    struct Emitter {
        std::array<Vec4, 16> temporaries = filled({0, 0, 0, 1});
        std::array<std::array<Vec4, 16>, 3> slots{};
        std::uint32_t slot{};
        bool completes{};
        std::vector<std::array<std::array<Vec4, 16>, 3>> triangles;

    private:
        static std::array<Vec4, 16> filled(const Vec4& value) {
            std::array<Vec4, 16> out;
            out.fill(value);
            return out;
        }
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
        std::uint32_t dirty{0xFFFFFF}; // the tables a backend has not seen yet, one bit each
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
        bool dirty{true};
        void write(std::uint32_t& index_register, std::uint32_t value);
    };

    // The gas unit, for what MT Framework makes with it: the mask of its depth of field. A plane drawn in the density
    // mode adds up, for each pixel of an RGBA8 buffer, a density (kept in the red) and that density times the distance to
    // what the depth buffer holds (24 bits, in the green, blue and alpha); a second plane, in the shading mode, reads it
    // back through the fog's table into the alpha channel. Gas with colors of its own is not drawn.
    struct Gas {
        bool accumulates{}; // this draw adds density
        bool masks{};       // this draw writes the alpha channel from the density
        bool skipped{};     // gas with colors
        bool by_distance{}; // the density times the distance, not the density alone
        float scale{};      // from a density to a place in the table
        float slope{};      // of the distance
        std::uint32_t function{}; // when the distance counts: 0 never, 1 always, 2 behind what is drawn, 3 in front of it
        static Gas read(const std::array<std::uint32_t, 0x300>& regs);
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
        std::uint32_t dirty{0xF}; // what a backend has not seen yet: the three maps, then the colors

        void write(std::uint32_t& index_register, std::uint32_t value);
        static float half(std::uint16_t bits);
        [[nodiscard]] float lookup(std::size_t map, float coordinate) const;
        [[nodiscard]] Vec4 sample(float u, float v) const;
    };

    // Where a backend put the tables of a moment, as draws wait to go out while the title goes on changing them.
    struct TableRows {
        std::array<std::int32_t, 28> rows{};
        std::int32_t colors{};
    };

    // What a draw hands a backend: the vertices come shaded.
    struct DrawInput {
        const std::array<std::uint32_t, 0x300>* regs;
        const std::vector<Vertex>* vertices;
        const std::vector<std::uint32_t>* order;
        bool list; // three at a time, whatever the registers' topology says
        const TableRows* tables;
        std::size_t vertex_count; // how many there are
        const Vertex* vertex_data; // where they are: `vertices`, or room the backend gave (vertex_room)
    };

    // A display transfer: a picture from tiled to linear rows.
    struct Transfer {
        std::uint32_t from, to;
        std::uint32_t in_width, in_height, out_width, out_height;
        std::uint32_t flags;
    };

    // Something else that fills triangles, in place of pica_raster.cpp.
    class Backend {
    public:
        virtual ~Backend() = default;
        virtual void begin_list() = 0;
        // The list ran to its end: what it drew can go out.
        virtual void end_list() {}
        // Takes the tables as a draw finds them.
        virtual TableRows capture(ProcTex& proctex, LightTables& lights, FogTable& fog) = 0;
        virtual void draw(const DrawInput& input) = 0;
        // Room for a draw's `count` shaded vertices, written by the shading threads and handed back in its draw, so
        // that they need not be copied; null to have them in a vector as usual. Room asked for and never drawn (a draw
        // that faults) is the backend's to take back.
        virtual Vertex* vertex_room(std::size_t count) { (void)count; return nullptr; }
        // Before something reads guest memory: what was drawn there has to be in it.
        virtual void flush(std::uint32_t physical, std::uint32_t size) = 0;
        // After something else wrote guest memory.
        virtual void invalidate(std::uint32_t physical, std::uint32_t size) = 0;
        // The title says it wrote there (a flush of the processor's cache): textures in it have to be looked at again.
        virtual void written(std::uint32_t physical, std::uint32_t size) { (void)physical, (void)size; }
        // The same for memory just filled with one value of `width` bytes (2 to 4), over and over: how a title clears its buffers.
        virtual void fill(std::uint32_t physical, std::uint32_t size, [[maybe_unused]] std::uint32_t value, [[maybe_unused]] std::uint32_t width) {
            invalidate(physical, size);
        }
        // A display transfer out of a buffer it drew, kept on its side. False leaves the transfer to guest memory.
        virtual bool transfer(const Transfer& transfer) = 0;
    };
    void set_backend(Backend* backend) noexcept { backend_ = backend; }
    // Changes a draw's vertex shader uniforms before its vertices are shaded, for a title's enhancements (games/): the
    // copy the draw runs with, never the registers the title set.
    using VertexPatch = void (*)(std::array<Vec4, 96>& floats);
    void set_vertex_patch(VertexPatch patch) noexcept { vertex_patch_ = patch; }
    // The share of the screen's width that patch gives the layouts it narrows. A rectangle that covered the whole screen,
    // a tint or a background, is drawn over the whole width again, not that share of it. 0 leaves everything as it is.
    void set_layout_width(float share) noexcept { layout_width_ = share; }
    // Moves a small draw's shaded vertices before it is drawn, for the draws whose uniforms, as the title set them, `asks`
    // says yes to. Null leaves every draw alone.
    using LayoutAsk = bool (*)(const std::array<Vec4, 96>& floats);
    using LayoutMove = void (*)(Vertex* vertices, std::size_t count);
    void set_layout_mover(LayoutAsk asks, LayoutMove move) noexcept { layout_ask_ = asks; layout_move_ = move; }
    void flush(std::uint32_t physical, std::uint32_t size) {
        if (backend_ != nullptr) backend_->flush(physical, size);
    }
    void invalidate(std::uint32_t physical, std::uint32_t size) {
        if (backend_ != nullptr) backend_->invalidate(physical, size);
    }
    void written(std::uint32_t physical, std::uint32_t size) {
        if (backend_ != nullptr) backend_->written(physical, size);
    }
    void filled(std::uint32_t physical, std::uint32_t size, std::uint32_t value, std::uint32_t width) {
        if (backend_ != nullptr) backend_->fill(physical, size, value, width);
    }
    [[nodiscard]] bool transfer(const Transfer& transfer) { return backend_ != nullptr && backend_->transfer(transfer); }

    // Runs `work(i)` for every i below `count`, over all the cores, and returns once all are done (pica_raster.cpp).
    static void parallel(int count, const std::function<void(int)>& work);
    // The same on the other cores while this thread goes on; parallel_end() takes what is left and waits for the rest.
    // `work` has to live until then.
    static void parallel_begin(int count, const std::function<void(int)>& work);
    static void parallel_end();
    // Shades one more piece of what parallel_begin() started on this thread, if one is left.
    static bool parallel_help();
    // Pieces handed to the other cores as they are made: stream_add(count) publishes `count` more, numbered on from the
    // last; stream_help() takes one here; stream_end() takes the rest and waits. False when there are no other cores.
    static bool stream_begin(const std::function<void(int)>& piece);
    static void stream_add(int count);
    static bool stream_help();
    static void stream_end();

    // Pictures between guest memory and RGBA bytes with the bottom row first (pica_raster.cpp). Depth buffers go to words
    // of depth over stencil, as OpenGL's 24_8 keeps them.
    static std::uint32_t texture_bits(std::uint32_t format);
    static std::uint32_t color_bytes(std::uint32_t format);
    static std::uint32_t depth_bytes(std::uint32_t format);
    static void decode_texture(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* rgba);
    static void decode_color(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* rgba);
    static void encode_color(const std::uint8_t* rgba, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* data);
    static void decode_depth(const std::uint8_t* data, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint32_t* words);
    static void encode_depth(const std::uint32_t* words, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint8_t* data);

    static float float24(std::uint32_t raw);

    struct DrawState; // what a draw reads from the registers, once (pica_raster.cpp)

private:
    void write(std::uint32_t reg, std::uint32_t value, std::uint32_t mask);
    void flush_immediate();
    void draw(bool indexed);
    struct Job;
    // Shades the draws waiting, all of them at once over the cores, and sends them out in order. A draw has too few
    // vertices to share among threads, but a command list has hundreds of draws.
    void run_jobs();
    void finish_job(Job& job);
    // Shades vertices [first, end) of a job's distinct ones, on any thread.
    void shade_range(Job& job, std::size_t first, std::size_t end);
    // A job's vertices in pieces for the other cores, which start on them while the list is still being read.
    void publish(Job& job);
    // Sends out, in order, the draws at the front whose vertices are all shaded, without waiting for the others.
    void finish_ready();
    std::size_t finished_{}; // jobs_ sent out already
    struct Task {
        Job* job;
        std::size_t first, end;
    };
    static constexpr std::size_t kTaskChunk = 4096;
    std::array<std::unique_ptr<Task[]>, 64> task_chunks_{}; // never moved, so the shading threads read them safely
    std::size_t task_count_{};     // made this list
    std::size_t tasks_published_{};
    std::size_t vertices_unpublished_{};
    bool streaming_{};
    std::function<void(int)> stream_piece_;
    // `list` takes the vertices three at a time, whatever the registers' topology says: a geometry shader's triangles.
    void draw_vertices(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& order, bool list = false);
    [[nodiscard]] bool prepare(DrawState& state);

    GuestMemory& memory_;
    std::function<std::uint32_t(std::uint32_t)> to_virtual_;
    std::array<std::uint32_t, 0x300> regs_{};
    ShaderUnit vs_;
    ShaderUnit gs_;
    Emitter geometry_unit_;                   // the geometry unit's registers, which last from draw to draw
    std::array<Vec4, 16> geometry_outputs_{};
    Backend* backend_{};
    VertexPatch vertex_patch_{};
    float layout_width_{};
    LayoutAsk layout_ask_{};
    LayoutMove layout_move_{};
    static constexpr std::size_t kLayoutVertices = 256; // a draw with more is no piece of a layout
    void widen_full_screen(Vertex* vertices, std::size_t count) const;
    std::vector<std::unique_ptr<Job>> jobs_;
    std::vector<std::unique_ptr<Job>> spare_jobs_; // sent already, kept for their vectors' room
    std::vector<std::uint32_t> scratch_indices_;
    std::vector<std::int32_t> scratch_seen_;
    std::vector<std::uint32_t> scratch_marks_; // whose draw each entry of scratch_seen_ is
    std::uint32_t mark_{};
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
