#include "code_library.hpp"
#include "guest_memory.hpp"
#include "interpreter.hpp"
#include "interpreter_ops.hpp"

#include <array>
#include <cstring>
#include <utility>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kReady = 1u << 15; // 128 KiB of code

// How the second operand of a data processing instruction comes.
enum Operand : std::uint32_t { kImmediate, kRegister, kLsl, kLsr, kAsr, kOperands };
// How a load or a store finds its address.
enum Mode : std::uint32_t { kOffset, kPreIndexed, kPostIndexed };

} // namespace

// The commonest forms of the commonest instructions. What they leave out (r15 as an operand, mostly) runs in arm().
struct Handlers {
    using Context = recomp::Context;
    using Result = Interpreter::Result;
    using Ready = Interpreter::Ready;

    static Result any(Interpreter& self, Context& c, const Ready& o) { return self.arm(c, o.opcode, o.address); }
    static Result vfp(Interpreter& self, Context& c, const Ready& o) { return self.vfp(c, o.opcode); }

    template <std::uint32_t Opcode, bool Flags, std::uint32_t Kind>
    static Result data(Interpreter&, Context& c, const Ready& o) {
        constexpr bool logical = Opcode <= 1 || Opcode == 8 || Opcode == 9 || Opcode >= 0xC;
        constexpr bool compares = Opcode >= 8 && Opcode <= 0xB;
        std::uint32_t b = 0;
        std::uint8_t carry = 0;
        if constexpr (Kind == kImmediate) {
            b = o.value;
            carry = o.m > 1 ? c.c : o.m; // a rotated immediate gives its top bit
        } else if constexpr (Kind == kRegister) {
            b = c.r[o.m];
            carry = c.c;
        } else if constexpr (Kind == kLsl) { // by 1 to 31
            const std::uint32_t v = c.r[o.m];
            b = v << o.value;
            carry = static_cast<std::uint8_t>(v >> (32 - o.value) & 1);
        } else if constexpr (Kind == kLsr) { // by 1 to 31, as the next
            const std::uint32_t v = c.r[o.m];
            b = v >> o.value;
            carry = static_cast<std::uint8_t>(v >> (o.value - 1) & 1);
        } else {
            const std::uint32_t v = c.r[o.m];
            b = static_cast<std::uint32_t>(static_cast<std::int32_t>(v) >> o.value);
            carry = static_cast<std::uint8_t>(v >> (o.value - 1) & 1);
        }
        const std::uint32_t a = c.r[o.n];
        std::uint32_t result = 0;
        if constexpr (Opcode == 0x0 || Opcode == 0x8) result = a & b;
        else if constexpr (Opcode == 0x1 || Opcode == 0x9) result = a ^ b;
        else if constexpr (Opcode == 0x2 || Opcode == 0xA) result = ops::add_carry(c, a, ~b, 1, Flags);
        else if constexpr (Opcode == 0x3) result = ops::add_carry(c, b, ~a, 1, Flags);
        else if constexpr (Opcode == 0x4 || Opcode == 0xB) result = ops::add_carry(c, a, b, 0, Flags);
        else if constexpr (Opcode == 0x5) result = ops::add_carry(c, a, b, c.c, Flags);
        else if constexpr (Opcode == 0x6) result = ops::add_carry(c, a, ~b, c.c, Flags);
        else if constexpr (Opcode == 0x7) result = ops::add_carry(c, b, ~a, c.c, Flags);
        else if constexpr (Opcode == 0xC) result = a | b;
        else if constexpr (Opcode == 0xD) result = b;
        else if constexpr (Opcode == 0xE) result = a & ~b;
        else result = ~b;
        if constexpr (Flags && logical) {
            ops::set_nz(c, result);
            c.c = carry;
        }
        if constexpr (!compares) c.r[o.d] = result;
        return Result::Ok;
    }

    template <std::uint32_t... I>
    static constexpr std::array<Ready::Run, sizeof...(I)> data_table(std::integer_sequence<std::uint32_t, I...>) {
        return {&data<I / 2 / kOperands, (I & 1) != 0, I / 2 % kOperands>...};
    }

