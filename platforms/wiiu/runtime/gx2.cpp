// GX2, the console's graphics library: keeps what the game sets and hands each draw to gl_draw.cpp.
#include "graphics.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <unordered_map>

#include "guest.hpp"

namespace mhf::wiiu {
uint64_t vsync_period() { return kTicksPerSecond * 1001 / 60000; }

namespace {
GraphicsState free_state;
GraphicsState* state = &free_state;
std::unordered_map<uint32_t, GraphicsState> contexts;
uint32_t versions[1 << 20];

// Display lists: what was called between begin and end, under a number written where the game thinks the commands are,
// so a list still works after the game copies it.
using Command = std::function<void()>;
std::deque<std::vector<Command>> lists;
std::map<uint32_t, uint32_t> list_at;
std::vector<Command>* recording = nullptr;
uint32_t recording_at = 0;
constexpr uint32_t kListMark = 0x4d48464c;

template <typename F>
void command(F&& f) {
    if (recording) recording->emplace_back(std::forward<F>(f));
    else f();
}
uint32_t stacked(const MhfPpc* c, int i) { return l32(c->r[1] + 8 + 4 * i); }  // the arguments after the eighth
uint64_t next_vsync() { return (system_ticks() / vsync_period() + 1) * vsync_period(); }
uint32_t swaps = 0;

Buffer read_buffer(uint32_t at) {
    Buffer b;
    static_cast<Surface&>(b) = read_surface(at);
    b.level = l32(at + 0x74), b.slice = l32(at + 0x78), b.slices = l32(at + 0x7c);
    return b;
}
void shape_surface(uint32_t at) {
    const uint32_t dimension = l32(at), width = l32(at + 4), height = l32(at + 8), depth = std::max(l32(at + 12), 1u), format = l32(at + 0x14), samples = l32(at + 0x18);
    const uint32_t levels = std::max(l32(at + 0x10), 1u);
    const bool volume = dimension == 2;
    const uint32_t asked = l32(at + 0x30), mode = asked == 0 && dimension == 0 ? 1 : asked;  // a row of texels is not tiled
    const SurfaceShape first = surface_shape(format, mode, width, std::max(height, 1u), depth, 0, volume);
    s32(at + 0x10, levels), s32(at + 0x20, first.size << samples), s32(at + 0x30, first.tile_mode), s32(at + 0x38, first.alignment), s32(at + 0x3c, first.pitch);
    uint32_t swizzle = l32(at + 0x34) & 0xffff, offset = 0, changed = first.tile_mode >= 4 && first.tile_mode < 16 ? levels : 0;
    for (uint32_t i = 1; i < std::min(levels, 14u); ++i) {
        const SurfaceShape s = surface_shape(format, first.tile_mode, width, std::max(height, 1u), depth, i, volume);
        if (changed == levels && s.tile_mode < 4 && first.tile_mode >= 4) changed = i;
        offset = (offset + s.alignment - 1) / s.alignment * s.alignment;
        s32(at + 0x40 + 4 * (i - 1), i == 1 ? first.size : offset);
        offset += s.size;
    }
    s32(at + 0x34, swizzle | changed << 16), s32(at + 0x28, levels > 1 ? offset : 0);
}
}  // namespace

Surface read_surface(uint32_t at) {
    Surface s;
    uint32_t* out = &s.dimension;
    for (int i = 0; i < 29; ++i) out[i] = l32(at + 4 * i);
    return s;
}
uint32_t memory_version(uint32_t address, uint32_t size) {
    uint32_t sum = 0;
    for (uint32_t p = address >> 12, end = (address + std::max(size, 1u) - 1) >> 12; p <= end; ++p) sum += versions[p & 0xfffff];
    return sum;
}
void memory_written(uint32_t address, uint32_t size) {
    if (!size || size > 0x40000000) return;
    for (uint32_t p = address >> 12, end = (address + size - 1) >> 12; p <= end; ++p) ++versions[p & 0xfffff];
}
WIIU_FUNCTION(DCFlushRange) { memory_written(c->r[3], c->r[4]); }
WIIU_FUNCTION(GX2Invalidate) {
    if (c->r[5] != 0xffffffff) memory_written(c->r[4], c->r[5]);
}

// Start, screens and time -----------------------------------------------------------------------------------------------
WIIU_FUNCTION(GX2Init) {}
WIIU_FUNCTION(GX2SetupContextStateEx) { contexts[c->r[3]] = GraphicsState{}, state = &contexts[c->r[3]]; }
WIIU_FUNCTION(GX2SetContextState) {
    const uint32_t at = c->r[3];
    command([at] { state = at ? &contexts[at] : &free_state; });
}
WIIU_RETURNS(GX2GetSystemTVAspectRatio, 1)  // 16:9
WIIU_RETURNS(GX2GetSystemTVScanMode, 7)     // 1080p
WIIU_FUNCTION(GX2CalcTVSize) { s32(c->r[6], 1920 * 1088 * 4 * 2), s32(c->r[7], 0); }
WIIU_FUNCTION(GX2CalcDRCSize) { s32(c->r[6], 896 * 480 * 4 * 2), s32(c->r[7], 0); }
WIIU_FUNCTION(GX2WaitForVsync) { sleep_until(next_vsync()); }
WIIU_FUNCTION(GX2CopyColorBufferToScanBuffer) {
    const Buffer b = read_buffer(c->r[3]);
    const uint32_t screen = c->r[4];
    command([=] { gl_show(b, screen); });
}
// Each picture is shown at a refresh, `swap_interval` of them (at least two at 30 a second) after the one before; the game waits when too many are due.
static uint32_t swap_interval = 1, flips = 0;
static std::deque<uint64_t> due;
static uint64_t last_flip = 0;
static void flip() {
    const uint64_t now = system_ticks();
    for (; !due.empty() && due.front() <= now; due.pop_front()) last_flip = due.front(), ++flips;
}
WIIU_FUNCTION(GX2SwapScanBuffers) {
    ++swaps, flip();
    const uint64_t before = due.empty() ? last_flip : due.back();
    const uint32_t refreshes = own_rate ? swap_interval : std::max(swap_interval, 2u);
    due.push_back(std::max(before + refreshes * vsync_period(), next_vsync()));
    gl_swap(due.back(), due.back() - refreshes * vsync_period());
    after_frame();
    // The console's picture processor holds two; a program that does not ask is held up by it.
    for (; due.size() > 2; flip()) sleep_until(due.front());
}
WIIU_FUNCTION(GX2GetSwapStatus) {
    flip();
    s32(c->r[3], swaps), s32(c->r[4], flips), s64(c->r[5], last_flip), s64(c->r[6], system_ticks() / vsync_period() * vsync_period());
}
WIIU_FUNCTION(GX2SetSwapInterval) { swap_interval = c->r[3]; }
WIIU_FUNCTION(GX2GetSwapInterval) { c->r[3] = swap_interval; }
WIIU_FUNCTION(GX2GetLastSubmittedTimeStamp) { set_pair(c, system_ticks()); }
WIIU_FUNCTION(GX2GPUTimeToCPUTime) {}
WIIU_FUNCTION(GX2SampleBottomGPUCycle) { s64(c->r[3], system_ticks()); }
WIIU_RETURNS(GX2WaitTimeStamp, 1)
WIIU_RETURNS(GX2DrawDone, 1)
WIIU_RETURNS(GX2GetGPUTimeout, 10000)
WIIU_RETURNS(GX2TempGetGPUVersion, 2)
#define NOTHING(name) \
    WIIU_FUNCTION(name) {}
NOTHING(GX2Flush) NOTHING(GX2Shutdown) NOTHING(GX2SetTVBuffer) NOTHING(GX2SetTVScale) NOTHING(GX2SetTVGamma) NOTHING(GX2SetTVEnable) NOTHING(GX2SetDRCBuffer) NOTHING(GX2SetDRCScale)
NOTHING(GX2SetDRCGamma) NOTHING(GX2SetDRCEnable) NOTHING(GX2InitTextureRegs) NOTHING(GX2InitColorBufferRegs) NOTHING(GX2InitDepthBufferRegs) NOTHING(GX2InitDepthBufferHiZEnable)
NOTHING(GX2SetPointSize) NOTHING(GX2SetAlphaToMask) NOTHING(GX2SetGeometryShaderInputRingBuffer) NOTHING(GX2SetGeometryShaderOutputRingBuffer) NOTHING(GX2PrintGPUStatus)

// Display lists ---------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(GX2BeginDisplayListEx) {
    recording_at = c->r[3];
    uint32_t& number = list_at[recording_at];
    if (!number) lists.emplace_back(), number = static_cast<uint32_t>(lists.size());
    recording = &lists[number - 1], recording->clear();
    s32(recording_at, kListMark), s32(recording_at + 4, number);
}
WIIU_FUNCTION(GX2EndDisplayList) { c->r[3] = recording && !recording->empty() ? 32 : 0, recording = nullptr; }
WIIU_FUNCTION(GX2DirectCallDisplayList) {
    const uint32_t at = c->r[3];
    if (!c->r[4] || l32(at) != kListMark) return;
    const uint32_t number = l32(at + 4);
    if (!number || number > lists.size()) return;
    const auto* list = &lists[number - 1];
    if (recording == list) return;
    command([list] { for (const Command& f : *list) f(); });
}

