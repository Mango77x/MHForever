#pragma once

// Which pages of the GS's local memory (512 of them, of 32 blocks) a rectangle of a buffer is in.

#include "runtime/gs/gs_types.h"

#include <algorithm>
#include <cstdint>

namespace ps2_pages
{
    inline constexpr uint32_t kPageCount = 512u;

    // The block a texel of each format is in, inside its page (GS User's Manual, "Block arrangement in a page").
    inline constexpr uint8_t kBlocks32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
    inline constexpr uint8_t kBlocks16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
    inline constexpr uint8_t kBlocks16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};

    struct Layout
    {
        uint32_t blockW, blockH, pageW, pageH;
        const uint8_t *blocks;
        uint32_t across;
    };

    // Depth formats have the sizes of the color ones, but their blocks are elsewhere in the page.
    inline Layout layoutOf(uint32_t psm)
    {
        switch (psm)
        {
        case GS_PSM_CT16:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
            return {16, 8, 64, 64, &kBlocks16[0][0], 4};
        case GS_PSM_CT16S:
            return {16, 8, 64, 64, &kBlocks16S[0][0], 4};
        case GS_PSM_T8:
            return {16, 16, 128, 64, &kBlocks32[0][0], 8};
        case GS_PSM_T4:
            return {32, 16, 128, 128, &kBlocks16[0][0], 4};
        default:
            return {8, 8, 64, 32, &kBlocks32[0][0], 8};
        }
    }

    inline bool isDepth(uint32_t psm) { return psm == GS_PSM_Z32 || psm == GS_PSM_Z24 || psm == GS_PSM_Z16 || psm == GS_PSM_Z16S; }

    struct PageSpan
    {
        uint32_t first = 0;
        uint32_t count = 0;
    };

    // Whether the texels up to (maxX, maxY) of their page, from (x, y) on, go into the page after it, for a buffer that
    // starts at `baseBlock`. Only a buffer that does not start on a page can. It has to be exact: small textures live at
    // the end of memory, and the page after the last is the first, the picture on the screen.
    inline bool spills(uint32_t baseBlock, uint32_t psm, uint32_t x, uint32_t y, uint32_t maxX, uint32_t maxY)
    {
        const uint32_t start = baseBlock % 32u;
        if (start == 0u || isDepth(psm))
            return start != 0u;
        const Layout l = layoutOf(psm);
        for (uint32_t row = y / l.blockH; row <= maxY / l.blockH; ++row)
            for (uint32_t column = x / l.blockW; column <= maxX / l.blockW; ++column)
                if (start + l.blocks[row * l.across + column] >= 32u)
                    return true;
        return false;
    }

    // The pages of the pixels in [x, maxX] x [y, maxY], and those between them.
    inline PageSpan pageSpan(uint32_t baseBlock, uint32_t bw, uint32_t psm, uint32_t x, uint32_t y, uint32_t maxX, uint32_t maxY)
    {
        const Layout l = layoutOf(psm);
        const uint64_t stride = bw * 64u / l.pageW;
        const uint64_t first = baseBlock / 32u + y / l.pageH * stride + x / l.pageW;
        uint64_t last = baseBlock / 32u + maxY / l.pageH * stride + maxX / l.pageW;
        // The last page's own part of the rectangle.
        const uint32_t fromX = x / l.pageW == maxX / l.pageW ? x % l.pageW : 0u, fromY = y / l.pageH == maxY / l.pageH ? y % l.pageH : 0u;
        last += spills(baseBlock, psm, fromX, fromY, maxX % l.pageW, maxY % l.pageH) ? 1u : 0u;
        return {static_cast<uint32_t>(first % kPageCount), static_cast<uint32_t>(std::min<uint64_t>(last - first + 1u, kPageCount))};
    }
}