    template <typename T, bool Load, bool Signed, std::uint32_t How>
    static Result transfer(Interpreter& self, Context& c, const Ready& o) {
        const std::uint32_t base = c.r[o.n];
        const std::uint32_t target = base + o.value;
        const std::uint32_t address = How == kPostIndexed ? base : target;
        if constexpr (Load) {
            std::uint32_t v = 0;
            if constexpr (sizeof(T) == 4) v = self.memory_.read32(address);
            else if constexpr (sizeof(T) == 2) v = self.memory_.read16(address);
            else v = self.memory_.read8(address);
            if constexpr (Signed) v = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::make_signed_t<T>>(v)));
            if constexpr (How != kOffset) c.r[o.n] = target;
            c.r[o.d] = v;
        } else {
            const auto v = static_cast<T>(c.r[o.d]);
            self.memory_.guest_write(address, &v, sizeof v);
            if constexpr (How != kOffset) c.r[o.n] = target;
        }
        return Result::Ok;
    }
    template <typename T, bool Load, bool Signed = false>
    static Ready::Run transfer_of(std::uint32_t how) {
        return how == kOffset ? &transfer<T, Load, Signed, kOffset>
                              : how == kPreIndexed ? &transfer<T, Load, Signed, kPreIndexed> : &transfer<T, Load, Signed, kPostIndexed>;
    }
    // [n, m, lsl #value]
    template <typename T, bool Load>
    static Result indexed(Interpreter& self, Context& c, const Ready& o) {
        const std::uint32_t address = c.r[o.n] + (c.r[o.m] << o.value);
        if constexpr (Load) {
            if constexpr (sizeof(T) == 4) c.r[o.d] = self.memory_.read32(address);
            else c.r[o.d] = self.memory_.read8(address);
        } else {
            const auto v = static_cast<T>(c.r[o.d]);
            self.memory_.guest_write(address, &v, sizeof v);
        }
        return Result::Ok;
    }
    static Result literal(Interpreter& self, Context& c, const Ready& o) {
        c.r[o.d] = self.memory_.read32(o.value);
        return Result::Ok;
    }

    static Result branch(Interpreter&, Context& c, const Ready& o) {
        c.r[15] = o.value;
        return Result::Ok;
    }
    static Result branch_link(Interpreter&, Context& c, const Ready& o) {
        c.r[14] = o.address + 4;
        c.r[15] = o.value;
        return Result::Ok;
    }
    template <bool Link>
    static Result branch_register(Interpreter&, Context& c, const Ready& o) {
        const std::uint32_t target = c.r[o.m];
        if constexpr (Link) c.r[14] = o.address + 4;
        c.thumb = static_cast<std::uint8_t>(target & 1);
        c.r[15] = target & (c.thumb ? ~1u : ~3u);
        return Result::Ok;
    }
};

