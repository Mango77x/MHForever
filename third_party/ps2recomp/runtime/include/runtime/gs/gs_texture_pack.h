#pragma once

// Images drawn in place of the game's textures (GSGpuRenderer::SetTexturePack).

#include "runtime/gs/gs_types.h"

#include <cstdint>
#include <memory>
#include <vector>

struct GSPackImage
{
    uint32_t width = 0, height = 0;
    uint32_t compressed = 0;                  // OpenGL's name for the blocks its levels are in; 0: RGBA, alpha 128 = opaque
    std::vector<std::vector<uint8_t>> levels; // the first row at the top; each half the size of the one before
};

// All on the GS thread.
class GSTexturePack
{
public:
    // What of a texture the game uses, in texels, and the image for it.
    struct Found
    {
        uint64_t image = 0; // 0: there is none
        uint32_t x = 0, y = 0, width = 0, height = 0;
    };

    virtual ~GSTexturePack() = default;
    // Whether the part of the texture that is used matters (it is in CLAMP): each part is then a texture of its own.
    virtual Found Find(const GSDrawState &state, uint8_t *vram, const uint32_t *palette) = 0;
    // An image, once it has loaded; the first ask starts loading it. `failed`: it never will be there.
    virtual std::shared_ptr<const GSPackImage> Get(uint64_t image, bool &failed) = 0;
    // It is on the card: its pixels can go.
    virtual void Forget(uint64_t image) = 0;
    // Mip levels made for images that ship none, and how much sharper than that they are at an angle (1 to 16).
    virtual bool MakeLevels() const = 0;
    virtual int Anisotropy() const = 0;
};
