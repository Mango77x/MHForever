// Developer-only metadata scanner; run on the player's own verified executable
// and extracted overlays. Never prints instruction words or memory contents.
#include "progress_xrefs.hpp"
#include "data_bin.hpp"
#include "psprecomp/elf32.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace mhf::mhfu::research;
constexpr std::uint32_t execute_flag = 4;
constexpr std::uint32_t progbits = 1;

std::uint32_t number(std::string_view value) {
    if (value.starts_with("0x") || value.starts_with("0X")) value.remove_prefix(2);
    std::uint32_t n{};
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), n, 16);
    if (ec != std::errc{} || end != value.data() + value.size() || n == 0u)
        throw std::runtime_error("invalid nonzero hex target");
    return n;
}

const char *savedata_import(std::uint32_t nid) {
    switch (nid) {
    case 0x50c4cd57u: return "SavedataInitStart";
    case 0xd4b95ffbu: return "SavedataUpdate";
    case 0x8874dbe0u: return "SavedataGetStatus";
    case 0x9790b33cu: return "SavedataShutdownStart";
    default: return nullptr;
    }
}

using Imports = std::map<std::uint32_t, std::string>;
using Targets = std::vector<std::uint32_t>;

template <typename Read>
void scan(const std::string &module, std::uint32_t base, std::uint32_t size,
          const Imports &imports, const Targets &targets, const Targets &calls, Read read,
          std::optional<std::uint32_t> overlay_id = std::nullopt) {
    std::string prefix = "module=" + module;
    if (overlay_id) prefix += " overlay_id=" + std::to_string(*overlay_id);
    if ((base & 3u) || static_cast<std::uint64_t>(base) + size > 0x100000000ull)
        throw std::runtime_error("invalid code range");
    for (std::uint64_t off = 0; off + 4u <= size; off += 4u) {
        const auto pc = base + static_cast<std::uint32_t>(off);
        const auto word = read(static_cast<std::uint32_t>(off));
        if (const auto dest = direct_jump_target(pc, word)) {
            if (const auto it = imports.find(*dest); it != imports.end())
                std::printf("%s pc=%08X kind=%s target=%08X import=%s\n",
                    prefix.c_str(), pc, (word >> 26) == 3u ? "jal" : "j", *dest, it->second.c_str());
            else if (std::find(calls.begin(), calls.end(), *dest) != calls.end())
                std::printf("%s pc=%08X kind=%s target=%08X candidate-function\n",
                    prefix.c_str(), pc, (word >> 26) == 3u ? "jal" : "j", *dest);
        }
        if (off + 8u <= size) {
            const auto next = read(static_cast<std::uint32_t>(off + 4u));
            const auto address = adjacent_address(word, next);
            if (address && std::find(targets.begin(), targets.end(), *address) != targets.end())
                std::printf("%s pc=%08X kind=address-pair target=%08X\n",
                    prefix.c_str(), pc, *address);
            const auto access = adjacent_memory_reference(word, next);
            if (access && std::find(targets.begin(), targets.end(), access->address) != targets.end())
                std::printf("%s pc=%08X kind=%s target=%08X lui_pc=%08X\n",
                    prefix.c_str(), pc + 4u, access->store ? "absolute-store" : "absolute-load", access->address, pc);
        }
    }
}

std::uint32_t read_le32(const std::vector<std::uint8_t> &bytes, std::uint32_t off) {
    const auto pos = static_cast<std::size_t>(off);
    return static_cast<std::uint32_t>(bytes.at(pos)) |
        (static_cast<std::uint32_t>(bytes.at(pos + 1u)) << 8u) |
        (static_cast<std::uint32_t>(bytes.at(pos + 2u)) << 16u) |
        (static_cast<std::uint32_t>(bytes.at(pos + 3u)) << 24u);
}
} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: mhfu_progress_xrefs <verified plain fixed ELF> [--overlays <local dir>] [--address <hex>]... [--call-target <hex>]...\n");
        return 2;
    }
    try {
        fs::path overlay_dir;
        Targets targets, calls;
        for (int i = 2; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--overlays" && i + 1 < argc) overlay_dir = argv[++i];
            else if (arg == "--address" && i + 1 < argc) targets.push_back(number(argv[++i]));
            else if (arg == "--call-target" && i + 1 < argc) {
                const auto target = number(argv[++i]);
                if (target & 3u) throw std::runtime_error("unaligned call target");
                calls.push_back(target);
            }
            else throw std::runtime_error("invalid argument");
        }
        const auto elf = psprecomp::Elf32Image::from_file(argv[1]);
        if (elf.type() != 2u) throw std::runtime_error("only fixed-address EXEC ELFs supported");
        psprecomp::GuestMemory memory;
        (void)elf.load_and_relocate(memory);
        const auto module = elf.find_module_info(memory);
        if (!module) throw std::runtime_error("PSP module metadata not found");
        Imports imports;
        for (const auto &imp : elf.scan_imports(memory, *module)) {
            if (imp.library != "sceUtility") continue;
            if (const char *name = savedata_import(imp.nid)) {
                imports.emplace(imp.stub_address, name);
                std::printf("import=%s stub=%08X\n", name, imp.stub_address);
            }
        }
        if (imports.size() != 4u)
            std::fprintf(stderr, "warning: found %zu of four savedata import stubs\n", imports.size());
        for (const auto &section : elf.sections()) {
            if (section.type != progbits || (section.flags & execute_flag) == 0 || !section.size) continue;
            const auto base = elf.section_runtime_address(section);
            if (!memory.contains(base, section.size)) throw std::runtime_error("ELF code section outside guest memory");
            scan("executable", base, section.size, imports, targets, calls,
                [&](std::uint32_t off) { return memory.load32(base + off); });
        }
        if (!overlay_dir.empty()) {
            std::vector<fs::path> overlays;
            for (const auto &entry : fs::directory_iterator(overlay_dir))
                if (entry.is_regular_file() && entry.path().extension() == ".ovl") overlays.push_back(entry.path());
            std::sort(overlays.begin(), overlays.end());
            if (overlays.empty()) throw std::runtime_error("no local overlay files found");
            for (const auto &path : overlays) {
                std::ifstream in(path, std::ios::binary);
                if (!in) throw std::runtime_error("cannot read overlay");
                const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
                const auto header = mhf::mhfu::parse_overlay_header(bytes);
                if (!header || bytes.size() != static_cast<std::uint64_t>(header->kSize) + header->text_size + header->data_size ||
                    static_cast<std::uint64_t>(header->load_address) + bytes.size() > 0x100000000ull)
                    throw std::runtime_error("malformed overlay");
                // Same range as the recompiler: constructors may follow data.
                // This includes data, so matches are candidates, not disassembly.
                const std::string label = path.filename().string();
                if (!valid_overlay_module_name(label, header->name))
                    throw std::runtime_error("overlay filename does not match a valid header module name");
                const auto begin = static_cast<std::uint32_t>(header->kSize);
                scan(label, header->load_address + begin, static_cast<std::uint32_t>(bytes.size() - begin),
                    imports, targets, calls, [&](std::uint32_t off) { return read_le32(bytes, begin + off); },
                    header->overlay_id);
            }
        }
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "progress xrefs: %s\n", e.what());
        return 1;
    }
}
