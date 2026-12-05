#pragma once

#include <cstdint>
#include <optional>

namespace mhf::mhfu::research {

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

} // namespace mhf::mhfu::research
