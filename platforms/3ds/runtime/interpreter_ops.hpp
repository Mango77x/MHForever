#pragma once

// What the ARM instructions have in common, for the two ways the interpreter runs them (interpreter.cpp, one at a time;
// interpreter_run.cpp, many).

#include "recomp_abi.hpp"

#include <bit>
#include <cstdint>

namespace mhf::ctr::ops {

using recomp::Context;

inline bool condition(const Context& c, std::uint32_t cond) {
    switch (cond) {
    case 0x0: return c.z;
    case 0x1: return !c.z;
    case 0x2: return c.c;
    case 0x3: return !c.c;
    case 0x4: return c.n;
    case 0x5: return !c.n;
    case 0x6: return c.v;
    case 0x7: return !c.v;
    case 0x8: return c.c && !c.z;
    case 0x9: return !c.c || c.z;
    case 0xA: return c.n == c.v;
    case 0xB: return c.n != c.v;
    case 0xC: return !c.z && c.n == c.v;
    case 0xD: return c.z || c.n != c.v;
    default: return true;
    }
}

inline std::uint32_t swap_bytes(std::uint32_t v) {
    return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
}

inline void set_nz(Context& c, std::uint32_t v) {
    c.n = static_cast<std::uint8_t>(v >> 31);
    c.z = v == 0;
}

inline std::uint32_t add_carry(Context& c, std::uint32_t a, std::uint32_t b, std::uint32_t carry, bool flags) {
    const std::uint64_t wide = static_cast<std::uint64_t>(a) + b + carry;
    const auto result = static_cast<std::uint32_t>(wide);
    if (flags) {
        set_nz(c, result);
        c.c = static_cast<std::uint8_t>(wide >> 32);
        c.v = static_cast<std::uint8_t>((~(a ^ b) & (a ^ result)) >> 31);
    }
    return result;
}

// A shifted operand: by an immediate (type 0 LSL, 1 LSR, 2 ASR, 3 ROR; 0 meaning 32 for LSR/ASR and RRX for ROR),
// or by a register's bottom byte.
inline std::uint32_t shift_imm(std::uint32_t v, std::uint32_t type, std::uint32_t amount, std::uint8_t carry_in, std::uint8_t& carry) {
    carry = carry_in;
    switch (type) {
    case 0:
        if (amount == 0) return v;
        carry = static_cast<std::uint8_t>(v >> (32 - amount) & 1);
        return v << amount;
    case 1:
        if (amount == 0) {
            carry = static_cast<std::uint8_t>(v >> 31);
            return 0;
        }
        carry = static_cast<std::uint8_t>(v >> (amount - 1) & 1);
        return v >> amount;
    case 2:
        if (amount == 0) amount = 32;
        if (amount >= 32) {
            carry = static_cast<std::uint8_t>(v >> 31);
            return static_cast<std::uint32_t>(static_cast<std::int32_t>(v) >> 31);
        }
        carry = static_cast<std::uint8_t>(v >> (amount - 1) & 1);
        return static_cast<std::uint32_t>(static_cast<std::int32_t>(v) >> amount);
    default:
        if (amount == 0) { // RRX
            carry = static_cast<std::uint8_t>(v & 1);
            return static_cast<std::uint32_t>(carry_in) << 31 | v >> 1;
        }
        carry = static_cast<std::uint8_t>(v >> (amount - 1) & 1);
        return std::rotr(v, static_cast<int>(amount));
    }
}

inline std::uint32_t shift_reg(std::uint32_t v, std::uint32_t type, std::uint32_t amount, std::uint8_t carry_in, std::uint8_t& carry) {
    amount &= 0xFF;
    carry = carry_in;
    if (amount == 0) return v;
    switch (type) {
    case 0:
        if (amount < 32) {
            carry = static_cast<std::uint8_t>(v >> (32 - amount) & 1);
            return v << amount;
        }
        carry = amount == 32 ? static_cast<std::uint8_t>(v & 1) : 0;
        return 0;
    case 1:
        if (amount < 32) {
            carry = static_cast<std::uint8_t>(v >> (amount - 1) & 1);
            return v >> amount;
        }
        carry = amount == 32 ? static_cast<std::uint8_t>(v >> 31) : 0;
        return 0;
    case 2:
        if (amount < 32) {
            carry = static_cast<std::uint8_t>(v >> (amount - 1) & 1);
            return static_cast<std::uint32_t>(static_cast<std::int32_t>(v) >> amount);
        }
        carry = static_cast<std::uint8_t>(v >> 31);
        return static_cast<std::uint32_t>(static_cast<std::int32_t>(v) >> 31);
    default: {
        const std::uint32_t r = amount & 31;
        carry = static_cast<std::uint8_t>((r == 0 ? v >> 31 : v >> (r - 1)) & 1);
        return std::rotr(v, static_cast<int>(r));
    }
    }
}

} // namespace mhf::ctr::ops
