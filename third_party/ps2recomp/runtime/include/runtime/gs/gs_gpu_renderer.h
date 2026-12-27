#pragma once

// Draws the GS's primitives with the graphics card, at a whole multiple of the console's resolution.
//
// GSCpuBackend keeps the 4 MB of local memory (uploads, palettes, transfers) and hands every primitive here instead of
// rasterizing it. Everything but Acquire/SetScale runs on the GS thread, which owns the OpenGL context made current by
// `attach`. Finished pictures are published for the window's thread, whose context shares objects with that one.

#include "runtime/gs/gs_texture_pack.h"
#include "runtime/gs/gs_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

// What the renderer has to know about a primitive on a wide screen, in bits of GSDrawState::dimx that the GS ignores:
// whether the VU1 made it (the 3D, already in the picture's shape) and, for the rest, the edge it belongs to.
namespace ps2_gs_mark
{
    constexpr uint64_t FromVu1 = 1ull << 63, Left = 1ull << 59, Right = 1ull << 55, Edges = Left | Right;
    // The last three bits of the count of packets drawn: where one ends and the next begins.
    constexpr uint64_t Packet = (1ull << 51) | (1ull << 47) | (1ull << 43);
    constexpr uint64_t packet(uint32_t count) { return ((count & 1ull) << 51) | ((count & 2ull) << 46) | ((count & 4ull) << 41); }
    constexpr uint64_t All = FromVu1 | Edges | Packet;
    // A game's code names the edge of the 2D that follows by writing LABEL with an empty mask, which does nothing on the
    // console: this plus 0 (the middle), 1 (left) or 2 (right).
    constexpr uint32_t EdgeLabel = 0x4D484600u;
    // The same way, a place in the picture that something in the world is seen at, for the 2D drawn with it (a name): this
    // plus x and y, in the console's pixels from kPlaceFrom on, 12 bits each.
    constexpr uint32_t PlaceLabel = 0x50000000u;
    constexpr int kPlaceFrom = -1024;
}
// Whether the packet being drawn came from the VU1. The GS's thread of the console's side.
bool ps2GifFromVu1();
// How many packets there were, up to the one being drawn. The same thread.
uint32_t ps2GifPacket();
// Goes up with every piece of a picture the IPU makes: a movie is playing. Any thread.
uint32_t ps2IpuPictures();

class GSGpuRenderer
{
public:
    // The newest finished picture: an OpenGL texture (row 0 at the top) and its size.
    struct Picture
    {
        uint32_t texture = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint64_t serial = 0;
    };

    virtual ~GSGpuRenderer() = default;

    virtual void Initialize(uint8_t *vram, uint32_t vramSize) = 0;
    // `palette`: the 256 colours (RGBA, alpha 128 = opaque) an indexed texture uses; `paletteKey` changes with them.
    virtual void Draw(const GSPrimitiveBatch &batch, const uint32_t *palette, uint64_t paletteKey) = 0;
    virtual void Clear(const GSContext &context, uint32_t rgba) = 0;
    // Something in the world is seen here in the picture being drawn (ps2_gs_mark::PlaceLabel).
    virtual void Place(float x, float y) = 0;
    // Pages of local memory (8 KB each, wrapping at 512) that something other than drawing has just written.
    virtual void MemoryWritten(uint32_t firstPage, uint32_t pageCount) = 0;
    // Something other than drawing is about to read these pages: what was drawn there goes back to local memory first.
    virtual void MemoryWanted(uint32_t firstPage, uint32_t pageCount) = 0;
    virtual void Present(const GSPresentationRequest &display) = 0;

    // Any thread.
    virtual void SetScale(int scale) = 0;
    // 0 as the game asks, 1 always smooth, 2 always the nearest texel.
    virtual void SetTextureFilter(int filter) = 0;
    // Images for the game's textures; before the first picture.
    virtual void SetTexturePack(std::unique_ptr<GSTexturePack> pack) = 0;
    // How much wider than the console's the picture will be shown: 1 as it is, 4/3 for 16:9. The game's 3D must have been
    // widened as much; 2D is narrowed here so that it keeps its shape.
    virtual void SetWide(float stretch) = 0;
    // How many pictures a second Acquire gives. Above 30, the ones between two of the game's are made by moving what one
    // was drawn with toward the next; what is shown is then a picture behind.
    virtual void SetFrameRate(int fps) = 0;
    // The window's height in pixels and how many pictures a second its screen shows (0: not known). A card too slow for the
    // resolution and rate asked for gives less of them, in that order and for as long as it needs to (gs_between_pace.h).
    virtual void SetWindow(int height, float refresh) = 0;
    // The window's thread, with its context current. The picture stays valid until the next call.
    virtual Picture Acquire() = 0;
};

// OpenGL 3.3. `scale`: 1 to 10. `find` gives an OpenGL function by name, with the window's context current; `attach` runs
// on the GS thread and makes current a second context that shares its objects. Null when OpenGL lacks something.
std::unique_ptr<GSGpuRenderer> MakeGSGlRenderer(int scale, const std::function<void *(const char *)> &find, std::function<void()> attach);
