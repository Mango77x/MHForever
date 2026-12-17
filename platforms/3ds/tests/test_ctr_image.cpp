#include "ctr_image.hpp"

#include "check.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

void put16(Bytes& b, std::size_t at, std::uint16_t v) {
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

void put32(Bytes& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

void put64(Bytes& b, std::size_t at, std::uint64_t v) {
    put32(b, at, static_cast<std::uint32_t>(v));
    put32(b, at + 4, static_cast<std::uint32_t>(v >> 32));
}

void put_text(Bytes& b, std::size_t at, const std::string& s) {
    std::memcpy(b.data() + at, s.data(), s.size());
}

void put_utf16(Bytes& b, std::size_t at, const std::string& s) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        put16(b, at + 2 * i, static_cast<std::uint8_t>(s[i]));
    }
}

// A compressed executable: "HEAD" stored as is, then "XYZ" written as three literals and repeated by two runs of 18
// bytes, two bytes back. Decompressed: "HEAD" followed by "XYZ" thirteen times (43 bytes).
Bytes compressed_code() {
    Bytes b{'H', 'E', 'A', 'D', 0x00, 0xF0, 0x00, 0xF0, 'X', 'Y', 'Z', 0x18};
    b.resize(b.size() + 8);
    put32(b, 12, (8u << 24) | 16u); // 8 bytes of footer; the compressed part is the last 16 bytes
    put32(b, 16, 43 - 20);          // the result is 23 bytes longer
    return b;
}

std::string expected_code() {
    std::string s = "HEAD";
    for (int i = 0; i < 13; ++i) {
        s += "XYZ";
    }
    return s;
}

constexpr std::uint64_t kProgramId = 0x0004000000FF3D00; // no real title has it
constexpr std::size_t kNcch = 0x200;                     // the game partition, one media unit in
constexpr std::size_t kExeFs = kNcch + 0x600;
constexpr std::size_t kRomFs = kNcch + 0x1000;
constexpr std::size_t kLevel3 = kRomFs + 0x1000;

// A tiny decrypted cartridge image: an ExHeader, an ExeFS with the compressed executable above, and a RomFS with
// /a.txt ("hello") and /sub/b.bin ("abc").
Bytes build_cartridge() {
    Bytes b(kLevel3 + 0x200, 0);
    put_text(b, 0x100, "NCSD");
    put32(b, 0x120, 1);                                       // partition 0 at one media unit
    put32(b, 0x124, static_cast<std::uint32_t>((b.size() - kNcch) / 0x200));

    put_text(b, kNcch + 0x100, "NCCH");
    put64(b, kNcch + 0x118, kProgramId);
    put_text(b, kNcch + 0x150, "CTR-P-TEST");
    put32(b, kNcch + 0x180, 0x400); // ExHeader size
    b[kNcch + 0x18F] = 0x04;        // NoCrypto
    put32(b, kNcch + 0x1A0, 3);     // ExeFS at 0x600 in the partition, two units long
    put32(b, kNcch + 0x1A4, 2);
    put32(b, kNcch + 0x1B0, 8);     // RomFS at 0x1000, nine units long
    put32(b, kNcch + 0x1B4, 9);

    const std::size_t exh = kNcch + 0x200;
    put_text(b, exh, "testgame");
    b[exh + 0x0D] = 0x01; // the executable is compressed
    put16(b, exh + 0x0E, 0);
    put32(b, exh + 0x10, 0x00100000); // text
    put32(b, exh + 0x14, 1);
    put32(b, exh + 0x18, 0x20);
    put32(b, exh + 0x1C, 0x4000);     // stack
    put32(b, exh + 0x20, 0x00101000); // ro
    put32(b, exh + 0x24, 1);
    put32(b, exh + 0x28, 0x8);
    put32(b, exh + 0x30, 0x00102000); // data
    put32(b, exh + 0x34, 1);
    put32(b, exh + 0x38, 0x3);
    put32(b, exh + 0x3C, 0x100);      // bss

    const Bytes code = compressed_code();
    put_text(b, kExeFs, ".code");
    put32(b, kExeFs + 8, 0);
    put32(b, kExeFs + 12, static_cast<std::uint32_t>(code.size()));
    std::memcpy(b.data() + kExeFs + 0x200, code.data(), code.size());

    put_text(b, kRomFs, "IVFC");
    put32(b, kRomFs + 0x04, 0x10000);
    put32(b, kRomFs + 0x08, 0x20); // master hash size
    put32(b, kRomFs + 0x4C, 12);   // level 3 blocks of 4 KiB: level 3 starts 0x1000 in

    put32(b, kLevel3 + 0x00, 0x28);
    put32(b, kLevel3 + 0x0C, 0x28); // directories
    put32(b, kLevel3 + 0x10, 0x38);
    put32(b, kLevel3 + 0x1C, 0x60); // files
    put32(b, kLevel3 + 0x20, 0x58);
    put32(b, kLevel3 + 0x24, 0x100); // file data

    const std::size_t dirs = kLevel3 + 0x28;
    put32(b, dirs + 0x00, 0);          // root: its own parent
    put32(b, dirs + 0x04, 0xFFFFFFFF); // no sibling
    put32(b, dirs + 0x08, 0x18);       // child directory "sub"
    put32(b, dirs + 0x0C, 0);          // first file "a.txt"
    put32(b, dirs + 0x10, 0xFFFFFFFF);
    put32(b, dirs + 0x14, 0);
    put32(b, dirs + 0x18 + 0x00, 0); // "sub"
    put32(b, dirs + 0x18 + 0x04, 0xFFFFFFFF);
    put32(b, dirs + 0x18 + 0x08, 0xFFFFFFFF);
    put32(b, dirs + 0x18 + 0x0C, 0x2C); // its file "b.bin"
    put32(b, dirs + 0x18 + 0x10, 0xFFFFFFFF);
    put32(b, dirs + 0x18 + 0x14, 6);
    put_utf16(b, dirs + 0x18 + 0x18, "sub");

    const std::size_t files = kLevel3 + 0x60;
    put32(b, files + 0x00, 0); // "a.txt" in the root
    put32(b, files + 0x04, 0xFFFFFFFF);
    put64(b, files + 0x08, 0);
    put64(b, files + 0x10, 5);
    put32(b, files + 0x18, 0xFFFFFFFF);
    put32(b, files + 0x1C, 10);
    put_utf16(b, files + 0x20, "a.txt");
    put32(b, files + 0x2C + 0x00, 0x18); // "b.bin" in "sub"
    put32(b, files + 0x2C + 0x04, 0xFFFFFFFF);
    put64(b, files + 0x2C + 0x08, 8);
    put64(b, files + 0x2C + 0x10, 3);
    put32(b, files + 0x2C + 0x18, 0xFFFFFFFF);
    put32(b, files + 0x2C + 0x1C, 10);
    put_utf16(b, files + 0x2C + 0x20, "b.bin");

    put_text(b, kLevel3 + 0x100, "hello");
    put_text(b, kLevel3 + 0x108, "abc");
    return b;
}

