// mhf_3ds_info: what a decrypted 3DS image is, for developers (docs/15-mh4u-plan.md, M0).
//
//   mhf_3ds_info <image> [--code-out <file>] [--peek <address>...]
//
// Prints the title's identification, the executable's layout and a RomFS summary. --code-out writes the decompressed
// executable to a local file (research/ only: it is game code). --peek prints 8 bytes of the executable at an address,
// to compare with another tool's reading.

#include "ctr_image.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

void print_segment(const char* name, const mhf::ctr::CtrImage::Segment& s) {
    std::printf("  %-5s address 0x%08X, %u pages, %u bytes\n", name, s.address, s.pages, s.size);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: mhf_3ds_info <image> [--code-out <file>] [--peek <address>...]\n");
        return 2;
    }
    std::string code_out;
    std::vector<std::uint32_t> peeks;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--code-out" && i + 1 < argc) {
            code_out = argv[++i];
        } else if (arg == "--peek") {
            while (i + 1 < argc && argv[i + 1][0] != '-') {
                peeks.push_back(static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0)));
            }
        } else {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return 2;
        }
    }
    try {
        mhf::ctr::CtrImage image{argv[1]};
        const auto& exh = image.exheader();
        std::printf("%s, %llu bytes\n", image.is_cartridge() ? "cartridge image (NCSD)" : "title (NCCH)",
                    static_cast<unsigned long long>(image.image_size()));
        std::printf("program id %016llX, product %s, ExHeader title %s, version %u\n",
                    static_cast<unsigned long long>(image.program_id()), image.product_code().c_str(),
                    exh.title.c_str(), exh.remaster_version);
        std::printf("executable%s:\n", exh.code_compressed ? " (compressed)" : "");
        print_segment("text", exh.text);
        print_segment("ro", exh.ro);
        print_segment("data", exh.data);
        std::printf("  bss %u bytes, stack %u bytes\n", exh.bss_size, exh.stack_size);
        for (const auto& f : image.exefs()) {
            std::printf("ExeFS %-8s %u bytes\n", f.name.c_str(), f.size);
        }
        std::map<std::string, unsigned> kinds;
        std::uint64_t total = 0;
        for (const auto& f : image.romfs()) {
            const auto slash = f.path.rfind('/');
            const auto dot = f.path.rfind('.');
            ++kinds[dot != std::string::npos && dot > slash ? f.path.substr(dot + 1) : "(none)"];
            total += f.size;
        }
        std::printf("RomFS: %zu files, %llu MiB\n", image.romfs().size(), static_cast<unsigned long long>(total >> 20));
        for (const auto& [kind, count] : kinds) {
            std::printf("  .%s %u\n", kind.c_str(), count);
        }

        const auto code = image.code();
        // The segments follow each other a page apart: text, then ro, then data.
        const std::uint64_t expected = (static_cast<std::uint64_t>(exh.text.pages) + exh.ro.pages) * 0x1000 + exh.data.size;
        std::printf("executable decompressed: %zu bytes (text and ro pages plus data: %llu) %s\n", code.size(),
                    static_cast<unsigned long long>(expected), code.size() >= expected ? "ok" : "SHORT");
        for (const std::uint32_t address : peeks) {
            const std::uint64_t at = static_cast<std::uint64_t>(address) - exh.text.address;
            if (address < exh.text.address || at + 8 > code.size()) {
                std::printf("peek 0x%08X: outside the executable\n", address);
                continue;
            }
            std::printf("peek 0x%08X:", address);
            for (int i = 0; i < 8; ++i) {
                std::printf(" %02X", code[at + i]);
            }
            std::printf("\n");
        }
        if (!code_out.empty()) {
            std::ofstream(code_out, std::ios::binary)
                .write(reinterpret_cast<const char*>(code.data()), static_cast<std::streamsize>(code.size()));
            std::printf("wrote %s\n", code_out.c_str());
        }
        return code.size() >= expected ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
