// The names of PCSX2's texture packs (texture_names.hpp), in every shape its versions have written them.
#include "check.hpp"
#include "texture_names.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>

using mhf::ps2::TextureName;

int main() {
    const auto item = TextureName::read("261f1c809ed9ddf-fa017df5a96eff03-00002614.png");
    MHF_CHECK(item && item->texture == 0x261f1c809ed9ddfull && item->palette == 0xfa017df5a96eff03ull && item->bits == 0x2614u && item->region_width == 0u);
    MHF_CHECK(item && item->format() == 0x14u && item->text() == "261f1c809ed9ddf-fa017df5a96eff03-00002614");
    const auto color = TextureName::read("1a2b-00001d80.dds");
    MHF_CHECK(color && color->palette == 0u && color->text() == "1a2b-00001d80");
    const auto part = TextureName::read("1a2b-3c-r64x32-00002613.png");
    MHF_CHECK(part && part->region_width == 64u && part->region_height == 32u && part->palette == 0x3cu && part->text() == "1a2b-3c-r64x32-00002613");
    const auto plain_part = TextureName::read("1a2b-r8x4-00000200.png");
    MHF_CHECK(plain_part && plain_part->palette == 0u && plain_part->region_width == 8u && plain_part->region_height == 4u);
    // Older versions: the region's four ends, and a bit that says nothing now.
    const auto old = TextureName::read("1a2b-3c-r0040002000500010-00006613.png");
    MHF_CHECK(old && old->region_width == 0x40u && old->region_height == 0x20u && old->bits == 0x2613u);
    for (const char* no : {"readme.png", "1a2b.png", "1a2b-3c-00002614-mip1.png", "1a2b-3c-00002614", "-3c-00002614.png", "1a2b-3c-x-00002614.png", "1a2b-3c-r8x-00002614.png"})
        MHF_CHECK(!TextureName::read(no));

    MHF_CHECK(mhf::ps2::is_texture_file("SLPM-66280/replacements/1A2B-3c-00002614.PNG") && mhf::ps2::is_texture_file("1a2b-3c-00002614.dds"));
    MHF_CHECK(!mhf::ps2::is_texture_file("SLPM-66280/dumps/1a2b-3c-00002614.png") && !mhf::ps2::is_texture_file("a/readme.txt"));

    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "mhf_test_texture_names";
    fs::remove_all(folder);
    fs::create_directories(folder / "SLPM-66280" / "replacements" / "HUD");
    fs::create_directories(folder / "SLPM-66280" / "dumps");
    std::ofstream(folder / "SLPM-66280" / "replacements" / "HUD" / "1A2B-3c-00002614.PNG") << "image";
    std::ofstream(folder / "SLPM-66280" / "replacements" / "notes.txt") << "text";
    std::ofstream(folder / "SLPM-66280" / "dumps" / "ff-3c-00002614.png") << "the game's own";
    const mhf::ps2::TextureFiles found = mhf::ps2::find_textures(folder);
    MHF_CHECK(found.images.size() == 1u && found.bytes == 5u && found.images.contains(*TextureName::read("1a2b-3c-00002614.png")));
    MHF_CHECK(mhf::ps2::find_textures(folder / "nothing").images.empty());
    fs::remove_all(folder);
    return mhf::test::finish("ps2_texture_names");
}