std::filesystem::path write_temp(const char* name, const Bytes& bytes) {
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

// The title as an installable one (.cia): its header, then certificates, a ticket and metadata of sizes that are not
// multiples of 64, then the title itself.
Bytes build_cia(const Bytes& title) {
    Bytes b(0x2020, 0);
    put32(b, 0x00, 0x2020);
    put32(b, 0x08, 0xA00); // certificates
    put32(b, 0x0C, 0x350); // ticket
    put32(b, 0x10, 0xB34); // title metadata
    put64(b, 0x18, title.size());
    b.resize(0x2040 + 0xA00 + 0x380 + 0xB40, 0xEE);
    b.insert(b.end(), title.begin(), title.end());
    return b;
}

// Why an image does not open, or "" when it does.
std::string opening_error(const char* name, const Bytes& bytes) {
    const auto path = write_temp(name, bytes);
    std::string what;
    try {
        mhf::ctr::CtrImage image{path};
    } catch (const std::exception& e) {
        what = e.what();
    }
    std::filesystem::remove(path);
    return what;
}

bool opening_fails(const char* name, const Bytes& bytes) {
    const auto path = write_temp(name, bytes);
    bool threw = false;
    try {
        mhf::ctr::CtrImage image{path};
    } catch (const std::exception&) {
        threw = true;
    }
    std::filesystem::remove(path);
    return threw;
}

void check_title(mhf::ctr::CtrImage& image) {
    MHF_CHECK(image.program_id() == kProgramId);
    MHF_CHECK(image.product_code() == "CTR-P-TEST");
    const auto& exh = image.exheader();
    MHF_CHECK(exh.title == "testgame");
    MHF_CHECK(exh.code_compressed);
    MHF_CHECK(exh.remaster_version == 0);
    MHF_CHECK(exh.text.address == 0x00100000 && exh.text.pages == 1 && exh.text.size == 0x20);
    MHF_CHECK(exh.ro.address == 0x00101000 && exh.data.address == 0x00102000);
    MHF_CHECK(exh.bss_size == 0x100 && exh.stack_size == 0x4000);

    MHF_CHECK(image.exefs().size() == 1);
    const auto code_file = image.find_exefs(".code");
    MHF_CHECK(code_file.has_value() && code_file->size == compressed_code().size());
    const auto code = image.code();
    MHF_CHECK(std::string(code.begin(), code.end()) == expected_code());

    MHF_CHECK(image.romfs().size() == 2);
    const auto a = image.find("/a.txt");
    const auto b = image.find("/sub/b.bin");
    MHF_CHECK(a.has_value() && b.has_value());
    if (a && b) {
        const auto hello = image.read_file(*a, 0, 5);
        MHF_CHECK(std::string(hello.begin(), hello.end()) == "hello");
        const auto bc = image.read_file(*b, 1, 2);
        MHF_CHECK(std::string(bc.begin(), bc.end()) == "bc");
        bool threw = false;
        try {
            (void)image.read_file(*b, 2, 2);
        } catch (const std::exception&) {
            threw = true;
        }
        MHF_CHECK(threw);
    }
    MHF_CHECK(!image.find("/A.TXT").has_value()); // RomFS paths are case-sensitive
    MHF_CHECK(image.romfs_level3() == image.find("/a.txt")->offset - 0x100); // level 3 starts at its header
}

} // namespace

