// What the game asked the graphics chip for (gx2.cpp), and who draws it (gl_draw.cpp).
#pragma once
#include <cstdint>

#include "latte.hpp"

namespace mhf::wiiu {
struct Surface {
    uint32_t dimension = 0, width = 0, height = 0, depth = 0, levels = 0, format = 0, samples = 0, use = 0, image_size = 0, image = 0, mip_size = 0, mipmaps = 0, tile_mode = 0,
             swizzle = 0, alignment = 0, pitch = 0, mip_offset[13]{};
};
struct Texture : Surface {
    uint32_t first_level = 0, view_levels = 0, first_slice = 0, view_slices = 0, components = 0;
    uint32_t key[3]{};  // of the sampler
};
struct Buffer : Surface {
    uint32_t level = 0, slice = 0, slices = 0;
};
struct Sampler {
    uint32_t word = 0, lod = 0;
    float bias = 0;
};
struct Block {
    uint32_t address = 0, size = 0, stride = 0;
    bool operator==(const Block&) const = default;
};
struct GraphicsState {
    Buffer colour[8], depth;
    float viewport[6]{0, 0, 1280, 720, 0, 1}, blend_colour[4]{}, offset_factor = 0, offset_units = 0, offset_clamp = 0, alpha_value = 0, line_width = 1;
    uint32_t scissor[4]{0, 0, 8192, 8192};
    struct Blend {
        uint8_t source = 1, target = 0, how = 0, separate = 0, alpha_source = 1, alpha_target = 0, alpha_how = 0;
    } blend[8];
    uint32_t blend_on = 0, colour_writes = 1, logic = 0xcc, channels = 0xffffffff;
    bool depth_test = false, depth_write = false, stencil_test = false, two_sided = false, alpha_test = false, cull_front = false, cull_back = false, clockwise = false, offset_on = false,
         depth_clip = true, half_depth = true, rasterize = true;
    uint32_t depth_how = 1, alpha_how = 7;
    struct Stencil {
        uint8_t how = 7, pass = 0, depth_fail = 0, fail = 0, mask = 255, write = 255, reference = 0;
    } stencil[2];
    uint32_t restart = 0xffffffff;
    uint32_t vertex_shader = 0, pixel_shader = 0, fetch_shader = 0, geometry_shader = 0, mode = 0;
    Block attributes[16], vertex_blocks[16], pixel_blocks[16], geometry_blocks[16];
    Texture textures[18];
    Sampler samplers[18];
};

Surface read_surface(uint32_t at);
uint32_t memory_version(uint32_t address, uint32_t size);  // changes when the game says it wrote there

void gl_start(bool hidden);
void gl_stop();
void gl_draw(const GraphicsState& s, uint32_t mode, uint32_t count, uint32_t first, uint32_t instances, uint32_t index_type, uint32_t indices, bool indexed);
void gl_clear_colour(const Buffer& b, const float colour[4]);
void gl_clear_depth(const Buffer& b, float depth, uint32_t stencil, uint32_t what);
void gl_copy(const Surface& from, uint32_t from_slice, const Surface& to, uint32_t to_level, uint32_t to_slice, bool depth);
void gl_show(const Buffer& b, uint32_t screen);  // 1: the television, 4: the GamePad
void gl_swap(uint64_t due);  // the picture is whole, to be shown at that time
// Where the television (0) and the GamePad (1) go in a window; which of them lies below. An empty one is not shown.
struct Place {
    int x = 0, y = 0, w = 0, h = 0;
};
int screen_places(int w, int h, Place places[2]);
void next_layout();
void next_corner();
}  // namespace mhf::wiiu
