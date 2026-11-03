#include "interpreter.hpp"

#include "guest_memory.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace mhf::ctr {

namespace {

using recomp::Context;

bool condition(const Context& c, std::uint32_t cond) {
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

std::uint32_t swap_bytes(std::uint32_t v) {
    return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
}

void set_nz(Context& c, std::uint32_t v) {
    c.n = static_cast<std::uint8_t>(v >> 31);
    c.z = v == 0;
}

std::uint32_t add_carry(Context& c, std::uint32_t a, std::uint32_t b, std::uint32_t carry, bool flags) {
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
std::uint32_t shift_imm(std::uint32_t v, std::uint32_t type, std::uint32_t amount, std::uint8_t carry_in, std::uint8_t& carry) {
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

std::uint32_t shift_reg(std::uint32_t v, std::uint32_t type, std::uint32_t amount, std::uint8_t carry_in, std::uint8_t& carry) {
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

float as_float(std::uint32_t v) { return std::bit_cast<float>(v); }
std::uint32_t float_bits(float f) { return std::bit_cast<std::uint32_t>(f); }

double get_double(const Context& c, std::uint32_t d) {
    return std::bit_cast<double>(static_cast<std::uint64_t>(c.vfp[d * 2 + 1]) << 32 | c.vfp[d * 2]);
}

void set_double(Context& c, std::uint32_t d, double value) {
    const auto bits = std::bit_cast<std::uint64_t>(value);
    c.vfp[d * 2] = static_cast<std::uint32_t>(bits);
    c.vfp[d * 2 + 1] = static_cast<std::uint32_t>(bits >> 32);
}

template <typename T>
std::uint32_t compare_flags(T a, T b) {
    if (std::isnan(a) || std::isnan(b)) return 0x3; // C V
    if (a == b) return 0x6;                         // Z C
    if (a < b) return 0x8;                          // N
    return 0x2;                                     // C
}

// Rounds to an integer as FPSCR's mode says (bits 22-23: nearest, +inf, -inf, zero), or toward zero when asked.
double round_mode(double v, std::uint32_t fpscr, bool toward_zero) {
    const std::uint32_t mode = toward_zero ? 3 : fpscr >> 22 & 3;
    switch (mode) {
    case 0: return std::nearbyint(v);
    case 1: return std::ceil(v);
    case 2: return std::floor(v);
    default: return std::trunc(v);
    }
}

std::uint32_t to_unsigned(double v) {
    if (std::isnan(v) || v <= 0) return 0;
    if (v >= 4294967295.0) return 0xFFFFFFFF;
    return static_cast<std::uint32_t>(v);
}

std::int32_t to_signed(double v) {
    if (std::isnan(v)) return 0;
    if (v <= -2147483648.0) return std::numeric_limits<std::int32_t>::min();
    if (v >= 2147483647.0) return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
}

std::uint32_t extend(std::uint32_t v, std::uint32_t kind) {
    // 0 signed byte pairs (XTB16), 2 signed byte, 3 signed halfword, 4 unsigned byte pairs, 6 unsigned byte, 7 halfword
    switch (kind) {
    case 0: return (static_cast<std::uint32_t>(static_cast<std::int8_t>(v)) & 0xFFFF) |
                   static_cast<std::uint32_t>(static_cast<std::int8_t>(v >> 16)) << 16;
    case 2: return static_cast<std::uint32_t>(static_cast<std::int8_t>(v));
    case 3: return static_cast<std::uint32_t>(static_cast<std::int16_t>(v));
    case 4: return v & 0x00FF00FF;
    case 6: return v & 0xFF;
    default: return v & 0xFFFF;
    }
}

} // namespace

Interpreter::Result Interpreter::step(Context& ctx) {
    const std::uint32_t pc = ctx.r[15];
    if (ctx.thumb) {
        return thumb(ctx, memory_.read16(pc), pc);
    }
    return arm(ctx, memory_.read32(pc), pc);
}

Interpreter::Result Interpreter::execute(Context& ctx, std::uint32_t address, std::uint32_t opcode, bool is_thumb) {
    ctx.r[15] = address;
    ctx.thumb = is_thumb ? 1 : 0;
    return is_thumb ? thumb(ctx, static_cast<std::uint16_t>(opcode), address) : arm(ctx, opcode, address);
}

Interpreter::Result Interpreter::arm(Context& c, std::uint32_t op, std::uint32_t pc) {
    auto& r = c.r;
    const auto reg = [&](std::uint32_t n) { return n == 15 ? pc + 8 : r[n]; };
    const auto undefined = [&] {
        undefined_opcode = op;
        return Result::Undefined;
    };
    r[15] = pc + 4;
    const std::uint32_t cond = op >> 28;
    if (cond == 0xF) {
        if ((op & 0xFE000000) == 0xFA000000) { // BLX to Thumb
            const auto offset = static_cast<std::int32_t>(op << 8) >> 6;
            r[14] = pc + 4;
            r[15] = pc + 8 + static_cast<std::uint32_t>(offset) + ((op >> 23) & 2);
            c.thumb = 1;
            return Result::Ok;
        }
        if ((op & 0xFD70F000) == 0xF550F000 || op == 0xF57FF01F || (op & 0xFFFFFFF0) == 0xF57FF040 ||
            (op & 0xFFFFFFF0) == 0xF57FF050) { // PLD, CLREX, DSB, DMB
            if (op == 0xF57FF01F) c.exclusive = 0;
            return Result::Ok;
        }
        return undefined();
    }
    if (!condition(c, cond)) {
        return Result::Ok;
    }
    const std::uint32_t rn = op >> 16 & 15;
    const std::uint32_t rd = op >> 12 & 15;
    const std::uint32_t rs = op >> 8 & 15;
    const std::uint32_t rm = op & 15;
    const auto write_pc_interworking = [&](std::uint32_t value) {
        c.thumb = static_cast<std::uint8_t>(value & 1);
        r[15] = value & (c.thumb ? ~1u : ~3u);
    };

    switch (op >> 25 & 7) {
    case 0:
    case 1: {
        const bool immediate = (op >> 25 & 1) != 0;
        if (!immediate) {
            if ((op & 0x0FFFFFF0) == 0x012FFF10) { // BX
                write_pc_interworking(reg(rm));
                return Result::Ok;
            }
            if ((op & 0x0FFFFFF0) == 0x012FFF30) { // BLX register
                const std::uint32_t target = reg(rm);
                r[14] = pc + 4;
                write_pc_interworking(target);
                return Result::Ok;
            }
            if ((op & 0x0FFF0FF0) == 0x016F0F10) { // CLZ
                r[rd] = static_cast<std::uint32_t>(std::countl_zero(reg(rm)));
                return Result::Ok;
            }
            if ((op & 0x0FBF0FFF) == 0x010F0000) { // MRS from CPSR: the flags, and user mode
                r[rd] = static_cast<std::uint32_t>(c.n) << 31 | static_cast<std::uint32_t>(c.z) << 30 |
                        static_cast<std::uint32_t>(c.c) << 29 | static_cast<std::uint32_t>(c.v) << 28 |
                        static_cast<std::uint32_t>(c.q) << 27 | static_cast<std::uint32_t>(c.ge & 15) << 16 |
                        static_cast<std::uint32_t>(c.thumb) << 5 | 0x10;
                return Result::Ok;
            }
            if ((op & 0x0FB0FFF0) == 0x0120F000) { // MSR CPSR from a register: the flags the mask names
                const std::uint32_t v = reg(rm);
                if (op & (1u << 19)) {
                    c.n = v >> 31 & 1;
                    c.z = v >> 30 & 1;
                    c.c = v >> 29 & 1;
                    c.v = v >> 28 & 1;
                    c.q = v >> 27 & 1;
                }
                if (op & (1u << 18)) c.ge = static_cast<std::uint8_t>(v >> 16 & 15);
                return Result::Ok;
            }
            if ((op & 0x0FB00FF0) == 0x01000090) { // SWP, SWPB
                const std::uint32_t address = reg(rn);
                if (op & (1u << 22)) {
                    const std::uint8_t old = memory_.read8(address);
                    const auto v = static_cast<std::uint8_t>(reg(rm));
                    memory_.guest_write(address, &v, 1);
                    r[rd] = old;
                } else {
                    const std::uint32_t old = memory_.read32(address);
                    const std::uint32_t v = reg(rm);
                    memory_.guest_write(address, &v, 4);
                    r[rd] = old;
                }
                return Result::Ok;
            }
            if ((op & 0x0F8000F0) == 0x01800090) { // LDREX/STREX and their byte, halfword and doubleword forms
                const std::uint32_t size_bits = op >> 21 & 3; // 0 word, 1 doubleword, 2 byte, 3 halfword
                const std::uint32_t address = reg(rn);
                const bool load = (op & (1u << 20)) != 0;
                if (load) {
                    switch (size_bits) {
                    case 0: r[rd] = memory_.read32(address); break;
                    case 1: r[rd] = memory_.read32(address); r[rd + 1] = memory_.read32(address + 4); break;
                    case 2: r[rd] = memory_.read8(address); break;
                    default: r[rd] = memory_.read16(address); break;
                    }
                    c.exclusive = 1;
                    c.exclusive_address = address;
                } else {
                    if (c.exclusive && c.exclusive_address == address) {
                        switch (size_bits) {
                        case 0: { const std::uint32_t v = r[rm]; memory_.guest_write(address, &v, 4); break; }
                        case 1: { const std::uint32_t v[2] = {r[rm], r[rm + 1]}; memory_.guest_write(address, v, 8); break; }
                        case 2: { const auto v = static_cast<std::uint8_t>(r[rm]); memory_.guest_write(address, &v, 1); break; }
                        default: { const auto v = static_cast<std::uint16_t>(r[rm]); memory_.guest_write(address, &v, 2); break; }
                        }
                        r[rd] = 0;
                    } else {
                        r[rd] = 1;
                    }
                    c.exclusive = 0;
                }
                return Result::Ok;
            }
            if ((op & 0x0FC000F0) == 0x00000090) { // MUL, MLA
                const std::uint32_t result = reg(rm) * reg(rs) + ((op & (1u << 21)) ? reg(rd) : 0);
                r[rn] = result; // Rd is in bits 16-19 here, the accumulator in 12-15
                if (op & (1u << 20)) set_nz(c, result);
                return Result::Ok;
            }
            if ((op & 0x0FF000F0) == 0x00400090) { // UMAAL
                const std::uint64_t result = static_cast<std::uint64_t>(reg(rm)) * reg(rs) + r[rd] + r[rn];
                r[rd] = static_cast<std::uint32_t>(result);
                r[rn] = static_cast<std::uint32_t>(result >> 32);
                return Result::Ok;
            }
            if ((op & 0x0F8000F0) == 0x00800090) { // UMULL, UMLAL, SMULL, SMLAL
                std::uint64_t result = 0;
                if (op & (1u << 22)) {
                    result = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(reg(rm))) *
                                                        static_cast<std::int32_t>(reg(rs)));
                } else {
                    result = static_cast<std::uint64_t>(reg(rm)) * reg(rs);
                }
                if (op & (1u << 21)) result += static_cast<std::uint64_t>(r[rn]) << 32 | r[rd];
                r[rd] = static_cast<std::uint32_t>(result);
                r[rn] = static_cast<std::uint32_t>(result >> 32);
                if (op & (1u << 20)) {
                    c.n = static_cast<std::uint8_t>(result >> 63);
                    c.z = result == 0;
                }
                return Result::Ok;
            }
            if ((op & 0x0F900090) == 0x01000080) { // signed 16-bit multiplies
                const bool x = (op >> 5 & 1) != 0;
                const bool y = (op >> 6 & 1) != 0;
                const auto half = [](std::uint32_t v, bool top) { return static_cast<std::int32_t>(static_cast<std::int16_t>(top ? v >> 16 : v)); };
                switch (op >> 21 & 3) {
                case 0: { // SMLAxy
                    const std::int64_t sum = static_cast<std::int64_t>(half(reg(rm), x)) * half(reg(rs), y) + static_cast<std::int32_t>(r[rd]);
                    if (sum != static_cast<std::int32_t>(sum)) c.q = 1;
                    r[rn] = static_cast<std::uint32_t>(sum);
                    return Result::Ok;
                }
                case 1: { // SMLAWy (bit 5 clear) or SMULWy
                    const std::int64_t product = static_cast<std::int64_t>(static_cast<std::int32_t>(reg(rm))) * half(reg(rs), y);
                    std::int64_t value = product >> 16;
                    if (!x) {
                        value += static_cast<std::int32_t>(r[rd]);
                        if (value != static_cast<std::int32_t>(value)) c.q = 1;
                    }
                    r[rn] = static_cast<std::uint32_t>(value);
                    return Result::Ok;
                }
                case 2: { // SMLALxy
                    std::int64_t acc = static_cast<std::int64_t>(static_cast<std::uint64_t>(r[rn]) << 32 | r[rd]);
                    acc += static_cast<std::int64_t>(half(reg(rm), x)) * half(reg(rs), y);
                    r[rd] = static_cast<std::uint32_t>(acc);
                    r[rn] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(acc) >> 32);
                    return Result::Ok;
                }
                default: // SMULxy
                    r[rn] = static_cast<std::uint32_t>(half(reg(rm), x) * half(reg(rs), y));
                    return Result::Ok;
                }
            }
            if ((op & 0x0F9000F0) == 0x01000050) { // QADD, QSUB, QDADD, QDSUB
                const auto saturate = [&](std::int64_t v) {
                    if (v > INT32_MAX) { c.q = 1; return static_cast<std::uint32_t>(INT32_MAX); }
                    if (v < INT32_MIN) { c.q = 1; return static_cast<std::uint32_t>(INT32_MIN); }
                    return static_cast<std::uint32_t>(v);
                };
                std::int64_t b = static_cast<std::int32_t>(reg(rn));
                if (op & (1u << 22)) b = static_cast<std::int32_t>(saturate(b * 2));
                const std::int64_t a = static_cast<std::int32_t>(reg(rm));
                r[rd] = saturate((op & (1u << 21)) ? a - b : a + b);
                return Result::Ok;
            }
            if ((op & 0x0E000090) == 0x00000090 && (op & 0x60) != 0) { // halfword, signed and doubleword transfers
                const bool pre = (op >> 24 & 1) != 0;
                const bool up = (op >> 23 & 1) != 0;
                const bool imm = (op >> 22 & 1) != 0;
                const bool writeback = (op >> 21 & 1) != 0;
                const bool load = (op >> 20 & 1) != 0;
                const std::uint32_t sh = op >> 5 & 3;
                const std::uint32_t offset = imm ? ((op >> 4 & 0xF0) | (op & 0xF)) : reg(rm);
                const std::uint32_t base = reg(rn);
                const std::uint32_t target = up ? base + offset : base - offset;
                const std::uint32_t address = pre ? target : base;
                if (load && sh == 1) r[rd] = memory_.read16(address);
                else if (load && sh == 2) r[rd] = static_cast<std::uint32_t>(static_cast<std::int8_t>(memory_.read8(address)));
                else if (load && sh == 3) r[rd] = static_cast<std::uint32_t>(static_cast<std::int16_t>(memory_.read16(address)));
                else if (sh == 1) { const auto v = static_cast<std::uint16_t>(reg(rd)); memory_.guest_write(address, &v, 2); }
                else if (sh == 2) { r[rd] = memory_.read32(address); r[rd + 1] = memory_.read32(address + 4); } // LDRD
                else { const std::uint32_t v[2] = {reg(rd), reg(rd + 1)}; memory_.guest_write(address, v, 8); } // STRD
                if ((!pre || writeback) && !(load && rn == rd)) r[rn] = target;
                if (load && rd == 15) write_pc_interworking(r[15]);
                return Result::Ok;
            }
        } else if ((op & 0x0FB0F000) == 0x0320F000) { // MSR CPSR from an immediate, or a hint (NOP, YIELD, WFE, SEV)
            if ((op & 0x0FFFFF00) == 0x0320F000) return Result::Ok;
            const std::uint32_t v = std::rotr(op & 0xFF, static_cast<int>((op >> 8 & 15) * 2));
            if (op & (1u << 19)) {
                c.n = v >> 31 & 1;
                c.z = v >> 30 & 1;
                c.c = v >> 29 & 1;
                c.v = v >> 28 & 1;
                c.q = v >> 27 & 1;
            }
            return Result::Ok;
        }
        // Data processing.
        std::uint8_t carry = c.c;
        std::uint32_t operand = 0;
        if (immediate) {
            const std::uint32_t rotate = (op >> 8 & 15) * 2;
            operand = std::rotr(op & 0xFF, static_cast<int>(rotate));
            if (rotate != 0) carry = static_cast<std::uint8_t>(operand >> 31);
        } else if (op & 0x10) {
            if ((op & 0x80) != 0) return undefined();
            // A register shifted by a register: PC reads 12 ahead here.
            const std::uint32_t value = rm == 15 ? pc + 12 : r[rm];
            operand = shift_reg(value, op >> 5 & 3, r[rs], c.c, carry);
        } else {
            operand = shift_imm(reg(rm), op >> 5 & 3, op >> 7 & 31, c.c, carry);
        }
        const std::uint32_t a = (!immediate && (op & 0x10) && rn == 15) ? pc + 12 : reg(rn);
        const bool s = (op >> 20 & 1) != 0;
        std::uint32_t result = 0;
        bool write = true;
        switch (op >> 21 & 15) {
        case 0x0: result = a & operand; break;
        case 0x1: result = a ^ operand; break;
        case 0x2: result = add_carry(c, a, ~operand, 1, s); break;
        case 0x3: result = add_carry(c, operand, ~a, 1, s); break;
        case 0x4: result = add_carry(c, a, operand, 0, s); break;
        case 0x5: result = add_carry(c, a, operand, c.c, s); break;
        case 0x6: result = add_carry(c, a, ~operand, c.c, s); break;
        case 0x7: result = add_carry(c, operand, ~a, c.c, s); break;
        case 0x8: result = a & operand; write = false; break;
        case 0x9: result = a ^ operand; write = false; break;
        case 0xA: result = add_carry(c, a, ~operand, 1, true); write = false; break;
        case 0xB: result = add_carry(c, a, operand, 0, true); write = false; break;
        case 0xC: result = a | operand; break;
        case 0xD: result = operand; break;
        case 0xE: result = a & ~operand; break;
        default: result = ~operand; break;
        }
        const std::uint32_t opcode = op >> 21 & 15;
        const bool logical = opcode <= 1 || (opcode >= 8 && opcode <= 9) || opcode >= 0xC;
        if ((s || !write) && logical) {
            set_nz(c, result);
            c.c = carry;
        }
        if (write) {
            if (rd == 15) {
                r[15] = result & ~3u;
            } else {
                r[rd] = result;
            }
        }
        return Result::Ok;
    }
    case 2:
    case 3: {
        const bool reg_offset = (op >> 25 & 1) != 0;
        if (reg_offset && (op & 0x10)) { // media instructions
            if ((op & 0x0FFF0FF0) == 0x06BF0F30) { r[rd] = swap_bytes(reg(rm)); return Result::Ok; } // REV
            if ((op & 0x0FFF0FF0) == 0x06BF0FB0) { // REV16
                const std::uint32_t v = reg(rm);
                r[rd] = (v & 0xFF00FF00) >> 8 | (v & 0x00FF00FF) << 8;
                return Result::Ok;
            }
            if ((op & 0x0FFF0FF0) == 0x06FF0FB0) { // REVSH
                const std::uint32_t v = reg(rm);
                r[rd] = static_cast<std::uint32_t>(static_cast<std::int16_t>((v & 0xFF) << 8 | (v >> 8 & 0xFF)));
                return Result::Ok;
            }
            if ((op & 0x0F8003F0) == 0x06800070 && (op >> 20 & 7) != 1 && (op >> 20 & 7) != 5) { // the extends
                const std::uint32_t v = std::rotr(reg(rm), static_cast<int>((op >> 10 & 3) * 8));
                std::uint32_t result = extend(v, op >> 20 & 7);
                if (rn != 15) {
                    const std::uint32_t kind = op >> 20 & 7;
                    if (kind == 0 || kind == 4) { // byte pairs add halfword by halfword
                        const std::uint32_t base = reg(rn);
                        result = ((base & 0xFFFF) + (result & 0xFFFF)) & 0xFFFF | ((base >> 16) + (result >> 16)) << 16;
                    } else {
                        result += reg(rn);
                    }
                }
                r[rd] = result;
                return Result::Ok;
            }
            if ((op & 0x0FF00FF0) == 0x06800FB0) { // SEL
                const std::uint32_t a = reg(rn);
                const std::uint32_t b = reg(rm);
                std::uint32_t result = 0;
                for (int i = 0; i < 4; ++i) {
                    result |= ((c.ge >> i & 1) ? a : b) & (0xFFu << (i * 8));
                }
                r[rd] = result;
                return Result::Ok;
            }
            if ((op & 0x0FF00070) == 0x06800010) { // PKHBT, PKHTB
                const bool tb = (op >> 6 & 1) != 0;
                const std::uint32_t amount = op >> 7 & 31;
                std::uint8_t ignored = 0;
                const std::uint32_t shifted = shift_imm(reg(rm), tb ? 2 : 0, amount, 0, ignored);
                r[rd] = tb ? (reg(rn) & 0xFFFF0000) | (shifted & 0xFFFF) : (reg(rn) & 0xFFFF) | (shifted & 0xFFFF0000);
                return Result::Ok;
            }
            if ((op & 0x0FA00030) == 0x06A00010) { // SSAT, USAT
                const bool is_unsigned = (op >> 22 & 1) != 0;
                std::uint8_t ignored = 0;
                const auto v = static_cast<std::int64_t>(static_cast<std::int32_t>(shift_imm(reg(rm), (op >> 6 & 1) ? 2 : 0, op >> 7 & 31, 0, ignored)));
                const std::uint32_t bits = is_unsigned ? (op >> 16 & 31) : (op >> 16 & 31) + 1;
                const std::int64_t hi = is_unsigned ? (1ll << bits) - 1 : (1ll << (bits - 1)) - 1;
                const std::int64_t lo = is_unsigned ? 0 : -(1ll << (bits - 1));
                const std::int64_t clamped = v > hi ? hi : v < lo ? lo : v;
                if (clamped != v) c.q = 1;
                r[rd] = static_cast<std::uint32_t>(clamped);
                return Result::Ok;
            }
            if ((op & 0x0FF000D0) == 0x07500010 && rd == 15) { // SMMUL, SMMULR
                const std::int64_t product = static_cast<std::int64_t>(static_cast<std::int32_t>(reg(rm))) * static_cast<std::int32_t>(reg(rs));
                r[rn] = static_cast<std::uint32_t>((product + ((op & 0x20) ? 0x80000000ll : 0)) >> 32);
                return Result::Ok;
            }
            if ((op & 0x0F800010) == 0x06000010 && (op >> 20 & 7) != 0 && (op >> 20 & 7) != 4) { // parallel add/sub
                const std::uint32_t prefix = op >> 20 & 7; // 1 S, 2 Q, 3 SH, 5 U, 6 UQ, 7 UH
                const std::uint32_t kind = op >> 5 & 7;    // 0 ADD16, 1 ASX, 2 SAX, 3 SUB16, 4 ADD8, 7 SUB8
                const bool is_signed = prefix <= 3;
                const bool saturating = prefix == 2 || prefix == 6;
                const bool halving = prefix == 3 || prefix == 7;
                const std::uint32_t a = reg(rn);
                const std::uint32_t b = reg(rm);
                const int lanes = kind >= 4 ? 4 : 2;
                const int width = kind >= 4 ? 8 : 16;
                const std::uint32_t mask = (1u << width) - 1;
                std::uint32_t result = 0;
                std::uint8_t ge = 0;
                for (int i = 0; i < lanes; ++i) {
                    const auto lane = [&](std::uint32_t v, int index) -> std::int64_t {
                        const std::uint32_t raw = v >> (index * width) & mask;
                        if (!is_signed) return raw;
                        return width == 8 ? static_cast<std::int8_t>(raw) : static_cast<std::int16_t>(raw);
                    };
                    std::int64_t value = 0;
                    bool subtract = false;
                    int other = i;
                    if (kind == 1) { subtract = i == 0; other = 1 - i; }      // ASX: low = a.lo - b.hi, high = a.hi + b.lo
                    else if (kind == 2) { subtract = i == 1; other = 1 - i; } // SAX
                    else subtract = kind == 3 || kind == 7;
                    value = subtract ? lane(a, i) - lane(b, other) : lane(a, i) + lane(b, other);
                    if (halving) value >>= 1;
                    else if (saturating) {
                        const std::int64_t hi = is_signed ? (1ll << (width - 1)) - 1 : (1ll << width) - 1;
                        const std::int64_t lo = is_signed ? -(1ll << (width - 1)) : 0;
                        value = value > hi ? hi : value < lo ? lo : value;
                    }
                    const bool ge_bit = is_signed ? value >= 0 : (subtract ? value >= 0 : value > static_cast<std::int64_t>(mask));
                    const int ge_lanes = width == 8 ? 1 : 2;
                    if (!saturating && !halving && ge_bit) ge = static_cast<std::uint8_t>(ge | (((1 << ge_lanes) - 1) << (i * ge_lanes)));
                    result |= (static_cast<std::uint32_t>(value) & mask) << (i * width);
                }
                if (!saturating && !halving) c.ge = ge;
                r[rd] = result;
                return Result::Ok;
            }
            if ((op & 0x0FF000F0) == 0x07800010) { // USAD8, USADA8
                std::uint32_t sum = 0;
                for (int i = 0; i < 4; ++i) {
                    const int x = static_cast<int>(reg(rm) >> (i * 8) & 0xFF);
                    const int y = static_cast<int>(reg(rs) >> (i * 8) & 0xFF);
                    sum += static_cast<std::uint32_t>(x > y ? x - y : y - x);
                }
                r[rn] = sum + (rd != 15 ? reg(rd) : 0);
                return Result::Ok;
            }
            return undefined();
        }
        // LDR, STR, LDRB, STRB.
        const bool pre = (op >> 24 & 1) != 0;
        const bool up = (op >> 23 & 1) != 0;
        const bool byte = (op >> 22 & 1) != 0;
        const bool writeback = (op >> 21 & 1) != 0;
        const bool load = (op >> 20 & 1) != 0;
        std::uint32_t offset = 0;
        if (reg_offset) {
            std::uint8_t ignored = 0;
            offset = shift_imm(reg(rm), op >> 5 & 3, op >> 7 & 31, c.c, ignored);
        } else {
            offset = op & 0xFFF;
        }
        const std::uint32_t base = reg(rn);
        const std::uint32_t target = up ? base + offset : base - offset;
        const std::uint32_t address = pre ? target : base;
        if (load) {
            const std::uint32_t value = byte ? memory_.read8(address) : memory_.read32(address);
            if ((!pre || writeback) && rn != rd) r[rn] = target;
            if (rd == 15) write_pc_interworking(value);
            else r[rd] = value;
        } else {
            if (byte) {
                const auto v = static_cast<std::uint8_t>(reg(rd));
                memory_.guest_write(address, &v, 1);
            } else {
                const std::uint32_t v = rd == 15 ? pc + 8 : r[rd];
                memory_.guest_write(address, &v, 4);
            }
            if (!pre || writeback) r[rn] = target;
        }
        return Result::Ok;
    }
    case 4: { // LDM, STM
        const bool pre = (op >> 24 & 1) != 0;
        const bool up = (op >> 23 & 1) != 0;
        const bool writeback = (op >> 21 & 1) != 0;
        const bool load = (op >> 20 & 1) != 0;
        const std::uint32_t list = op & 0xFFFF;
        const auto count = static_cast<std::uint32_t>(std::popcount(list));
        const std::uint32_t base = r[rn];
        std::uint32_t address = up ? base : base - count * 4;
        if (pre == up) address += 4;
        const std::uint32_t final_base = up ? base + count * 4 : base - count * 4;
        std::uint32_t loaded_pc = 0;
        bool pc_loaded = false;
        for (std::uint32_t i = 0; i < 16; ++i) {
            if (!(list & (1u << i))) continue;
            if (load) {
                const std::uint32_t v = memory_.read32(address);
                if (i == 15) {
                    loaded_pc = v;
                    pc_loaded = true;
                } else {
                    r[i] = v;
                }
            } else {
                const std::uint32_t v = i == 15 ? pc + 8 : r[i];
                memory_.guest_write(address, &v, 4);
            }
            address += 4;
        }
        if (writeback && !(load && (list & (1u << rn)))) r[rn] = final_base;
        if (pc_loaded) write_pc_interworking(loaded_pc);
        return Result::Ok;
    }
    case 5: { // B, BL
        const auto offset = static_cast<std::int32_t>(op << 8) >> 6;
        if (op & (1u << 24)) r[14] = pc + 4;
        r[15] = pc + 8 + static_cast<std::uint32_t>(offset);
        return Result::Ok;
    }
    case 6: // coprocessor loads and stores: VFP's
        if ((op >> 8 & 0xE) == 0xA) return vfp(c, op);
        return undefined();
    default: // 7: SVC, coprocessor registers and data processing
        if (op & (1u << 24)) {
            svc = op & 0xFFFFFF;
            return Result::Svc;
        }
        if ((op >> 8 & 0xE) == 0xA) return vfp(c, op);
        if ((op >> 8 & 15) == 15 && (op & 0x10)) { // CP15
            const bool read = (op >> 20 & 1) != 0;
            const std::uint32_t crn = rn;
            const std::uint32_t opc2 = op >> 5 & 7;
            if (read && crn == 13 && opc2 == 3) { // the thread id register: TLS
                r[rd] = c.tls;
                return Result::Ok;
            }
            if (!read && crn == 7) return Result::Ok; // cache and barrier operations
        }
        return undefined();
    }
}

Interpreter::Result Interpreter::vfp(Context& c, std::uint32_t op) {
    auto& r = c.r;
    auto* s = c.vfp;
    const auto undefined = [&] {
        undefined_opcode = op;
        return Result::Undefined;
    };
    const bool dbl = (op >> 8 & 1) != 0;
    const std::uint32_t d_bit = op >> 22 & 1;
    const std::uint32_t vd = op >> 12 & 15;
    const std::uint32_t vn = op >> 16 & 15;
    const std::uint32_t vm = op & 15;
    const std::uint32_t n_bit = op >> 7 & 1;
    const std::uint32_t m_bit = op >> 5 & 1;
    const std::uint32_t sd = vd << 1 | d_bit;
    const std::uint32_t sn = vn << 1 | n_bit;
    const std::uint32_t sm = vm << 1 | m_bit;
    const std::uint32_t pc = r[15] - 4;
    const auto base_reg = [&](std::uint32_t n) { return n == 15 ? pc + 8 : r[n]; };

    if ((op >> 25 & 7) == 6) { // VLDR, VSTR, VLDM, VSTM
        const bool pre = (op >> 24 & 1) != 0;
        const bool up = (op >> 23 & 1) != 0;
        const bool writeback = (op >> 21 & 1) != 0;
        const bool load = (op >> 20 & 1) != 0;
        const std::uint32_t words = op & 0xFF;
        const std::uint32_t rn = op >> 16 & 15;
        if ((op & 0x0E000000) == 0x0C000000 && (op >> 21 & 0xF) == 0x2 && !pre && !up) {
            // VMOV between two core registers and a double or two singles
            const std::uint32_t rt = op >> 12 & 15;
            const std::uint32_t rt2 = op >> 16 & 15;
            const std::uint32_t index = dbl ? (m_bit << 4 | vm) * 2 : sm;
            if (load) {
                r[rt] = s[index];
                r[rt2] = s[index + 1];
            } else {
                s[index] = r[rt];
                s[index + 1] = r[rt2];
            }
            return Result::Ok;
        }
        if (pre && !writeback) { // VLDR, VSTR
            const std::uint32_t address = (up ? base_reg(rn) + words * 4 : base_reg(rn) - words * 4);
            const std::uint32_t first = dbl ? (d_bit << 4 | vd) * 2 : sd;
            const std::uint32_t count = dbl ? 2 : 1;
            for (std::uint32_t i = 0; i < count; ++i) {
                if (load) s[first + i] = memory_.read32(address + i * 4);
                else memory_.guest_write(address + i * 4, &s[first + i], 4);
            }
            return Result::Ok;
        }
        // VLDM, VSTM: increment after, or decrement before with writeback.
        std::uint32_t address = up ? base_reg(rn) : base_reg(rn) - words * 4;
        const std::uint32_t first = dbl ? (d_bit << 4 | vd) * 2 : sd;
        const std::uint32_t count = dbl ? (words & ~1u) : words;
        for (std::uint32_t i = 0; i < count && first + i < 32; ++i) {
            if (load) s[first + i] = memory_.read32(address);
            else memory_.guest_write(address, &s[first + i], 4);
            address += 4;
        }
        if (writeback) r[rn] = up ? base_reg(rn) + words * 4 : base_reg(rn) - words * 4;
        return Result::Ok;
    }

    if (op & 0x10) { // transfers between VFP and core registers
        const std::uint32_t rt = op >> 12 & 15;
        const bool to_core = (op >> 20 & 1) != 0;
        if ((op & 0x0FEF0FFF) == 0x0EE10A10) { // VMRS, VMSR with FPSCR
            if (to_core) {
                if (rt == 15) {
                    c.n = *c.fpscr >> 31 & 1;
                    c.z = *c.fpscr >> 30 & 1;
                    c.c = *c.fpscr >> 29 & 1;
                    c.v = *c.fpscr >> 28 & 1;
                } else {
                    r[rt] = *c.fpscr;
                }
            } else {
                *c.fpscr = r[rt];
            }
            return Result::Ok;
        }
        if ((op & 0x0FE00F7F) == 0x0EF00A10 || (op & 0x0FE00F7F) == 0x0EE00A10) { // other system registers: FPSID, FPEXC
            if (to_core) r[rt] = vn == 0 ? 0x410120B4 : 0x40000000;
            return Result::Ok;
        }
        if (!dbl && (op >> 21 & 7) == 0) { // VMOV between a core register and a single
            if (to_core) r[rt] = s[sn];
            else s[sn] = r[rt];
            return Result::Ok;
        }
        if (dbl && (op >> 22 & 1) == 0 && (op & 0x60) == 0) { // VMOV between a core register and half a double
            const std::uint32_t index = (n_bit << 4 | vn) * 2 + (op >> 21 & 1);
            if (to_core) r[rt] = s[index];
            else s[index] = r[rt];
            return Result::Ok;
        }
        return undefined();
    }

    // Data processing. Doubles index D0-D15; singles S0-S31.
    const std::uint32_t dd = d_bit << 4 | vd;
    const std::uint32_t dn = n_bit << 4 | vn;
    const std::uint32_t dm = m_bit << 4 | vm;
    const auto get = [&](std::uint32_t single, std::uint32_t dbl_index) {
        return dbl ? get_double(c, dbl_index) : static_cast<double>(as_float(s[single]));
    };
    const auto put = [&](double value) {
        if (dbl) set_double(c, dd, value);
        else s[sd] = float_bits(static_cast<float>(value));
    };
    // Single-precision arithmetic in single precision, as the hardware rounds it.
    const auto fput = [&](float value) { s[sd] = float_bits(value); };
    const std::uint32_t opc1 = (op >> 20 & 0xB);
    const bool op6 = (op >> 6 & 1) != 0;
    if (opc1 != 0xB) {
        if (!dbl) {
            const float a = as_float(s[sn]);
            const float b = as_float(s[sm]);
            const float d = as_float(s[sd]);
            switch (opc1) {
            case 0x0: fput(op6 ? d - a * b : d + a * b); return Result::Ok;
            case 0x1: fput(op6 ? -d - a * b : -d + a * b); return Result::Ok;
            case 0x2: fput(op6 ? -(a * b) : a * b); return Result::Ok;
            case 0x3: fput(op6 ? a - b : a + b); return Result::Ok;
            case 0x8: fput(a / b); return Result::Ok;
            default: return undefined();
            }
        }
        const double a = get_double(c, dn);
        const double b = get_double(c, dm);
        const double d = get_double(c, dd);
        switch (opc1) {
        case 0x0: put(op6 ? d - a * b : d + a * b); return Result::Ok;
        case 0x1: put(op6 ? -d - a * b : -d + a * b); return Result::Ok;
        case 0x2: put(op6 ? -(a * b) : a * b); return Result::Ok;
        case 0x3: put(op6 ? a - b : a + b); return Result::Ok;
        case 0x8: put(a / b); return Result::Ok;
        default: return undefined();
        }
    }
    const std::uint32_t opc2 = vn;
    switch (opc2) {
    case 0x0: // VMOV, VABS
        if (!dbl) s[sd] = n_bit ? (s[sm] & 0x7FFFFFFF) : s[sm];
        else {
            c.vfp[dd * 2] = c.vfp[dm * 2];
            c.vfp[dd * 2 + 1] = n_bit ? (c.vfp[dm * 2 + 1] & 0x7FFFFFFF) : c.vfp[dm * 2 + 1];
        }
        return Result::Ok;
    case 0x1: // VNEG, VSQRT
        if (!n_bit) {
            if (!dbl) s[sd] = s[sm] ^ 0x80000000;
            else {
                c.vfp[dd * 2] = c.vfp[dm * 2];
                c.vfp[dd * 2 + 1] = c.vfp[dm * 2 + 1] ^ 0x80000000;
            }
        } else if (!dbl) {
            fput(std::sqrt(as_float(s[sm])));
        } else {
            put(std::sqrt(get_double(c, dm)));
        }
        return Result::Ok;
    case 0x4: // VCMP, VCMPE
    case 0x5: { // with zero
        std::uint32_t flags = 0;
        if (dbl) flags = compare_flags(get_double(c, dd), opc2 == 5 ? 0.0 : get_double(c, dm));
        else flags = compare_flags(as_float(s[sd]), opc2 == 5 ? 0.0f : as_float(s[sm]));
        *c.fpscr = (*c.fpscr & 0x0FFFFFFF) | flags << 28;
        return Result::Ok;
    }
    case 0x7: // VCVT between double and single
        if (dbl) s[sd] = float_bits(static_cast<float>(get_double(c, dm)));
        else set_double(c, dd, static_cast<double>(as_float(s[sm])));
        return Result::Ok;
    case 0x8: { // VCVT from an integer in a single register
        const double value = n_bit ? static_cast<double>(static_cast<std::int32_t>(s[sm])) : static_cast<double>(s[sm]);
        if (dbl) set_double(c, dd, value);
        else fput(static_cast<float>(value));
        return Result::Ok;
    }
    case 0xC:   // VCVT to an unsigned integer
    case 0xD: { // to a signed one
        const double value = round_mode(get(sm, dm), *c.fpscr, n_bit != 0);
        s[sd] = opc2 == 0xC ? to_unsigned(value) : static_cast<std::uint32_t>(to_signed(value));
        return Result::Ok;
    }
    default:
        return undefined();
    }
}

Interpreter::Result Interpreter::thumb(Context& c, std::uint16_t op, std::uint32_t pc) {
    auto& r = c.r;
    const auto undefined = [&] {
        undefined_opcode = op;
        return Result::Undefined;
    };
    const auto low = [&](std::uint32_t shift) { return static_cast<std::uint32_t>(op >> shift & 7); };
    r[15] = pc + 2;
    const auto reg = [&](std::uint32_t n) { return n == 15 ? pc + 4 : r[n]; };
    const auto write_pc_interworking = [&](std::uint32_t value) {
        c.thumb = static_cast<std::uint8_t>(value & 1);
        r[15] = value & (c.thumb ? ~1u : ~3u);
    };

    switch (op >> 11) {
    case 0x00:
    case 0x01:
    case 0x02: { // LSL, LSR, ASR by an immediate
        std::uint8_t carry = c.c;
        const std::uint32_t result = shift_imm(r[low(3)], op >> 11, op >> 6 & 31, c.c, carry);
        r[low(0)] = result;
        set_nz(c, result);
        c.c = carry;
        return Result::Ok;
    }
    case 0x03: { // ADD, SUB: registers or a 3-bit immediate
        const std::uint32_t b = (op & 0x400) ? (op >> 6 & 7) : r[op >> 6 & 7];
        r[low(0)] = (op & 0x200) ? add_carry(c, r[low(3)], ~b, 1, true) : add_carry(c, r[low(3)], b, 0, true);
        return Result::Ok;
    }
    case 0x04: r[low(8)] = op & 0xFF; set_nz(c, op & 0xFF); return Result::Ok;          // MOV
    case 0x05: add_carry(c, r[low(8)], ~static_cast<std::uint32_t>(op & 0xFF), 1, true); return Result::Ok; // CMP
    case 0x06: r[low(8)] = add_carry(c, r[low(8)], op & 0xFF, 0, true); return Result::Ok; // ADD
    case 0x07: r[low(8)] = add_carry(c, r[low(8)], ~static_cast<std::uint32_t>(op & 0xFF), 1, true); return Result::Ok; // SUB
    case 0x08:
        if ((op & 0x400) == 0) { // data processing
            const std::uint32_t d = low(0);
            const std::uint32_t m = r[low(3)];
            std::uint8_t carry = c.c;
            std::uint32_t result = 0;
            switch (op >> 6 & 15) {
            case 0x0: result = r[d] &= m; break;
            case 0x1: result = r[d] ^= m; break;
            case 0x2: result = r[d] = shift_reg(r[d], 0, m, c.c, carry); c.c = carry; break;
            case 0x3: result = r[d] = shift_reg(r[d], 1, m, c.c, carry); c.c = carry; break;
            case 0x4: result = r[d] = shift_reg(r[d], 2, m, c.c, carry); c.c = carry; break;
            case 0x5: r[d] = add_carry(c, r[d], m, c.c, true); return Result::Ok;
            case 0x6: r[d] = add_carry(c, r[d], ~m, c.c, true); return Result::Ok;
            case 0x7: result = r[d] = shift_reg(r[d], 3, m, c.c, carry); c.c = carry; break;
            case 0x8: result = r[d] & m; break; // TST
            case 0x9: r[d] = add_carry(c, 0, ~m, 1, true); return Result::Ok; // NEG
            case 0xA: add_carry(c, r[d], ~m, 1, true); return Result::Ok;       // CMP
            case 0xB: add_carry(c, r[d], m, 0, true); return Result::Ok;        // CMN
            case 0xC: result = r[d] |= m; break;
            case 0xD: result = r[d] *= m; break;
            case 0xE: result = r[d] &= ~m; break;
            default: result = r[d] = ~m; break;
            }
            set_nz(c, result);
            return Result::Ok;
        } else { // high registers: ADD, CMP, MOV, BX, BLX
            const std::uint32_t d = (op & 7) | (op >> 4 & 8);
            const std::uint32_t m = op >> 3 & 15;
            switch (op >> 8 & 3) {
            case 0:
                if (d == 15) r[15] = (reg(15) + reg(m)) & ~1u;
                else r[d] = reg(d) + reg(m);
                return Result::Ok;
            case 1: add_carry(c, reg(d), ~reg(m), 1, true); return Result::Ok;
            case 2:
                if (d == 15) r[15] = reg(m) & ~1u;
                else r[d] = reg(m);
                return Result::Ok;
            default: {
                const std::uint32_t target = reg(m);
                if (op & 0x80) r[14] = (pc + 2) | 1;
                write_pc_interworking(target);
                return Result::Ok;
            }
            }
        }
    case 0x09: // LDR from the literal pool
        r[low(8)] = memory_.read32(((pc + 4) & ~3u) + (op & 0xFF) * 4);
        return Result::Ok;
    case 0x0A:
    case 0x0B: { // loads and stores with a register offset
        const std::uint32_t address = r[low(3)] + r[op >> 6 & 7];
        const std::uint32_t t = low(0);
        switch (op >> 9 & 7) {
        case 0: memory_.guest_write(address, &r[t], 4); break;
        case 1: { const auto v = static_cast<std::uint16_t>(r[t]); memory_.guest_write(address, &v, 2); break; }
        case 2: { const auto v = static_cast<std::uint8_t>(r[t]); memory_.guest_write(address, &v, 1); break; }
        case 3: r[t] = static_cast<std::uint32_t>(static_cast<std::int8_t>(memory_.read8(address))); break;
        case 4: r[t] = memory_.read32(address); break;
        case 5: r[t] = memory_.read16(address); break;
        case 6: r[t] = memory_.read8(address); break;
        default: r[t] = static_cast<std::uint32_t>(static_cast<std::int16_t>(memory_.read16(address))); break;
        }
        return Result::Ok;
    }
    case 0x0C: memory_.guest_write(r[low(3)] + (op >> 6 & 31) * 4, &r[low(0)], 4); return Result::Ok;
    case 0x0D: r[low(0)] = memory_.read32(r[low(3)] + (op >> 6 & 31) * 4); return Result::Ok;
    case 0x0E: { const auto v = static_cast<std::uint8_t>(r[low(0)]); memory_.guest_write(r[low(3)] + (op >> 6 & 31), &v, 1); return Result::Ok; }
    case 0x0F: r[low(0)] = memory_.read8(r[low(3)] + (op >> 6 & 31)); return Result::Ok;
    case 0x10: { const auto v = static_cast<std::uint16_t>(r[low(0)]); memory_.guest_write(r[low(3)] + (op >> 6 & 31) * 2, &v, 2); return Result::Ok; }
    case 0x11: r[low(0)] = memory_.read16(r[low(3)] + (op >> 6 & 31) * 2); return Result::Ok;
    case 0x12: memory_.guest_write(r[13] + (op & 0xFF) * 4, &r[low(8)], 4); return Result::Ok;
    case 0x13: r[low(8)] = memory_.read32(r[13] + (op & 0xFF) * 4); return Result::Ok;
    case 0x14: r[low(8)] = ((pc + 4) & ~3u) + (op & 0xFF) * 4; return Result::Ok; // ADR
    case 0x15: r[low(8)] = r[13] + (op & 0xFF) * 4; return Result::Ok;
    case 0x16:
    case 0x17: { // miscellaneous
        if ((op & 0xFF00) == 0xB000) { // ADD, SUB SP
            r[13] = (op & 0x80) ? r[13] - (op & 0x7F) * 4 : r[13] + (op & 0x7F) * 4;
            return Result::Ok;
        }
        if ((op & 0xFF00) == 0xB200) { // SXTH, SXTB, UXTH, UXTB
            static constexpr std::uint32_t kinds[4] = {3, 2, 7, 6};
            r[low(0)] = extend(r[low(3)], kinds[op >> 6 & 3]);
            return Result::Ok;
        }
        if ((op & 0xFE00) == 0xB400) { // PUSH
            const std::uint32_t list = (op & 0xFF) | ((op & 0x100) ? 0x4000 : 0);
            std::uint32_t address = r[13] - static_cast<std::uint32_t>(std::popcount(list)) * 4;
            r[13] = address;
            for (std::uint32_t i = 0; i < 16; ++i) {
                if (list & (1u << i)) {
                    memory_.guest_write(address, &r[i], 4);
                    address += 4;
                }
            }
            return Result::Ok;
        }
        if ((op & 0xFE00) == 0xBC00) { // POP
            std::uint32_t address = r[13];
            for (std::uint32_t i = 0; i < 8; ++i) {
                if (op & (1u << i)) {
                    r[i] = memory_.read32(address);
                    address += 4;
                }
            }
            if (op & 0x100) {
                const std::uint32_t target = memory_.read32(address);
                address += 4;
                r[13] = address;
                write_pc_interworking(target);
                return Result::Ok;
            }
            r[13] = address;
            return Result::Ok;
        }
        if ((op & 0xFF00) == 0xBA00) { // REV, REV16, REVSH
            const std::uint32_t v = r[low(3)];
            switch (op >> 6 & 3) {
            case 0: r[low(0)] = swap_bytes(v); return Result::Ok;
            case 1: r[low(0)] = (v & 0xFF00FF00) >> 8 | (v & 0x00FF00FF) << 8; return Result::Ok;
            case 3: r[low(0)] = static_cast<std::uint32_t>(static_cast<std::int16_t>((v & 0xFF) << 8 | (v >> 8 & 0xFF))); return Result::Ok;
            default: return undefined();
            }
        }
        if ((op & 0xFF00) == 0xBF00 || (op & 0xFFE8) == 0xB660) return Result::Ok; // hints, CPS
        return undefined();
    }
    case 0x18: { // STMIA
        std::uint32_t address = r[low(8)];
        for (std::uint32_t i = 0; i < 8; ++i) {
            if (op & (1u << i)) {
                memory_.guest_write(address, &r[i], 4);
                address += 4;
            }
        }
        r[low(8)] = address;
        return Result::Ok;
    }
    case 0x19: { // LDMIA
        const std::uint32_t n = low(8);
        std::uint32_t address = r[n];
        for (std::uint32_t i = 0; i < 8; ++i) {
            if (op & (1u << i)) {
                r[i] = memory_.read32(address);
                address += 4;
            }
        }
        if (!(op & (1u << n))) r[n] = address;
        return Result::Ok;
    }
    case 0x1A:
    case 0x1B: { // B with a condition, SVC
        const std::uint32_t cond = op >> 8 & 15;
        if (cond == 15) {
            svc = op & 0xFF;
            return Result::Svc;
        }
        if (cond == 14) return undefined();
        if (condition(c, cond)) r[15] = pc + 4 + static_cast<std::uint32_t>(static_cast<std::int8_t>(op & 0xFF) * 2);
        return Result::Ok;
    }
    case 0x1C: // B
        r[15] = pc + 4 + static_cast<std::uint32_t>((static_cast<std::int32_t>(op << 21) >> 20));
        return Result::Ok;
    case 0x1E: { // BL, BLX: a prefix and its suffix, run together
        const std::uint16_t suffix = memory_.read16(pc + 2);
        const std::uint32_t high = static_cast<std::uint32_t>(static_cast<std::int32_t>(op << 21) >> 9);
        const std::uint32_t target = pc + 4 + high + (static_cast<std::uint32_t>(suffix & 0x7FF) << 1);
        if ((suffix >> 11) == 0x1F) { // BL
            r[14] = (pc + 4) | 1;
            r[15] = target;
            return Result::Ok;
        }
        if ((suffix >> 11) == 0x1D) { // BLX to ARM
            r[14] = (pc + 4) | 1;
            r[15] = target & ~3u;
            c.thumb = 0;
            return Result::Ok;
        }
        return undefined();
    }
    default:
        return undefined();
    }
}

} // namespace mhf::ctr
