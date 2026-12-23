// Which pages of the GS's memory a rectangle is in (third_party/ps2recomp, gs_pages.h).

#include "gs/gs_pages.h"

#include "check.hpp"

#include <set>

int main() {
    using namespace ps2_pages;
    const auto is = [](const PageSpan& s, std::uint32_t first, std::uint32_t count) { return s.first == first && s.count == count; };

    // A 512x448 picture is 112 pages, wherever it starts.
    MHF_CHECK(is(pageSpan(0, 8, GS_PSM_CT32, 0, 0, 511, 447), 0, 112));
    MHF_CHECK(is(pageSpan(0x70 * 32, 8, GS_PSM_CT32, 0, 0, 511, 447), 0x70, 112));
    // Small things in the last page stay there: the page after it is the first, the picture on the screen.
    MHF_CHECK(is(pageSpan(0x3FFC, 1, GS_PSM_CT32, 0, 0, 15, 15), 511, 1));  // a palette, 4 blocks
    MHF_CHECK(is(pageSpan(0x3FF0, 1, GS_PSM_CT32, 0, 0, 31, 31), 511, 1));  // 16 blocks
    MHF_CHECK(is(pageSpan(0x3FF0, 1, GS_PSM_CT32, 0, 0, 63, 31), 511, 2));  // 32 blocks, half of them round the end
    MHF_CHECK(is(pageSpan(0x3FF0, 2, GS_PSM_T8, 0, 0, 63, 63), 511, 1));
    MHF_CHECK(is(pageSpan(0x3FF0, 2, GS_PSM_T4, 0, 0, 127, 63), 511, 1));
    MHF_CHECK(is(pageSpan(0x3FF0, 2, GS_PSM_T4, 0, 0, 127, 127), 511, 2));

    // Against every texel's own page, for color and indexed formats.
    for (const std::uint32_t psm : {GS_PSM_CT32, GS_PSM_CT16, GS_PSM_CT16S, GS_PSM_T8, GS_PSM_T4}) {
        const Layout l = layoutOf(psm);
        for (std::uint32_t base = 0x3F80; base < 0x3FC0; base += 3) {
            for (const std::uint32_t size : {8u, 30u, 64u, 100u, 200u}) {
                for (const std::uint32_t from : {0u, 40u, 130u}) {
                    const std::uint32_t bw = 6;
                    std::set<std::uint32_t> pages;
                    for (std::uint32_t y = from; y < from + size; ++y) {
                        for (std::uint32_t x = from; x < from + size; ++x) {
                            const std::uint32_t block = l.blocks[y % l.pageH / l.blockH * l.across + x % l.pageW / l.blockW];
                            pages.insert((base + (y / l.pageH * (bw * 64 / l.pageW) + x / l.pageW) * 32 + block) / 32);
                        }
                    }
                    const PageSpan s = pageSpan(base, bw, psm, from, from, from + size - 1, from + size - 1);
                    // It may start a page early (a first page whose blocks all spill), but never end late or miss one.
                    const std::uint32_t first = base / 32 + from / l.pageH * (bw * 64 / l.pageW) + from / l.pageW;
                    MHF_CHECK(first <= *pages.begin() && s.first == first % kPageCount && first + s.count - 1 == *pages.rbegin());
                }
            }
        }
    }
    return mhf::test::finish("ps2_pages");
}