int main() {
    // The decompressor on its own, then on a stream whose footer points outside it.
    {
        const Bytes code = compressed_code();
        const auto out = mhf::ctr::decompress_code(code);
        MHF_CHECK(std::string(out.begin(), out.end()) == expected_code());
        Bytes bad = code;
        put32(bad, 12, (8u << 24) | 0x100u);
        bool threw = false;
        try {
            (void)mhf::ctr::decompress_code(bad);
        } catch (const std::exception&) {
            threw = true;
        }
        MHF_CHECK(threw);
    }

    const Bytes cartridge = build_cartridge();
    {
        const auto path = write_temp("mhf_test_ctr.cci", cartridge);
        {
            mhf::ctr::CtrImage image{path};
            MHF_CHECK(image.is_cartridge());
            check_title(image);
        }
        std::filesystem::remove(path);
    }
    // The same title on its own (.cxi): the game partition without the NCSD header in front.
    {
        const Bytes cxi(cartridge.begin() + static_cast<std::ptrdiff_t>(kNcch), cartridge.end());
        const auto path = write_temp("mhf_test_ctr.cxi", cxi);
        {
            mhf::ctr::CtrImage image{path};
            MHF_CHECK(!image.is_cartridge());
            check_title(image);
        }
        std::filesystem::remove(path);
    }

    // And installable (.cia), as the game and as its update, whose title id differs only in the bits that say so.
    {
        Bytes title(cartridge.begin() + static_cast<std::ptrdiff_t>(kNcch), cartridge.end());
        const auto path = write_temp("mhf_test_ctr.cia", build_cia(title));
        {
            mhf::ctr::CtrImage image{path};
            MHF_CHECK(!image.is_cartridge() && !image.is_update() && image.base_program_id() == kProgramId);
            check_title(image);
        }
        put64(title, 0x118, kProgramId | mhf::ctr::CtrImage::kUpdateBits);
        write_temp("mhf_test_ctr.cia", build_cia(title));
        {
            mhf::ctr::CtrImage image{path};
            MHF_CHECK(image.is_update() && image.program_id() == 0x0004000E00FF3D00 && image.base_program_id() == kProgramId);
            MHF_CHECK(image.romfs().size() == 2);
        }
        std::filesystem::remove(path);
        const std::string scrambled = opening_error("mhf_test_ctr_encrypted.cia", build_cia(Bytes(title.size(), 0x5A)));
        MHF_CHECK(scrambled.find("encrypted") != std::string::npos);
        Bytes cut = build_cia(title);
        cut.resize(0x2400);
        MHF_CHECK(opening_error("mhf_test_ctr_cut.cia", cut).find("cut short") != std::string::npos);
    }

    Bytes encrypted = cartridge;
    encrypted[kNcch + 0x18F] = 0;
    MHF_CHECK(opening_fails("mhf_test_ctr_encrypted.cci", encrypted));
    MHF_CHECK(opening_fails("mhf_test_ctr_not.bin", Bytes(0x400, 'x')));
    Bytes truncated(cartridge.begin(), cartridge.begin() + static_cast<std::ptrdiff_t>(kRomFs));
    MHF_CHECK(opening_fails("mhf_test_ctr_truncated.cci", truncated));

    return mhf::test::finish("ctr_image");
}