// Surfaces --------------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(GX2CalcSurfaceSizeAndAlignment) { shape_surface(c->r[3]); }
WIIU_FUNCTION(GX2GetSurfaceFormatBits) { c->r[3] = is_block_format(c->r[3]) ? format_bits(c->r[3]) / 16 : format_bits(c->r[3]); }
WIIU_FUNCTION(GX2GetSurfaceMipPitch) {
    const uint32_t at = c->r[3];
    c->r[3] = surface_shape(l32(at + 0x14), l32(at + 0x30), l32(at + 4), l32(at + 8), l32(at + 12), c->r[4], l32(at) == 2).pitch;
}
WIIU_FUNCTION(GX2CalcDepthBufferHiZInfo) { s32(c->r[4], 0x10000), s32(c->r[5], 2048); }
WIIU_FUNCTION(GX2RCreateSurface) {
    const uint32_t at = c->r[3];
    shape_surface(at);
    const uint32_t size = l32(at + 0x20), mips = l32(at + 0x28), alignment = l32(at + 0x38);
    const uint32_t memory = call_guest(c, function_address("MEMAllocFromDefaultHeapEx"), {size + alignment + mips, alignment});
    s32(at + 0x24, memory), s32(at + 0x2c, mips && memory ? memory + (size + alignment - 1) / alignment * alignment : 0);
    c->r[3] = memory != 0;
}
WIIU_FUNCTION(GX2RCreateSurfaceUserMemory) {
    shape_surface(c->r[3]), s32(c->r[3] + 0x24, c->r[4]), s32(c->r[3] + 0x2c, c->r[5]), c->r[3] = 1;
}
WIIU_FUNCTION(GX2RDestroySurfaceEx) {
    if (const uint32_t memory = l32(c->r[3] + 0x24)) call_guest(c, function_address("MEMFreeToDefaultHeap"), {memory});
    s32(c->r[3] + 0x24, 0);
}
namespace {
uint32_t level_at(uint32_t surface, uint32_t level) {
    return !level ? l32(surface + 0x24) : l32(surface + 0x2c) + (level > 1 ? l32(surface + 0x40 + 4 * (level - 1)) : 0);
}
void surface_written(uint32_t at) { memory_written(l32(at + 0x24), l32(at + 0x20)), memory_written(l32(at + 0x2c), l32(at + 0x28)); }
}  // namespace
WIIU_FUNCTION(GX2RLockSurfaceEx) { c->r[3] = level_at(c->r[3], c->r[4]); }
WIIU_FUNCTION(GX2RUnlockSurfaceEx) { surface_written(c->r[3]); }
WIIU_FUNCTION(GX2RInvalidateSurface) { surface_written(c->r[3]); }
// A window onto one level of a tiled picture, in rows: tiled when the game gives it back.
namespace {
struct Aperture {
    uint32_t to = 0, rows = 0, width = 0, height = 0, slice = 0, swizzle = 0, bits = 0, bytes = 0;
    SurfaceShape shape{};
};
std::map<uint32_t, Aperture> apertures;
std::multimap<uint32_t, uint32_t> aperture_memory;  // free, by size
}  // namespace
WIIU_FUNCTION(GX2AllocateTilingApertureEx) {
    const Surface s = read_surface(c->r[3]);
    const uint32_t level = c->r[4], out = c->r[7], address = c->r[8];
    Aperture a;
    a.slice = c->r[5], a.bits = format_bits(s.format), a.to = level_at(c->r[3], level);
    a.shape = surface_shape(s.format, s.tile_mode, s.width, std::max(s.height, 1u), std::max(s.depth, 1u), level, s.dimension == 2);
    a.width = a.shape.pitch, a.height = a.shape.height, a.swizzle = level && level >= s.swizzle >> 16 ? 0 : s.swizzle;
    a.bytes = (a.width * a.height * a.bits / 8 + 0xffff) & ~0xffffu;
    const auto free = aperture_memory.lower_bound(a.bytes);
    if (free != aperture_memory.end()) a.bytes = free->first, a.rows = free->second, aperture_memory.erase(free);
    else a.rows = guest_allocate(a.bytes, 4096);
    untile(P(a.to), P(a.rows), a.shape, a.bits, a.swizzle, a.slice, a.width, a.height, false);
    static uint32_t next = 1;
    s32(out, next), s32(address, a.rows), apertures[next++] = a;
}
WIIU_FUNCTION(GX2FreeTilingAperture) {
    const auto found = apertures.find(c->r[3]);
    if (found == apertures.end()) return;
    const Aperture& a = found->second;
    tile(P(a.rows), P(a.to), a.shape, a.bits, a.swizzle, a.slice, a.width, a.height);
    memory_written(a.to, a.shape.size), aperture_memory.emplace(a.bytes, a.rows), apertures.erase(found);
}
WIIU_FUNCTION(GX2CopySurface) {
    const Surface from = read_surface(c->r[3]), to = read_surface(c->r[6]);
    const uint32_t from_slice = c->r[5], level = c->r[7], slice = c->r[8];
    command([=] { gl_copy(from, from_slice, to, level, slice, false); });
}
WIIU_FUNCTION(GX2ConvertDepthBufferToTextureSurface) {
    const Buffer from = read_buffer(c->r[3]);
    const Surface to = read_surface(c->r[4]);
    const uint32_t level = c->r[5], slice = c->r[6];
    command([=] { gl_copy(from, from.slice, to, level, slice, true); });
}
WIIU_FUNCTION(GX2ClearColor) {
    const Buffer b = read_buffer(c->r[3]);
    const float v[4] = {static_cast<float>(c->f[1]), static_cast<float>(c->f[2]), static_cast<float>(c->f[3]), static_cast<float>(c->f[4])};
    command([=] { gl_clear_colour(b, v); });
}
WIIU_FUNCTION(GX2ClearDepthStencilEx) {
    const Buffer b = read_buffer(c->r[3]);
    const float depth = static_cast<float>(c->f[1]);
    const uint32_t stencil = c->r[4], what = c->r[5];
    command([=] { gl_clear_depth(b, depth, stencil, what); });
}

