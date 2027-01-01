// The Wii U's graphics chip as OpenGL sees it: its shaders written as GLSL and its tiled pictures laid out in rows.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mhf::wiiu {

enum class Dimension : uint8_t { Flat, Volume, Cube, Array, Line };

struct Attribute {  // of a fetch shader, as the game described it
    uint32_t location = 0, buffer = 0, offset = 0, format = 0, per_instance = 0, divisor = 0, selector = 0, swap = 3;
};

struct ShaderInput {
    const uint32_t* code = nullptr;  // the program, already in the host's order
    size_t words = 0;
    // Vertex shaders: the attribute each register from 1 on takes, and the semantic of each parameter it gives.
    std::vector<uint32_t> inputs;
    std::vector<Attribute> attributes;
    std::vector<uint32_t> semantics;
    bool loose = false;  // a vertex whose size is no multiple of four bytes
    // Pixel shaders: spi_ps_input_cntl of each register from 0 on, and where the position goes (-1: nowhere).
    std::vector<uint32_t> interpolated;
    int position_register = -1;
    Dimension dimensions[18]{};
    // With a geometry shader: what a vertex hands over, four words each, and the shapes that go in and come out.
    int ring_size = 0, vertices_in = 0, shape_out = 0, vertex_words = 0;
    const uint32_t* copy = nullptr;  // the program that turns the geometry shader's memory into its exports
    size_t copy_words = 0;
    // For OpenGL ES: the parameters a pixel shader takes flat, and how long a block of constants may be.
    std::vector<uint32_t> flat;
    uint32_t most_vectors = 4096;
};
struct ShaderText {
    std::string text;
    uint32_t textures = 0, shadows = 0, blocks = 0;  // which units it uses; shadows: with a comparison
    uint32_t looked_up = 0;  // the blocks it reads at places it works out: one of vectors for each bone
    bool writes_depth = false;
    int ring_size = 0;
    std::string problem;  // what could not be translated
};
bool attribute_shape(uint32_t format, int& bits, int& count);  // of a vertex's attribute; false: no whole bytes
ShaderText translate_vertex_shader(const ShaderInput& in);
ShaderText translate_vertex_shader_for_geometry(const ShaderInput& in);
ShaderText translate_geometry_shader(const ShaderInput& in);
ShaderText translate_pixel_shader(const ShaderInput& in);

struct SurfaceShape {
    uint32_t pitch, height, slices;  // in elements: pixels, or blocks of the compressed formats
    uint32_t tile_mode, size, alignment;
};
uint32_t format_bits(uint32_t format);  // of an element
inline bool is_block_format(uint32_t format) { return (format & 63) >= 0x31 && (format & 63) <= 0x35; }
SurfaceShape surface_shape(uint32_t format, uint32_t tile_mode, uint32_t width, uint32_t height, uint32_t slices, uint32_t level, bool volume);
// One slice in rows of `width` elements.
void untile(const uint8_t* from, uint8_t* to, const SurfaceShape& shape, uint32_t bits, uint32_t swizzle, uint32_t slice, uint32_t width, uint32_t height, bool depth);
void tile(const uint8_t* from, uint8_t* to, const SurfaceShape& shape, uint32_t bits, uint32_t swizzle, uint32_t slice, uint32_t width, uint32_t height);

}  // namespace mhf::wiiu
