#include "code_mod.hpp"

#include <cstring>
#include <utility>

namespace mhf::mhfu {

namespace {

constexpr std::uint32_t kRunFlag = 0x80000000u;
constexpr std::uint32_t kEnd = 0xFFFFFFFFu;

struct Cursor {
    std::span<const std::uint8_t> rest;
    bool failed{};

    std::uint32_t word() {
        if (rest.size() < 4) {
            failed = true;
            return 0;
        }
        const std::uint32_t v = rest[0] | rest[1] << 8u | rest[2] << 16u | static_cast<std::uint32_t>(rest[3]) << 24u;
        rest = rest.subspan(4);
        return v;
    }
    std::vector<std::uint8_t> bytes(std::size_t count) {
        if (count == 0 || count > rest.size()) {
            failed = true;
            return {};
        }
        std::vector<std::uint8_t> out(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(count));
        rest = rest.subspan(count);
        return out;
    }
};

bool in_user_memory(std::uint32_t address) { return address >= 0x08800000u && address < 0x0C000000u; }

} // namespace

std::optional<std::vector<CodeBlock>> read_code_mod(std::span<const std::uint8_t> file) {
    Cursor in{file};
    if (file.size() >= 4 && std::memcmp(file.data(), "0.01", 4) == 0) in.rest = in.rest.subspan(4);
    const bool pairs = in.rest.size() >= 4 && in_user_memory(Cursor{in.rest}.word());
    std::vector<CodeBlock> blocks;
    while (in.rest.size() >= 4) { // a list without its end is what the loader would read up to
        CodeBlock b;
        std::uint32_t type = pairs ? 0u : in.word();
        // The loader looks at the lower half of the type, and any negative one is the end.
        if ((type & 0x8000u) != 0) break;
        std::uint32_t length = 0;
        switch (type) {
        case 0: // patch
            b.kind = CodeBlock::Kind::Patch;
            b.address = in.word();
            if (b.address == kEnd) return blocks.empty() ? std::nullopt : std::optional(std::move(blocks));
            length = in.word();
            break;
        case 1: // main
            b.kind = CodeBlock::Kind::Main;
            length = in.word();
            b.id = in.word();
            break;
        case 2: { // hook
            b.kind = CodeBlock::Kind::Hook;
            b.address = in.word();
            const std::uint32_t how = in.word();
            b.offset = static_cast<std::uint16_t>(how);
            b.opcode = static_cast<std::uint8_t>(how >> 16u);
            b.nops = static_cast<std::uint8_t>(how >> 24u);
            break;
        }
        case 3: // init
            b.kind = CodeBlock::Kind::Init;
            length = in.word() | kRunFlag;
            break;
        default: return std::nullopt;
        }
        b.run = (length & kRunFlag) != 0;
        if (b.kind != CodeBlock::Kind::Hook) b.bytes = in.bytes(length & ~kRunFlag);
        if (in.failed) return std::nullopt;
        const bool placed = b.kind == CodeBlock::Kind::Patch || b.kind == CodeBlock::Kind::Hook;
        if (placed && !in_user_memory(b.address)) return std::nullopt;
        if (b.kind == CodeBlock::Kind::Hook && ((b.address & 3u) != 0 || (b.opcode != 0x08 && b.opcode != 0x0C))) return std::nullopt;
        blocks.push_back(std::move(b));
    }
    if (blocks.empty()) return std::nullopt;
    return blocks;
}

} // namespace mhf::mhfu