// State -----------------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(GX2SetColorBuffer) {
    const Buffer b = read_buffer(c->r[3]);
    const uint32_t i = c->r[4] & 7;
    command([=] { state->colour[i] = b; });
}
WIIU_FUNCTION(GX2SetDepthBuffer) {
    const Buffer b = read_buffer(c->r[3]);
    command([=] { state->depth = b; });
}
WIIU_FUNCTION(GX2SetViewport) {
    std::array<float, 6> v;
    for (int i = 0; i < 6; ++i) v[i] = static_cast<float>(c->f[1 + i]);
    command([=] { std::copy(v.begin(), v.end(), state->viewport); });
}
WIIU_FUNCTION(GX2SetScissor) {
    const std::array<uint32_t, 4> v{c->r[3], c->r[4], c->r[5], c->r[6]};
    command([=] { std::copy(v.begin(), v.end(), state->scissor); });
}
WIIU_FUNCTION(GX2SetRasterizerClipControlEx) {
    const bool raster = c->r[3] & 255, clip = c->r[4] & 255, half = c->r[5] & 255;
    command([=] { state->rasterize = raster, state->depth_clip = clip, state->half_depth = half; });
}
WIIU_FUNCTION(GX2SetBlendControl) {
    const uint32_t i = c->r[3] & 7;
    const GraphicsState::Blend b{static_cast<uint8_t>(c->r[4]), static_cast<uint8_t>(c->r[5]), static_cast<uint8_t>(c->r[6]), static_cast<uint8_t>(c->r[7]),
                                 static_cast<uint8_t>(c->r[8]), static_cast<uint8_t>(c->r[9]), static_cast<uint8_t>(c->r[10])};
    command([=] { state->blend[i] = b; });
}
WIIU_FUNCTION(GX2SetBlendConstantColor) {
    std::array<float, 4> v;
    for (int i = 0; i < 4; ++i) v[i] = static_cast<float>(c->f[1 + i]);
    command([=] { std::copy(v.begin(), v.end(), state->blend_colour); });
}
WIIU_FUNCTION(GX2SetColorControl) {
    const uint32_t logic = c->r[3] & 255, blend = c->r[4] & 255, writes = c->r[6] & 255;
    command([=] { state->logic = logic, state->blend_on = blend, state->colour_writes = writes; });
}
WIIU_FUNCTION(GX2SetTargetChannelMasks) {
    uint32_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (c->r[3 + i] & 15) << (4 * i);
    command([=] { state->channels = v; });
}
WIIU_FUNCTION(GX2SetAlphaTest) {
    const bool on = c->r[3] & 255;
    const uint32_t how = c->r[4] & 7;
    const float value = static_cast<float>(c->f[1]);
    command([=] { state->alpha_test = on, state->alpha_how = how, state->alpha_value = value; });
}
WIIU_FUNCTION(GX2SetDepthOnlyControl) {
    const bool test = c->r[3] & 255, write = c->r[4] & 255;
    const uint32_t how = c->r[5] & 7;
    command([=] { state->depth_test = test, state->depth_write = write, state->depth_how = how, state->stencil_test = false; });
}
WIIU_FUNCTION(GX2SetDepthStencilControl) {
    std::array<uint8_t, 13> v;
    for (int i = 0; i < 13; ++i) v[i] = static_cast<uint8_t>(i < 8 ? c->r[3 + i] : stacked(c, i - 8));
    command([=] {
        state->depth_test = v[0], state->depth_write = v[1], state->depth_how = v[2], state->stencil_test = v[3], state->two_sided = v[4];
        for (int i = 0; i < 2; ++i) {
            auto& s = state->stencil[i];
            s.how = v[5 + 4 * i], s.pass = v[6 + 4 * i], s.depth_fail = v[7 + 4 * i], s.fail = v[8 + 4 * i];
        }
    });
}
WIIU_FUNCTION(GX2SetStencilMask) {
    std::array<uint8_t, 6> v;
    for (int i = 0; i < 6; ++i) v[i] = static_cast<uint8_t>(c->r[3 + i]);
    command([=] {
        for (int i = 0; i < 2; ++i) state->stencil[i].mask = v[3 * i], state->stencil[i].write = v[1 + 3 * i], state->stencil[i].reference = v[2 + 3 * i];
    });
}
WIIU_FUNCTION(GX2SetCullOnlyControl) {
    const bool clockwise = c->r[3] & 255, front = c->r[4] & 255, back = c->r[5] & 255;
    command([=] { state->clockwise = clockwise, state->cull_front = front, state->cull_back = back, state->offset_on = false; });  // it writes the whole register
}
WIIU_FUNCTION(GX2SetPolygonControl) {
    const bool clockwise = c->r[3] & 255, front = c->r[4] & 255, back = c->r[5] & 255, offset = c->r[9] & 255;
    command([=] { state->clockwise = clockwise, state->cull_front = front, state->cull_back = back, state->offset_on = offset; });
}
WIIU_FUNCTION(GX2SetPolygonOffset) {
    const float units = static_cast<float>(c->f[1]), factor = static_cast<float>(c->f[2]), clamp = static_cast<float>(c->f[5]);
    command([=] { state->offset_units = units, state->offset_factor = factor / 16.0f, state->offset_clamp = clamp; });
}
WIIU_FUNCTION(GX2SetLineWidth) {
    const float v = static_cast<float>(c->f[1]);
    command([=] { state->line_width = v; });
}
WIIU_FUNCTION(GX2SetPrimitiveRestartIndex) {
    const uint32_t v = c->r[3];
    command([=] { state->restart = v; });
}
WIIU_FUNCTION(GX2SetShaderModeEx) {
    const uint32_t v = c->r[3];
    command([=] { state->mode = v; });
}
#define SETS(name, field)                    \
    WIIU_FUNCTION(name) {                    \
        const uint32_t v = c->r[3];          \
        command([=] { state->field = v; });  \
    }