void Interpreter::prepare(Ready& o, std::uint32_t address, std::uint32_t op) {
    static constexpr auto kData = Handlers::data_table(std::make_integer_sequence<std::uint32_t, 16 * kOperands * 2>{});
    o = {address, op, &Handlers::any, static_cast<std::uint8_t>(op >> 28), static_cast<std::uint8_t>(op >> 12 & 15),
         static_cast<std::uint8_t>(op >> 16 & 15), static_cast<std::uint8_t>(op & 15), 0};
    if (o.condition == 15) { // no condition: other instructions
        o.condition = 14;
        return;
    }
    const bool pre = (op >> 24 & 1) != 0;
    const bool up = (op >> 23 & 1) != 0;
    const bool writeback = (op >> 21 & 1) != 0;
    const bool load = (op >> 20 & 1) != 0;
    const std::uint32_t how = !pre ? kPostIndexed : writeback ? kPreIndexed : kOffset;
    // r15 is another value here, and a load into the register its address is in keeps only what it loaded.
    const bool plain = o.d != 15 && o.n != 15 && (how == kOffset || o.d != o.n) && (pre || !writeback);

    switch (op >> 25 & 7) {
    case 0:
        if ((op & 0x0FFFFFF0) == 0x012FFF10 && o.m != 15) {
            o.run = &Handlers::branch_register<false>;
            return;
        }
        if ((op & 0x0FFFFFF0) == 0x012FFF30 && o.m != 15) {
            o.run = &Handlers::branch_register<true>;
            return;
        }
        if ((op & 0x90) == 0x90) { // multiplies and swaps, which stay in arm(), and the halfword and signed byte transfers
            const std::uint32_t kind = op >> 5 & 3;
            if (kind == 0 || !(op >> 22 & 1) || !plain || (!load && kind != 1)) return;
            const std::uint32_t offset = (op >> 4 & 0xF0) | (op & 0xF);
            o.value = up ? offset : 0u - offset;
            o.run = !load ? Handlers::transfer_of<std::uint16_t, false>(how)
                    : kind == 1 ? Handlers::transfer_of<std::uint16_t, true>(how)
                    : kind == 2 ? Handlers::transfer_of<std::uint8_t, true, true>(how)
                                : Handlers::transfer_of<std::uint16_t, true, true>(how);
            return;
        }
        [[fallthrough]];
    case 1: {
        const std::uint32_t opcode = op >> 21 & 15;
        const bool flags = load; // the same bit
        const bool compares = opcode >= 8 && opcode <= 0xB;
        const bool moves = opcode == 0xD || opcode == 0xF;
        if ((compares && !flags) || (!compares && o.d == 15) || (!moves && o.n == 15)) return;
        std::uint32_t kind = kImmediate;
        if (op >> 25 & 1) {
            const std::uint32_t rotate = (op >> 8 & 15) * 2;
            o.value = std::rotr(op & 0xFF, static_cast<int>(rotate));
            o.m = rotate == 0 ? 2 : static_cast<std::uint8_t>(o.value >> 31);
        } else {
            if ((op & 0x10) || o.m == 15) return;
            o.value = op >> 7 & 31;
            const std::uint32_t type = op >> 5 & 3;
            if (o.value == 0 && type != 0) return; // by 32, and RRX
            if (type == 3) return;
            kind = o.value == 0 ? kRegister : kLsl + type;
        }
        o.run = kData[(opcode * kOperands + kind) * 2 + (flags ? 1 : 0)];
        return;
    }
    case 2: {
        const std::uint32_t offset = op & 0xFFF;
        const bool byte = (op >> 22 & 1) != 0;
        if (load && !byte && o.n == 15 && o.d != 15 && how == kOffset) {
            o.value = address + 8 + (up ? offset : 0u - offset);
            o.run = &Handlers::literal;
            return;
        }
        if (!plain) return;
        o.value = up ? offset : 0u - offset;
        o.run = byte ? (load ? Handlers::transfer_of<std::uint8_t, true>(how) : Handlers::transfer_of<std::uint8_t, false>(how))
                     : (load ? Handlers::transfer_of<std::uint32_t, true>(how) : Handlers::transfer_of<std::uint32_t, false>(how));
        return;
    }
    case 3: {
        if ((op & 0x10) || !plain || how != kOffset || !up || (op >> 5 & 3) != 0 || o.m == 15) return;
        const bool byte = (op >> 22 & 1) != 0;
        o.value = op >> 7 & 31;
        o.run = byte ? (load ? &Handlers::indexed<std::uint8_t, true> : &Handlers::indexed<std::uint8_t, false>)
                     : (load ? &Handlers::indexed<std::uint32_t, true> : &Handlers::indexed<std::uint32_t, false>);
        return;
    }
    case 5:
        o.value = address + 8 + static_cast<std::uint32_t>(static_cast<std::int32_t>(op << 8) >> 6);
        o.run = pre ? &Handlers::branch_link : &Handlers::branch;
        return;
    case 6:
        if ((op >> 8 & 0xE) == 0xA) o.run = &Handlers::vfp;
        return;
    case 7:
        if (!pre && (op >> 8 & 0xE) == 0xA) o.run = &Handlers::vfp;
        return;
    default: return;
    }
}

Interpreter::Result Interpreter::run(recomp::Context& c, const CodeLibrary& code, std::uint32_t most, std::uint32_t& ran) {
    if (ready_.empty()) ready_.resize(kReady);
    Ready* const ready = ready_.data();
    std::uint8_t* const* const pages = memory_.read_pages();
    std::uint32_t pc = c.r[15];
    std::uint32_t n = 0;
    Result result = Result::Ok;
    try {
        while (n < most) {
            pc = c.r[15];
            if (c.thumb) {
                result = thumb(c, memory_.read16(pc), pc);
            } else {
                const std::uint8_t* const page = pages[pc / GuestMemory::kPageSize];
                std::uint32_t op = 0;
                if (page != nullptr) std::memcpy(&op, page + pc % GuestMemory::kPageSize, 4);
                else op = memory_.read32(pc); // faults
                Ready& o = ready[pc / 4 % kReady];
                if (o.address != pc || o.opcode != op) prepare(o, pc, op);
                c.r[15] = pc + 4;
                if (o.condition == 14 || ops::condition(c, o.condition)) result = o.run(*this, c, o);
            }
            ++n;
            if (result != Result::Ok) break;
            if (code.may_start(c.r[15]) && code.lookup(c.r[15] | c.thumb) != nullptr) break;
        }
    } catch (const GuestFault&) {
        c.r[15] = pc;
        ran = n;
        throw;
    }
    if (result == Result::Undefined) c.r[15] = pc;
    ran = n;
    return result;
}

} // namespace mhf::ctr
