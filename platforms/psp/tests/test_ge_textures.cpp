// What the GE reads out of a texture: the colors of the compressed formats (DXT1, DXT3, DXT5), which keep red and blue the
// other way round from the 5650 textures.

#include "gpu/ge.hpp"

#include "check.hpp"

#include <array>
#include <cstdint>

using namespace mhf::psp;

namespace {

constexpr std::uint32_t kList = 0x08800000u, kTexture = 0x08900000u;

// The 16 texels (ABGR8888) of one block.
std::array<std::uint32_t, 16> block(psprecomp::GuestMemory &memory, std::uint32_t format) {
    std::uint32_t pc = kList;
    const auto put = [&](std::uint32_t command, std::uint32_t data) {
        memory.store32(pc, (command << 24u) | data);
        pc += 4u;
    };
    put(0xA0, kTexture & 0xFFFFFFu);
    put(0xA8, ((kTexture >> 8u) & 0x0F0000u) | 4u); // four texels to a row
    put(0xB8, (2u << 8u) | 2u);                     // 4x4
    put(0xC2, 0);
    put(0xC3, format);
    put(0x0F, 0);
    put(0x0C, 0);
    gpu::Ge ge(memory);
    (void)ge.run(kList, 0, [](bool, std::uint32_t) {});
    std::array<std::uint32_t, 16> out{};
    ge.decode_texture(out.data());
    return out;
}

} // namespace

int main() {
    psprecomp::GuestMemory memory;
    constexpr std::uint32_t kRed = 0xF800u, kBlue = 0x001Fu;

    // DXT1, four colors: red, blue and two between them. The first four texels use one each.
    memory.store32(kTexture, 0b11100100u);
    memory.store32(kTexture + 4u, kRed | (kBlue << 16u));
    auto texels = block(memory, 8);
    MHF_CHECK(texels[0] == 0xFF0000FFu);
    MHF_CHECK(texels[1] == 0xFFFF0000u);
    MHF_CHECK((texels[2] & 0xFFu) > ((texels[2] >> 16u) & 0xFFu)); // nearer red
    MHF_CHECK((texels[3] & 0xFFu) < ((texels[3] >> 16u) & 0xFFu)); // nearer blue

    // DXT1, three colors: the fourth is the hole.
    memory.store32(kTexture + 4u, kBlue | (kRed << 16u));
    texels = block(memory, 8);
    MHF_CHECK(texels[0] == 0xFFFF0000u);
    MHF_CHECK(texels[1] == 0xFF0000FFu);
    MHF_CHECK(texels[3] == 0u);

    // DXT3 and DXT5: the same colors, with an opacity of their own.
    memory.store32(kTexture + 8u, 0b11100100u);
    memory.store32(kTexture + 12u, kRed | (kBlue << 16u));
    for (std::uint32_t i = 0; i < 8u; i += 4u) memory.store32(kTexture + i, 0xFFFFFFFFu);
    for (const std::uint32_t format : {9u, 10u}) {
        texels = block(memory, format);
        MHF_CHECK((texels[0] & 0xFFFFFFu) == 0x0000FFu);
        MHF_CHECK((texels[1] & 0xFFFFFFu) == 0xFF0000u);
    }
    return mhf::test::finish("psp_ge_textures");
}