SETS(GX2SetVertexShader, vertex_shader)
SETS(GX2SetPixelShader, pixel_shader)
SETS(GX2SetFetchShader, fetch_shader)
SETS(GX2SetGeometryShader, geometry_shader)
WIIU_FUNCTION(GX2SetAttribBuffer) {
    const uint32_t i = c->r[3] & 15;
    const Block b{c->r[6], c->r[4], c->r[5]};
    command([=] { state->attributes[i] = b; });
}
WIIU_FUNCTION(GX2SetVertexUniformBlock) {
    const uint32_t i = c->r[3] & 15;
    const Block b{c->r[5], c->r[4], 0};
    command([=] { state->vertex_blocks[i] = b; });
}
WIIU_FUNCTION(GX2SetPixelUniformBlock) {
    const uint32_t i = c->r[3] & 15;
    const Block b{c->r[5], c->r[4], 0};
    command([=] { state->pixel_blocks[i] = b; });
}
WIIU_FUNCTION(GX2SetGeometryUniformBlock) {
    const uint32_t i = c->r[3] & 15;
    const Block b{c->r[5], c->r[4], 0};
    command([=] { state->geometry_blocks[i] = b; });
}
WIIU_FUNCTION(GX2SetPixelTexture) {
    const uint32_t at = c->r[3], i = c->r[4];
    if (i >= 18) return;
    Texture t;
    static_cast<Surface&>(t) = read_surface(at);
    t.first_level = l32(at + 0x74), t.view_levels = l32(at + 0x78), t.first_slice = l32(at + 0x7c), t.view_slices = l32(at + 0x80), t.components = l32(at + 0x84);
    command([=] { state->textures[i] = t; });
}
WIIU_FUNCTION(GX2SetPixelSampler) {
    const uint32_t at = c->r[3], i = c->r[4];
    if (i >= 18) return;
    const Sampler s{l32(at), l32(at + 4), float_at(at + 8)};
    command([=] { state->samplers[i] = s; });
}

