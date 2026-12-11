#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace mhf::mhfu::research {

// The regional manifest and --award-call-site use the extracted filename,
// not the numeric overlay header ID. Reject renamed or unsafe module tokens.
inline bool valid_overlay_module_name(std::string_view filename, std::string_view header_name) {
    if (filename != header_name || !filename.ends_with(".ovl") || filename.size() <= 4) return false;
    for (const char c : filename.substr(0, filename.size() - 4)) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

// Fixed-address Allegrex code only; these helpers identify syntactic references,
// not function boundaries, execution, or the meaning of the target.
inline std::optional<std::uint32_t> direct_jump_target(std::uint32_t pc, std::uint32_t word) {
    const auto op = word >> 26;
    if (op != 2u && op != 3u) return std::nullopt;
    return ((pc + 4u) & 0xf0000000u) | ((word & 0x03ffffffu) << 2u);
}

inline std::optional<std::uint32_t> adjacent_address(std::uint32_t hi, std::uint32_t lo) {
    if ((hi >> 26) != 0x0fu || ((hi >> 21) & 31u) != 0u) return std::nullopt;
    const auto reg = (hi >> 16) & 31u;
    if (!reg || ((lo >> 21) & 31u) != reg || ((lo >> 16) & 31u) == 0u) return std::nullopt;
    const auto upper = (hi & 0xffffu) << 16u;
    const auto lower = lo & 0xffffu;
    if ((lo >> 26) == 0x0du) return upper | lower; // ori
    if ((lo >> 26) == 0x09u) return upper + lower - ((lower & 0x8000u) ? 0x10000u : 0u); // addiu
    return std::nullopt;
}

struct MemoryReference {
    std::uint32_t address;
    bool store;
};

// Recognize direct absolute loads/stores formed by LUI plus a signed
// 16-bit memory displacement. This finds pointer slots as well as direct
// data accesses. It deliberately does not follow registers across instructions.
inline std::optional<MemoryReference> adjacent_memory_reference(std::uint32_t hi, std::uint32_t access) {
    if ((hi >> 26) != 0x0fu || ((hi >> 21) & 31u) != 0u) return std::nullopt;
    const auto reg = (hi >> 16) & 31u;
    if (!reg || ((access >> 21) & 31u) != reg) return std::nullopt;
    const auto op = access >> 26;
    // Integer byte/halfword/word accesses only. No interpretation of the
    // pointer value, and no claim that an instruction is executed.
    const bool load = op == 0x20u || op == 0x21u || op == 0x23u || op == 0x24u || op == 0x25u;
    const bool store = op == 0x28u || op == 0x29u || op == 0x2bu;
    if (!load && !store) return std::nullopt;
    const auto low = access & 0xffffu;
    return MemoryReference{((hi & 0xffffu) << 16u) + low - ((low & 0x8000u) ? 0x10000u : 0u), store};
}

} // namespace mhf::mhfu::research