// Samplers: three words of this runtime's own. word: clamps 0-8, filters 9-15, border 16-17, anisotropy 18-20,
// comparison 21-24; the second, the levels in eighths of 256ths; the third, the bias.
namespace {
void bits(uint32_t at, uint32_t shift, uint32_t width, uint32_t value) {
    const uint32_t mask = ((1u << width) - 1) << shift;
    s32(at, (l32(at) & ~mask) | (value << shift & mask));
}
uint32_t level_fixed(double v) { return static_cast<uint32_t>(std::clamp(v, 0.0, 15.0) * 256.0); }
}  // namespace
WIIU_FUNCTION(GX2InitSampler) {
    const uint32_t s = c->r[3], clamp = c->r[4], filter = c->r[5] & 3;
    s32(s, clamp | clamp << 3 | clamp << 6 | filter << 9 | filter << 11 | 0 << 13), s32(s + 4, level_fixed(14) << 16), s32(s + 8, 0);
}
WIIU_FUNCTION(GX2InitSamplerClamping) { bits(c->r[3], 0, 3, c->r[4]), bits(c->r[3], 3, 3, c->r[5]), bits(c->r[3], 6, 3, c->r[6]); }
WIIU_FUNCTION(GX2InitSamplerXYFilter) { bits(c->r[3], 9, 2, c->r[4]), bits(c->r[3], 11, 2, c->r[5]), bits(c->r[3], 18, 3, c->r[6]); }
WIIU_FUNCTION(GX2InitSamplerZMFilter) { bits(c->r[3], 13, 2, c->r[5]); }
WIIU_FUNCTION(GX2InitSamplerBorderType) { bits(c->r[3], 16, 2, c->r[4]); }
WIIU_FUNCTION(GX2InitSamplerDepthCompare) { bits(c->r[3], 21, 4, c->r[4] | 8); }
WIIU_FUNCTION(GX2InitSamplerLOD) { s32(c->r[3] + 4, level_fixed(c->f[1]) | level_fixed(c->f[2]) << 16), sfs(c->r[3] + 8, c->f[3]); }
NOTHING(GX2InitSamplerFilterAdjust)

// Fetch shaders: this runtime's own form, the attributes as they came after their number.
WIIU_FUNCTION(GX2CalcFetchShaderSizeEx) { c->r[3] = 32 + 32 * c->r[3]; }
WIIU_FUNCTION(GX2InitFetchShaderEx) {
    const uint32_t shader = c->r[3], program = c->r[4], count = c->r[5], attributes = c->r[6];
    std::memset(P(shader), 0, 32);
    s32(shader + 8, 32 + 32 * count), s32(shader + 12, program), s32(shader + 16, count);
    s32(program, count), std::memcpy(P(program + 32), P(attributes), 32 * count);
}
WIIU_RETURNS(GX2CalcGeometryShaderInputRingBufferSize, 0x10000)
WIIU_RETURNS(GX2CalcGeometryShaderOutputRingBufferSize, 0x10000)

// Drawing ---------------------------------------------------------------------------------------------------------------
WIIU_FUNCTION(GX2DrawEx) {
    const uint32_t mode = c->r[3], count = c->r[4], first = c->r[5], instances = c->r[6];
    command([=] { gl_draw(*state, mode, count, first, instances, 0, 0, false); });
}
WIIU_FUNCTION(GX2DrawIndexedEx) {
    const uint32_t mode = c->r[3], count = c->r[4], type = c->r[5], indices = c->r[6], first = c->r[7], instances = c->r[8];
    command([=] { gl_draw(*state, mode, count, first, instances, type, indices, true); });
}
}  // namespace mhf::wiiu
