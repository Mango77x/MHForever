#include "interpreter.hpp"

#include "changed_code.hpp"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ps2_runtime_macros.h"

namespace mhf::ps2 {

namespace {

// The fields of an instruction.
struct Fields {
    std::uint32_t i;
    [[nodiscard]] unsigned op() const { return i >> 26; }
    [[nodiscard]] unsigned rs() const { return (i >> 21) & 31u; }
    [[nodiscard]] unsigned rt() const { return (i >> 16) & 31u; }
    [[nodiscard]] unsigned rd() const { return (i >> 11) & 31u; }
    [[nodiscard]] unsigned sa() const { return (i >> 6) & 31u; }
    [[nodiscard]] unsigned funct() const { return i & 63u; }
    [[nodiscard]] std::uint32_t imm() const { return i & 0xFFFFu; }
    [[nodiscard]] std::int32_t simm() const { return static_cast<std::int16_t>(i & 0xFFFFu); }
};

void trap_if(bool yes, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    if (yes) runtime->handleTrap(rdram, ctx);
}

void divide(std::int32_t a, std::int32_t b, std::uint64_t &lo, std::uint64_t &hi) {
    if (b == 0) {
        lo = a < 0 ? 1ull : ~0ull;
        hi = static_cast<std::uint64_t>(static_cast<std::int64_t>(a));
    } else if (b == -1 && a == INT32_MIN) {
        lo = static_cast<std::uint64_t>(static_cast<std::int64_t>(INT32_MIN));
        hi = 0;
    } else {
        lo = static_cast<std::uint64_t>(static_cast<std::int64_t>(a / b));
        hi = static_cast<std::uint64_t>(static_cast<std::int64_t>(a % b));
    }
}

void divide_unsigned(std::uint32_t a, std::uint32_t b, std::uint64_t &lo, std::uint64_t &hi) {
    if (b == 0) {
        lo = ~0ull;
        hi = Ps2SignExt32ToU64(a);
    } else {
        lo = Ps2SignExt32ToU64(a / b);
        hi = Ps2SignExt32ToU64(a % b);
    }
}

void put_product(std::uint64_t product, std::uint64_t &lo, std::uint64_t &hi, unsigned rd, R5900Context *ctx) {
    lo = Ps2SignExt32ToU64(static_cast<std::uint32_t>(product));
    hi = Ps2SignExt32ToU64(static_cast<std::uint32_t>(product >> 32));
    SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(product));
}

std::uint64_t product_signed(std::int32_t a, std::int32_t b) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(a) * static_cast<std::int64_t>(b));
}

std::uint64_t product_unsigned(std::uint32_t a, std::uint32_t b) { return static_cast<std::uint64_t>(a) * b; }

bool special(Fields f, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    const unsigned rs = f.rs(), rt = f.rt(), rd = f.rd(), sa = f.sa();
    switch (f.funct()) {
    case 0x00: SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(GPR_U32(ctx, rt) << sa)); return true;
    case 0x02: SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(GPR_U32(ctx, rt) >> sa)); return true;
    case 0x03: SET_GPR_S32(ctx, rd, GPR_S32(ctx, rt) >> sa); return true;
    case 0x04: SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(GPR_U32(ctx, rt) << (GPR_U32(ctx, rs) & 31u))); return true;
    case 0x06: SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(GPR_U32(ctx, rt) >> (GPR_U32(ctx, rs) & 31u))); return true;
    case 0x07: SET_GPR_S32(ctx, rd, GPR_S32(ctx, rt) >> (GPR_U32(ctx, rs) & 31u)); return true;
    case 0x0A:
        if (GPR_U64(ctx, rt) == 0) SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs));
        return true;
    case 0x0B:
        if (GPR_U64(ctx, rt) != 0) SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs));
        return true;
    case 0x0D: runtime->handleBreak(rdram, ctx); return true;
    case 0x0F: return true; // SYNC
    case 0x10: SET_GPR_U64(ctx, rd, ctx->hi); return true;
    case 0x11: ctx->hi = GPR_U64(ctx, rs); return true;
    case 0x12: SET_GPR_U64(ctx, rd, ctx->lo); return true;
    case 0x13: ctx->lo = GPR_U64(ctx, rs); return true;
    case 0x14: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << (GPR_U32(ctx, rs) & 63u)); return true;
    case 0x16: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> (GPR_U32(ctx, rs) & 63u)); return true;
    case 0x17: SET_GPR_S64(ctx, rd, GPR_S64(ctx, rt) >> (GPR_U32(ctx, rs) & 63u)); return true;
    case 0x18: put_product(product_signed(GPR_S32(ctx, rs), GPR_S32(ctx, rt)), ctx->lo, ctx->hi, rd, ctx); return true;
    case 0x19: put_product(product_unsigned(GPR_U32(ctx, rs), GPR_U32(ctx, rt)), ctx->lo, ctx->hi, rd, ctx); return true;
    case 0x1A: divide(GPR_S32(ctx, rs), GPR_S32(ctx, rt), ctx->lo, ctx->hi); return true;
    case 0x1B: divide_unsigned(GPR_U32(ctx, rs), GPR_U32(ctx, rt), ctx->lo, ctx->hi); return true;
    case 0x20: { // ADD
        const std::int64_t sum = static_cast<std::int64_t>(GPR_S32(ctx, rs)) + GPR_S32(ctx, rt);
        if (sum > INT32_MAX || sum < INT32_MIN) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW);
        else SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(sum));
        return true;
    }
    case 0x21: SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(GPR_U32(ctx, rs) + GPR_U32(ctx, rt))); return true;
    case 0x22: { // SUB
        const std::int64_t left = static_cast<std::int64_t>(GPR_S32(ctx, rs)) - GPR_S32(ctx, rt);
        if (left > INT32_MAX || left < INT32_MIN) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW);
        else SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(left));
        return true;
    }
    case 0x23: SET_GPR_S32(ctx, rd, static_cast<std::int32_t>(GPR_U32(ctx, rs) - GPR_U32(ctx, rt))); return true;
    case 0x24: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) & GPR_U64(ctx, rt)); return true;
    case 0x25: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) | GPR_U64(ctx, rt)); return true;
    case 0x26: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) ^ GPR_U64(ctx, rt)); return true;
    case 0x27: SET_GPR_U64(ctx, rd, ~(GPR_U64(ctx, rs) | GPR_U64(ctx, rt))); return true;
    case 0x28: SET_GPR_U32(ctx, rd, ctx->sa); return true;
    case 0x29: ctx->sa = GPR_U32(ctx, rs) & 0x7Fu; return true;
    case 0x2A: SET_GPR_U64(ctx, rd, GPR_S64(ctx, rs) < GPR_S64(ctx, rt) ? 1 : 0); return true;
    case 0x2B: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) < GPR_U64(ctx, rt) ? 1 : 0); return true;
    case 0x2C:
    case 0x2E: { // DADD, DSUB
        const std::uint64_t a = GPR_U64(ctx, rs), b = GPR_U64(ctx, rt), r = f.funct() == 0x2C ? a + b : a - b;
        const std::uint64_t over = (f.funct() == 0x2C ? ~(a ^ b) : (a ^ b)) & (a ^ r);
        if ((over >> 63) != 0) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW);
        else SET_GPR_U64(ctx, rd, r);
        return true;
    }
    case 0x2D: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) + GPR_U64(ctx, rt)); return true;
    case 0x2F: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) - GPR_U64(ctx, rt)); return true;
    case 0x30: trap_if(GPR_S64(ctx, rs) >= GPR_S64(ctx, rt), rdram, ctx, runtime); return true;
    case 0x31: trap_if(GPR_U64(ctx, rs) >= GPR_U64(ctx, rt), rdram, ctx, runtime); return true;
    case 0x32: trap_if(GPR_S64(ctx, rs) < GPR_S64(ctx, rt), rdram, ctx, runtime); return true;
    case 0x33: trap_if(GPR_U64(ctx, rs) < GPR_U64(ctx, rt), rdram, ctx, runtime); return true;
    case 0x34: trap_if(GPR_U64(ctx, rs) == GPR_U64(ctx, rt), rdram, ctx, runtime); return true;
    case 0x36: trap_if(GPR_U64(ctx, rs) != GPR_U64(ctx, rt), rdram, ctx, runtime); return true;
    case 0x38: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << sa); return true;
    case 0x3A: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> sa); return true;
    case 0x3B: SET_GPR_S64(ctx, rd, GPR_S64(ctx, rt) >> sa); return true;
    case 0x3C: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << (32 + sa)); return true;
    case 0x3E: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> (32 + sa)); return true;
    case 0x3F: SET_GPR_S64(ctx, rd, GPR_S64(ctx, rt) >> (32 + sa)); return true;
    default: return false;
    }
}

bool regimm(Fields f, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    const unsigned rs = f.rs();
    const std::int64_t imm = f.simm();
    switch (f.rt()) {
    case 0x08: trap_if(GPR_S64(ctx, rs) >= imm, rdram, ctx, runtime); return true;
    case 0x09: trap_if(GPR_U64(ctx, rs) >= static_cast<std::uint64_t>(imm), rdram, ctx, runtime); return true;
    case 0x0A: trap_if(GPR_S64(ctx, rs) < imm, rdram, ctx, runtime); return true;
    case 0x0B: trap_if(GPR_U64(ctx, rs) < static_cast<std::uint64_t>(imm), rdram, ctx, runtime); return true;
    case 0x0C: trap_if(GPR_S64(ctx, rs) == imm, rdram, ctx, runtime); return true;
    case 0x0E: trap_if(GPR_S64(ctx, rs) != imm, rdram, ctx, runtime); return true;
    case 0x18: ctx->sa = ((GPR_U32(ctx, rs) ^ f.imm()) & 0xFu) << 3; return true;
    case 0x19: ctx->sa = ((GPR_U32(ctx, rs) ^ f.imm()) & 0x7u) << 4; return true;
    default: return false;
    }
}

// The 128-bit instructions of the EE.
bool mmi(Fields f, R5900Context *ctx) {
    const unsigned rs = f.rs(), rt = f.rt(), rd = f.rd(), sa = f.sa();
    const auto a = [&] { return GPR_VEC(ctx, rs); };
    const auto b = [&] { return GPR_VEC(ctx, rt); };
    const auto put = [&](__m128i v) {
        SET_GPR_VEC(ctx, rd, v);
        return true;
    };
    const unsigned funct = f.funct();
    switch (funct) {
    case 0x00:
    case 0x01:
    case 0x02:
    case 0x03: // MADD, MADDU, MSUB, MSUBU
    case 0x20:
    case 0x21: { // MADD1, MADDU1
        std::uint64_t &lo = funct >= 0x20 ? ctx->lo1 : ctx->lo, &hi = funct >= 0x20 ? ctx->hi1 : ctx->hi;
        const std::uint64_t product = (funct & 1u) != 0 ? product_unsigned(GPR_U32(ctx, rs), GPR_U32(ctx, rt))
                                                        : product_signed(GPR_S32(ctx, rs), GPR_S32(ctx, rt));
        const std::uint64_t acc = Ps2HiLoToU64(hi, lo);
        put_product((funct & 2u) != 0 ? acc - product : acc + product, lo, hi, rd, ctx);
        return true;
    }
    case 0x04: {
        const std::uint64_t v = GPR_U64(ctx, rs);
        SET_GPR_U64(ctx, rd, (static_cast<std::uint64_t>(ps2_plzcw32(static_cast<std::uint32_t>(v >> 32))) << 32) |
                                 static_cast<std::uint64_t>(ps2_plzcw32(static_cast<std::uint32_t>(v))));
        return true;
    }
    case 0x08: // MMI0
        switch (sa) {
        case 0x00: return put(PS2_PADDW(a(), b()));
        case 0x01: return put(PS2_PSUBW(a(), b()));
        case 0x02: return put(PS2_PCGTW(a(), b()));
        case 0x03: return put(PS2_PMAXW(a(), b()));
        case 0x04: return put(PS2_PADDH(a(), b()));
        case 0x05: return put(PS2_PSUBH(a(), b()));
        case 0x06: return put(PS2_PCGTH(a(), b()));
        case 0x07: return put(PS2_PMAXH(a(), b()));
        case 0x08: return put(PS2_PADDB(a(), b()));
        case 0x09: return put(PS2_PSUBB(a(), b()));
        case 0x0A: return put(PS2_PCGTB(a(), b()));
        case 0x10: return put(PS2_PADDSW(a(), b()));
        case 0x11: return put(PS2_PSUBSW(a(), b()));
        case 0x12: return put(PS2_PEXTLW(a(), b()));
        case 0x13: return put(PS2_PPACW(a(), b()));
        case 0x14: return put(_mm_adds_epi16(a(), b()));
        case 0x15: return put(_mm_subs_epi16(a(), b()));
        case 0x16: return put(PS2_PEXTLH(a(), b()));
        case 0x17: return put(PS2_PPACH(a(), b()));
        case 0x18: return put(_mm_adds_epi8(a(), b()));
        case 0x19: return put(_mm_subs_epi8(a(), b()));
        case 0x1A: return put(PS2_PEXTLB(a(), b()));
        case 0x1B: return put(PS2_PPACB(a(), b()));
        default: return false;
        }
    case 0x09: // MMI2
        switch (sa) {
        case 0x08: return put(_mm_unpacklo_epi64(_mm_cvtsi64_si128(static_cast<std::int64_t>(ctx->hi)),
                                                 _mm_cvtsi64_si128(static_cast<std::int64_t>(ctx->hi1))));
        case 0x09: return put(_mm_unpacklo_epi64(_mm_cvtsi64_si128(static_cast<std::int64_t>(ctx->lo)),
                                                 _mm_cvtsi64_si128(static_cast<std::int64_t>(ctx->lo1))));
        case 0x0A: return put(PS2_PINTH(a(), b()));
        case 0x0E: return put(PS2_PCPYLD(a(), b()));
        case 0x12: return put(PS2_PAND(a(), b()));
        case 0x13: return put(PS2_PXOR(a(), b()));
        case 0x1C: { // PMULTH as the recompiled code has it
            const __m128i product = _mm_madd_epi16(a(), b());
            alignas(16) std::int32_t p[4];
            _mm_store_si128(reinterpret_cast<__m128i *>(p), product);
            const std::int64_t sum = static_cast<std::int64_t>(p[0]) + p[1] + p[2] + p[3];
            ctx->lo = static_cast<std::uint32_t>(sum);
            ctx->hi = static_cast<std::uint32_t>(sum >> 32);
            SET_GPR_U64(ctx, rd, sum);
            return true;
        }
        default: return false;
        }
    case 0x10: SET_GPR_U64(ctx, rd, ctx->hi1); return true;
    case 0x11: ctx->hi1 = GPR_U64(ctx, rs); return true;
    case 0x12: SET_GPR_U64(ctx, rd, ctx->lo1); return true;
    case 0x13: ctx->lo1 = GPR_U64(ctx, rs); return true;
    case 0x18: put_product(product_signed(GPR_S32(ctx, rs), GPR_S32(ctx, rt)), ctx->lo1, ctx->hi1, rd, ctx); return true;
    case 0x19: put_product(product_unsigned(GPR_U32(ctx, rs), GPR_U32(ctx, rt)), ctx->lo1, ctx->hi1, rd, ctx); return true;
    case 0x1A: divide(GPR_S32(ctx, rs), GPR_S32(ctx, rt), ctx->lo1, ctx->hi1); return true;
    case 0x1B: divide_unsigned(GPR_U32(ctx, rs), GPR_U32(ctx, rt), ctx->lo1, ctx->hi1); return true;
    case 0x28: // MMI1
        switch (sa) {
        case 0x01: return put(PS2_PABSW(b()));
        case 0x02: return put(PS2_PCEQW(a(), b()));
        case 0x03: return put(PS2_PMINW(a(), b()));
        case 0x05: return put(PS2_PABSH(b()));
        case 0x06: return put(PS2_PCEQH(a(), b()));
        case 0x07: return put(PS2_PMINH(a(), b()));
        case 0x0A: return put(PS2_PCEQB(a(), b()));
        case 0x10: return put(ps2_paddu32(a(), b()));
        case 0x12: return put(PS2_PEXTUW(a(), b()));
        case 0x14: return put(_mm_adds_epu16(a(), b()));
        case 0x15: return put(_mm_subs_epu16(a(), b()));
        case 0x16: return put(PS2_PEXTUH(a(), b()));
        case 0x18: return put(_mm_adds_epu8(a(), b()));
        case 0x19: return put(_mm_subs_epu8(a(), b()));
        case 0x1A: return put(PS2_PEXTUB(a(), b()));
        case 0x1B: return put(PS2_QFSRV(a(), b(), ctx->sa & 0x7F));
        default: return false;
        }
    case 0x29: // MMI3
        switch (sa) {
        case 0x08: ctx->hi = GPR_U64(ctx, rs); ctx->hi1 = static_cast<std::uint64_t>(PS2_EXTRACT_EPI64_1(a())); return true;
        case 0x09: ctx->lo = GPR_U64(ctx, rs); ctx->lo1 = static_cast<std::uint64_t>(PS2_EXTRACT_EPI64_1(a())); return true;
        case 0x0A: return put(PS2_PINTEH(a(), b()));
        case 0x0E: return put(_mm_unpackhi_epi64(a(), b())); // PCPYUD
        case 0x12: return put(PS2_POR(a(), b()));
        case 0x13: return put(PS2_PNOR(a(), b()));
        case 0x1B: return put(_mm_shufflehi_epi16(_mm_shufflelo_epi16(b(), 0), 0)); // PCPYH
        default: return false;
        }
    case 0x30: // PMFHL
        switch (sa) {
        case 0x00: return put(PS2_PMFHL_LW(ctx));
        case 0x01: return put(PS2_PMFHL_UW(ctx));
        case 0x02: return put(PS2_PMFHL_SLW(ctx));
        case 0x03: return put(PS2_PMFHL_LH(ctx));
        case 0x04: return put(PS2_PMFHL_SH(ctx));
        default: return false;
        }
    case 0x34: return put(_mm_slli_epi16(b(), static_cast<int>(sa & 15u)));
    case 0x36: return put(_mm_srli_epi16(b(), static_cast<int>(sa & 15u)));
    case 0x37: return put(_mm_srai_epi16(b(), static_cast<int>(sa & 15u)));
    case 0x3C: return put(_mm_slli_epi32(b(), static_cast<int>(sa)));
    case 0x3E: return put(_mm_srli_epi32(b(), static_cast<int>(sa)));
    case 0x3F: return put(_mm_srai_epi32(b(), static_cast<int>(sa)));
    default: return false;
    }
}

std::uint32_t *cop0_register(R5900Context *ctx, unsigned number) {
    switch (number) {
    case 0: return &ctx->cop0_index;
    case 1: return &ctx->cop0_random;
    case 2: return &ctx->cop0_entrylo0;
    case 3: return &ctx->cop0_entrylo1;
    case 4: return &ctx->cop0_context;
    case 5: return &ctx->cop0_pagemask;
    case 6: return &ctx->cop0_wired;
    case 8: return &ctx->cop0_badvaddr;
    case 9: return &ctx->cop0_count;
    case 10: return &ctx->cop0_entryhi;
    case 11: return &ctx->cop0_compare;
    case 12: return &ctx->cop0_status;
    case 13: return &ctx->cop0_cause;
    case 14: return &ctx->cop0_epc;
    case 15: return &ctx->cop0_prid;
    case 16: return &ctx->cop0_config;
    case 23: return &ctx->cop0_badpaddr;
    case 24: return &ctx->cop0_debug;
    case 25: return &ctx->cop0_perf;
    case 28: return &ctx->cop0_taglo;
    case 29: return &ctx->cop0_taghi;
    case 30: return &ctx->cop0_errorepc;
    default: return nullptr;
    }
}

bool cop0(Fields f, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    if (f.rs() == 0x00) {
        const std::uint32_t *const from = cop0_register(ctx, f.rd());
        SET_GPR_S32(ctx, f.rt(), from != nullptr ? static_cast<std::int32_t>(*from) : 0);
        return true;
    }
    if (f.rs() == 0x04) {
        std::uint32_t *const to = cop0_register(ctx, f.rd());
        const std::uint32_t v = GPR_U32(ctx, f.rt());
        switch (f.rd()) {
        case 0: ctx->cop0_index = v & 0x3Fu; break;
        case 1:
        case 8:
        case 15: break; // read only
        case 2:
        case 3: *to = v & 0x3FFFFFFFu; break;
        case 5: ctx->cop0_pagemask = v & 0x01FFE000u; break;
        case 12: ctx->cop0_status = v & 0xFF57FFFFu; break;
        case 6:
            ctx->cop0_wired = v & 0x3Fu;
            ctx->cop0_random = 47;
            break;
        case 10: ctx->cop0_entryhi = v & 0xC00000FFu; break;
        default:
            if (to != nullptr) *to = v;
        }
        return true;
    }
    if (f.rs() != 0x10) return false;
    switch (f.funct()) {
    case 0x01: runtime->handleTLBR(rdram, ctx); return true;
    case 0x02: runtime->handleTLBWI(rdram, ctx); return true;
    case 0x06: runtime->handleTLBWR(rdram, ctx); return true;
    case 0x08: runtime->handleTLBP(rdram, ctx); return true;
    case 0x18: { // ERET
        const bool error = (ctx->cop0_status & 0x4u) != 0;
        ctx->pc = error ? ctx->cop0_errorepc : ctx->cop0_epc;
        ctx->cop0_status &= error ? ~0x4u : ~0x2u;
        runtime->clearLLBit(ctx);
        return true;
    }
    case 0x38: ctx->cop0_status |= 0x10000u; return true;
    case 0x39: ctx->cop0_status &= ~0x10000u; return true;
    default: return false;
    }
}

bool cop1(Fields f, R5900Context *ctx) {
    const unsigned ft = f.rt(), fs = f.rd(), fd = f.sa();
    float *const r = ctx->f;
    const auto condition = [ctx](bool yes) {
        ctx->fcr31 = yes ? ctx->fcr31 | 0x800000u : ctx->fcr31 & ~0x800000u;
        return true;
    };
    switch (f.rs()) {
    case 0x00: SET_GPR_U32(ctx, ft, std::bit_cast<std::uint32_t>(r[fs])); return true;
    case 0x02: SET_GPR_U32(ctx, ft, fs == 31 ? ctx->fcr31 : 0u); return true;
    case 0x04: r[fs] = std::bit_cast<float>(GPR_U32(ctx, ft)); return true;
    case 0x06:
        if (fs == 31) ctx->fcr31 = GPR_U32(ctx, ft);
        return true;
    case 0x14: // from an integer
        if (f.funct() != 0x20) return false;
        r[fd] = FPU_CVT_S_W(std::bit_cast<std::int32_t>(r[fs]));
        return true;
    case 0x10: break;
    default: return false;
    }
    switch (f.funct()) {
    case 0x00: r[fd] = FPU_ADD_S(r[fs], r[ft]); return true;
    case 0x01: r[fd] = FPU_SUB_S(r[fs], r[ft]); return true;
    case 0x02: r[fd] = FPU_MUL_S(r[fs], r[ft]); return true;
    case 0x03: r[fd] = FPU_DIV_S(r[fs], r[ft]); return true;
    case 0x04: r[fd] = FPU_SQRT_S(r[ft]); return true; // of ft, unlike other MIPS processors
    case 0x05: r[fd] = FPU_ABS_S(r[fs]); return true;
    case 0x06: r[fd] = r[fs]; return true;
    case 0x07: r[fd] = FPU_NEG_S(r[fs]); return true;
    case 0x16: r[fd] = FPU_RSQRT_S(r[fs], r[ft]); return true;
    case 0x18: FPU_SET_ACC(ctx, FPU_ADD_S(r[fs], r[ft])); return true;
    case 0x19: FPU_SET_ACC(ctx, FPU_SUB_S(r[fs], r[ft])); return true;
    case 0x1A: FPU_SET_ACC(ctx, FPU_MUL_S(r[fs], r[ft])); return true;
    case 0x1C: r[fd] = FPU_ADD_S(ctx->f_acc, FPU_MUL_S(r[fs], r[ft])); return true;
    case 0x1D: r[fd] = FPU_SUB_S(ctx->f_acc, FPU_MUL_S(r[fs], r[ft])); return true;
    case 0x1E: FPU_SET_ACC(ctx, FPU_ADD_S(ctx->f_acc, FPU_MUL_S(r[fs], r[ft]))); return true;
    case 0x1F: FPU_SET_ACC(ctx, FPU_SUB_S(ctx->f_acc, FPU_MUL_S(r[fs], r[ft]))); return true;
    case 0x24: r[fd] = std::bit_cast<float>(static_cast<std::int32_t>(FPU_CVT_W_S(r[fs]))); return true;
    case 0x28: r[fd] = std::max(r[fs], r[ft]); return true;
    case 0x29: r[fd] = std::min(r[fs], r[ft]); return true;
    case 0x30: return condition(false);
    case 0x32: return condition(FPU_C_EQ_S(r[fs], r[ft]));
    case 0x34: return condition(FPU_C_OLT_S(r[fs], r[ft]));
    case 0x36: return condition(FPU_C_OLE_S(r[fs], r[ft]));
    default: return false;
    }
}

// The vector unit as the processor's own instructions use it.
class Vu {
public:
    Vu(Fields f, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        : f_(f), rdram_(rdram), c_(ctx), runtime_(runtime), fs_(f.rd()), ft_(f.rt()), fd_(f.sa()) {
        const auto on = [&f](unsigned bit) { return (f.i >> bit) & 1u ? -1 : 0; };
        mask_ = _mm_castsi128_ps(_mm_set_epi32(on(21), on(22), on(23), on(24)));
    }

    bool run() { return (f_.i & 0x3Cu) == 0x3Cu ? second() : first(); }

private:
    [[nodiscard]] __m128 fs() const { return c_->vu0_vf[fs_]; }
    [[nodiscard]] __m128 ft() const { return c_->vu0_vf[ft_]; }
    [[nodiscard]] __m128 q() const { return _mm_set1_ps(c_->vu0_q); }
    [[nodiscard]] __m128 imm() const { return _mm_set1_ps(c_->vu0_i); }
    // One part of ft, for the four.
    [[nodiscard]] __m128 part(unsigned which) const {
        const __m128 v = ft();
        switch (which & 3u) {
        case 0: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 0, 0, 0));
        case 1: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 1, 1, 1));
        case 2: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 2, 2, 2));
        default: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 3, 3, 3));
        }
    }
    [[nodiscard]] __m128 cross() const {
        const __m128 a = fs(), b = ft();
        return PS2_VMUL(_mm_shuffle_ps(a, a, _MM_SHUFFLE(3, 0, 2, 1)), _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 1, 0, 2)));
    }
    static float one(__m128 v, unsigned which) {
        alignas(16) float parts[4];
        _mm_store_ps(parts, v);
        return parts[which & 3u];
    }
    bool to(unsigned number, __m128 v) {
        if (number != 0) c_->vu0_vf[number] = _mm_blendv_ps(c_->vu0_vf[number], v, mask_);
        return true;
    }
    bool acc(__m128 v) {
        c_->vu0_acc = _mm_blendv_ps(c_->vu0_acc, v, mask_);
        return true;
    }
    bool integer(unsigned number, std::uint32_t v) {
        if ((number & 15u) != 0) c_->vi[number & 15u] = static_cast<std::uint16_t>(v);
        return true;
    }
    [[nodiscard]] __m128 plus(__m128 v) const { return PS2_VADD(c_->vu0_acc, PS2_VMUL(fs(), v)); }
    [[nodiscard]] __m128 minus(__m128 v) const { return PS2_VSUB(c_->vu0_acc, PS2_VMUL(fs(), v)); }

    bool first() {
        const unsigned op = f_.funct();
        switch (op >> 2) {
        case 0: return to(fd_, PS2_VADD(fs(), part(op)));
        case 1: return to(fd_, PS2_VSUB(fs(), part(op)));
        case 2: return to(fd_, plus(part(op)));
        case 3: return to(fd_, minus(part(op)));
        case 4: return to(fd_, _mm_max_ps(fs(), part(op)));
        case 5: return to(fd_, _mm_min_ps(fs(), part(op)));
        case 6: return to(fd_, PS2_VMUL(fs(), part(op)));
        default: break;
        }
        const auto vi = [this](unsigned n) { return static_cast<std::uint32_t>(c_->vi[n & 15u]); };
        switch (op) {
        case 0x1C: return to(fd_, PS2_VMUL(fs(), q()));
        case 0x1D: return to(fd_, _mm_max_ps(fs(), imm()));
        case 0x1E: return to(fd_, PS2_VMUL(fs(), imm()));
        case 0x1F: return to(fd_, _mm_min_ps(fs(), imm()));
        case 0x20: return to(fd_, PS2_VADD(fs(), q()));
        case 0x21: return to(fd_, plus(q()));
        case 0x22: return to(fd_, PS2_VADD(fs(), imm()));
        case 0x23: return to(fd_, plus(imm()));
        case 0x24: return to(fd_, PS2_VSUB(fs(), q()));
        case 0x25: return to(fd_, minus(q()));
        case 0x26: return to(fd_, PS2_VSUB(fs(), imm()));
        case 0x27: return to(fd_, minus(imm()));
        case 0x28: return to(fd_, PS2_VADD(fs(), ft()));
        case 0x29: return to(fd_, plus(ft()));
        case 0x2A: return to(fd_, PS2_VMUL(fs(), ft()));
        case 0x2B: return to(fd_, _mm_max_ps(fs(), ft()));
        case 0x2C: return to(fd_, PS2_VSUB(fs(), ft()));
        case 0x2D: return to(fd_, minus(ft()));
        case 0x2E: return to(fd_, PS2_VSUB(c_->vu0_acc, cross()));
        case 0x2F: return to(fd_, _mm_min_ps(fs(), ft()));
        case 0x30: return integer(fd_, vi(fs_) + vi(ft_));
        case 0x31: return integer(fd_, vi(fs_) - vi(ft_));
        case 0x32: return integer(ft_, vi(fs_) + static_cast<std::uint32_t>(static_cast<std::int32_t>(fd_ << 27) >> 27));
        case 0x34: return integer(fd_, vi(fs_) & vi(ft_));
        case 0x35: return integer(fd_, vi(fs_) | vi(ft_));
        case 0x38: return micro((f_.i >> 6) & 0x7FFFu);
        case 0x39: return micro(c_->vu0_cmsar0 & 0x1FFu);
        default: return false;
        }
    }

    bool micro(std::uint32_t number) {
        c_->vu0_pc = number << 3;
        runtime_->vu0StartMicroProgram(rdram_, c_, number << 3);
        return true;
    }

    // Fixed point with 0, 4, 12 or 15 bits after the point.
    static __m128 scale(unsigned which, bool up) {
        static constexpr float kBits[4] = {1.0f, 16.0f, 4096.0f, 32768.0f};
        return _mm_set1_ps(up ? kBits[which & 3u] : 1.0f / kBits[which & 3u]);
    }

    bool second() {
        const unsigned op = (f_.i & 3u) | ((f_.i >> 4) & 0x7Cu);
        const unsigned fsf = (f_.i >> 21) & 3u, ftf = (f_.i >> 23) & 3u;
        switch (op) {
        case 0x00: case 0x01: case 0x02: case 0x03: return acc(PS2_VADD(fs(), part(op)));
        case 0x04: case 0x05: case 0x06: case 0x07: return acc(PS2_VSUB(fs(), part(op)));
        case 0x08: case 0x09: case 0x0A: case 0x0B: return acc(plus(part(op)));
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: return acc(minus(part(op)));
        case 0x10: case 0x11: case 0x12: case 0x13:
            return to(ft_, _mm_mul_ps(_mm_cvtepi32_ps(_mm_castps_si128(fs())), scale(op, false)));
        case 0x14: case 0x15: case 0x16: case 0x17:
            return to(ft_, _mm_castsi128_ps(_mm_cvttps_epi32(_mm_mul_ps(fs(), scale(op, true)))));
        case 0x18: case 0x19: case 0x1A: case 0x1B: return acc(PS2_VMUL(fs(), part(op)));
        case 0x1C: return acc(PS2_VMUL(fs(), q()));
        case 0x1D: return to(ft_, _mm_andnot_ps(_mm_set1_ps(-0.0f), fs()));
        case 0x1E: return acc(PS2_VMUL(fs(), imm()));
        case 0x20: return acc(PS2_VADD(fs(), q()));
        case 0x21: return acc(plus(q()));
        case 0x22: return acc(PS2_VADD(fs(), imm()));
        case 0x23: return acc(plus(imm()));
        case 0x24: return acc(PS2_VSUB(fs(), q()));
        case 0x25: return acc(minus(q()));
        case 0x26: return acc(PS2_VSUB(fs(), imm()));
        case 0x27: return acc(minus(imm()));
        case 0x28: return acc(PS2_VADD(fs(), ft()));
        case 0x29: return acc(plus(ft()));
        case 0x2A: return acc(PS2_VMUL(fs(), ft()));
        case 0x2C: return acc(PS2_VSUB(fs(), ft()));
        case 0x2D: return acc(minus(ft()));
        case 0x2E: return acc(cross());
        case 0x2F: return true; // VNOP
        case 0x30: return to(ft_, fs());
        case 0x31: return to(ft_, _mm_shuffle_ps(fs(), fs(), _MM_SHUFFLE(0, 3, 2, 1)));
        case 0x38: {
            const float a = one(fs(), fsf), b = one(ft(), ftf);
            c_->vu0_q = b != 0.0f ? a / b : 0.0f;
            return true;
        }
        case 0x39: c_->vu0_q = std::sqrt(std::max(0.0f, one(ft(), ftf))); return true;
        case 0x3A: {
            // As the recompiled code has it, which leaves fs out: the game divides one by it.
            const float b = one(ft(), ftf);
            c_->vu0_q = b > 0.0f ? 1.0f / std::sqrt(b) : 0.0f;
            return true;
        }
        case 0x3B: return true; // VWAITQ
        case 0x3C: return integer(ft_, std::bit_cast<std::uint32_t>(one(fs(), fsf)));
        case 0x3D: return to(ft_, _mm_set1_ps(std::bit_cast<float>(static_cast<std::int32_t>(static_cast<std::int16_t>(c_->vi[fs_ & 15u])))));
        default: return false;
        }
    }

    Fields f_;
    std::uint8_t *rdram_;
    R5900Context *c_;
    PS2Runtime *runtime_;
    unsigned fs_, ft_, fd_;
    __m128 mask_{};
};

bool cop2(Fields f, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    if ((f.i & 0x02000000u) != 0) return Vu(f, rdram, ctx, runtime).run();
    const unsigned rt = f.rt(), number = f.rd();
    switch (f.rs()) {
    case 0x01: SET_GPR_VEC(ctx, rt, _mm_castps_si128(ctx->vu0_vf[number])); return true;
    case 0x05:
        if (number != 0) ctx->vu0_vf[number] = _mm_castsi128_ps(GPR_VEC(ctx, rt));
        return true;
    case 0x02: {
        std::uint32_t v = 0;
        if (number < 16) v = ctx->vi[number];
        else if (number == 16) v = ctx->vu0_status;
        else if (number == 17) v = ctx->vu0_mac_flags;
        else if (number == 18) v = ctx->vu0_clip_flags;
        else if (number == 21) v = std::bit_cast<std::uint32_t>(ctx->vu0_i);
        else if (number == 22) v = std::bit_cast<std::uint32_t>(ctx->vu0_q);
        else if (number == 27) v = ctx->vu0_cmsar0;
        else if (number == 29) v = ctx->vu0_vpu_stat;
        SET_GPR_U32(ctx, rt, v);
        return true;
    }
    case 0x06: {
        const std::uint32_t v = GPR_U32(ctx, rt);
        if (number < 16) {
            if (number != 0) ctx->vi[number] = static_cast<std::uint16_t>(v);
        } else if (number == 16) ctx->vu0_status = static_cast<std::uint16_t>(v);
        else if (number == 18) ctx->vu0_clip_flags = v;
        else if (number == 21) ctx->vu0_i = std::bit_cast<float>(v);
        else if (number == 22) ctx->vu0_q = std::bit_cast<float>(v);
        else if (number == 27) ctx->vu0_cmsar0 = v;
        return true;
    }
    default: return false;
    }
}

} // namespace

bool execute_instruction(std::uint32_t instruction, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    const Fields f{instruction};
    const unsigned rs = f.rs(), rt = f.rt();
    const std::uint32_t at = GPR_U32(ctx, rs) + static_cast<std::uint32_t>(f.simm());
    switch (f.op()) {
    case 0x00: return special(f, rdram, ctx, runtime);
    case 0x01: return regimm(f, rdram, ctx, runtime);
    case 0x08: { // ADDI
        const std::int64_t sum = static_cast<std::int64_t>(GPR_S32(ctx, rs)) + f.simm();
        if (sum > INT32_MAX || sum < INT32_MIN) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW);
        else SET_GPR_S32(ctx, rt, static_cast<std::int32_t>(sum));
        return true;
    }
    case 0x09: SET_GPR_S32(ctx, rt, static_cast<std::int32_t>(at)); return true;
    case 0x0A: SET_GPR_U64(ctx, rt, GPR_S64(ctx, rs) < f.simm() ? 1 : 0); return true;
    case 0x0B: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) < static_cast<std::uint64_t>(static_cast<std::int64_t>(f.simm())) ? 1 : 0); return true;
    case 0x0C: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) & f.imm()); return true;
    case 0x0D: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) | f.imm()); return true;
    case 0x0E: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) ^ f.imm()); return true;
    case 0x0F: SET_GPR_S32(ctx, rt, static_cast<std::int32_t>(f.imm() << 16)); return true;
    case 0x10: return cop0(f, rdram, ctx, runtime);
    case 0x11: return cop1(f, ctx);
    case 0x12: return cop2(f, rdram, ctx, runtime);
    case 0x18: { // DADDI
        const std::uint64_t a = GPR_U64(ctx, rs), b = static_cast<std::uint64_t>(static_cast<std::int64_t>(f.simm())), r = a + b;
        if (((~(a ^ b) & (a ^ r)) >> 63) != 0) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW);
        else SET_GPR_U64(ctx, rt, r);
        return true;
    }
    case 0x19: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) + static_cast<std::uint64_t>(static_cast<std::int64_t>(f.simm()))); return true;
    case 0x1A: { // LDL
        const std::uint32_t shift = (7u - (at & 7u)) * 8u;
        const std::uint64_t mem = READ64(at & ~7u);
        SET_GPR_U64(ctx, rt, (GPR_U64(ctx, rt) & ((1ull << shift) - 1ull)) | (mem << shift));
        return true;
    }
    case 0x1B: { // LDR
        const std::uint32_t shift = (at & 7u) * 8u;
        const std::uint64_t mem = READ64(at & ~7u);
        SET_GPR_U64(ctx, rt, (GPR_U64(ctx, rt) & ~(~0ull >> shift)) | (mem >> shift));
        return true;
    }
    case 0x1C: return mmi(f, ctx);
    case 0x1E: SET_GPR_VEC(ctx, rt, READ128(at & ~15u)); return true;
    case 0x1F: WRITE128(at & ~15u, GPR_VEC(ctx, rt)); return true;
    case 0x20: SET_GPR_S32(ctx, rt, static_cast<std::int8_t>(READ8(at))); return true;
    case 0x21: SET_GPR_S32(ctx, rt, static_cast<std::int16_t>(READ16(at))); return true;
    case 0x22: { // LWL
        const std::uint32_t shift = (3u - (at & 3u)) * 8u, mem = READ32(at & ~3u);
        SET_GPR_S32(ctx, rt, static_cast<std::int32_t>((GPR_U32(ctx, rt) & ((1u << shift) - 1u)) | (mem << shift)));
        return true;
    }
    case 0x23: SET_GPR_S32(ctx, rt, static_cast<std::int32_t>(READ32(at))); return true;
    case 0x24: SET_GPR_ZE32(ctx, rt, READ8(at)); return true;
    case 0x25: SET_GPR_ZE32(ctx, rt, READ16(at)); return true;
    case 0x26: { // LWR: the upper half stays unless the whole word came
        const std::uint32_t offset = at & 3u, shift = offset * 8u, mem = READ32(at & ~3u);
        const std::uint32_t merged = (GPR_U32(ctx, rt) & ~(~0u >> shift)) | (mem >> shift);
        if (offset == 0) SET_GPR_S32(ctx, rt, static_cast<std::int32_t>(merged));
        else SET_GPR_U64(ctx, rt, (GPR_U64(ctx, rt) & 0xFFFFFFFF00000000ull) | merged);
        return true;
    }
    case 0x27: SET_GPR_ZE32(ctx, rt, READ32(at)); return true;
    case 0x28: WRITE8(at, static_cast<std::uint8_t>(GPR_U32(ctx, rt))); return true;
    case 0x29: WRITE16(at, static_cast<std::uint16_t>(GPR_U32(ctx, rt))); return true;
    case 0x2A: { // SWL
        const std::uint32_t shift = (3u - (at & 3u)) * 8u, mask = ~0u >> shift, word = at & ~3u;
        const std::uint32_t mem = READ32(word);
        WRITE32(word, (mem & ~mask) | (GPR_U32(ctx, rt) >> shift));
        return true;
    }
    case 0x2B: WRITE32(at, GPR_U32(ctx, rt)); return true;
    case 0x2C: { // SDL
        const std::uint32_t shift = (7u - (at & 7u)) * 8u, word = at & ~7u;
        const std::uint64_t mask = ~0ull >> shift, mem = READ64(word);
        WRITE64(word, (mem & ~mask) | (GPR_U64(ctx, rt) >> shift));
        return true;
    }
    case 0x2D: { // SDR
        const std::uint32_t shift = (at & 7u) * 8u, word = at & ~7u;
        const std::uint64_t mask = ~0ull << shift, mem = READ64(word);
        WRITE64(word, (mem & ~mask) | (GPR_U64(ctx, rt) << shift));
        return true;
    }
    case 0x2E: { // SWR
        const std::uint32_t shift = (at & 3u) * 8u, mask = ~0u << shift, word = at & ~3u;
        const std::uint32_t mem = READ32(word);
        WRITE32(word, (mem & ~mask) | (GPR_U32(ctx, rt) << shift));
        return true;
    }
    case 0x2F: return true; // CACHE
    case 0x30:
        SET_GPR_S32(ctx, rt, static_cast<std::int32_t>(READ32(at)));
        ctx->llbit = 1;
        ctx->lladdr = at;
        return true;
    case 0x31: ctx->f[rt] = std::bit_cast<float>(READ32(at)); return true;
    case 0x33: return true; // PREF
    case 0x36:
        if (rt != 0) ctx->vu0_vf[rt] = _mm_castsi128_ps(READ128(at & ~15u));
        return true;
    case 0x37: SET_GPR_U64(ctx, rt, READ64(at)); return true;
    case 0x38: { // SC
        const bool held = ctx->llbit != 0 && ctx->lladdr == at;
        if (held) WRITE32(at, GPR_U32(ctx, rt));
        SET_GPR_S32(ctx, rt, held ? 1 : 0);
        ctx->llbit = ctx->lladdr = 0;
        return true;
    }
    case 0x39: WRITE32(at, std::bit_cast<std::uint32_t>(ctx->f[rt])); return true;
    case 0x3E: WRITE128(at & ~15u, _mm_castps_si128(ctx->vu0_vf[rt])); return true;
    case 0x3F: WRITE64(at, GPR_U64(ctx, rt)); return true;
    default: return false;
    }
}

namespace {

// What a branch does. `Skips`: a likely branch not taken, whose next instruction is left out.
enum class Flow { None, Goes, Stays, Skips };

struct Branch {
    Flow flow = Flow::None;
    std::uint32_t target = 0;
    unsigned link = 0;      // the register that gets the address after it (0: none)
    bool by_register = false;
};

Branch branch_at(std::uint32_t instruction, std::uint32_t pc, const R5900Context *ctx) {
    const Fields f{instruction};
    const unsigned rs = f.rs(), rt = f.rt();
    const std::uint32_t near_by = pc + 4u + (static_cast<std::uint32_t>(f.simm()) << 2);
    const auto when = [&](bool yes, bool likely, unsigned link = 0u) {
        return Branch{yes ? Flow::Goes : likely ? Flow::Skips : Flow::Stays, near_by, link, false};
    };
    switch (f.op()) {
    case 0x00:
        if (f.funct() == 0x08) return {Flow::Goes, GPR_U32(ctx, rs), 0u, true};
        if (f.funct() == 0x09) return {Flow::Goes, GPR_U32(ctx, rs), f.rd(), true};
        return {};
    case 0x01: {
        const bool likely = (rt & 2u) != 0;
        if (rt <= 3u) return when((rt & 1u) != 0 ? GPR_S64(ctx, rs) >= 0 : GPR_S64(ctx, rs) < 0, likely);
        if (rt >= 0x10u && rt <= 0x13u) return when((rt & 1u) != 0 ? GPR_S64(ctx, rs) >= 0 : GPR_S64(ctx, rs) < 0, likely, 31u);
        return {};
    }
    case 0x02: return {Flow::Goes, ((pc + 4u) & 0xF0000000u) | ((f.i & 0x03FFFFFFu) << 2), 0u, false};
    case 0x03: return {Flow::Goes, ((pc + 4u) & 0xF0000000u) | ((f.i & 0x03FFFFFFu) << 2), 31u, false};
    case 0x04:
    case 0x14: return when(GPR_U64(ctx, rs) == GPR_U64(ctx, rt), f.op() == 0x14);
    case 0x05:
    case 0x15: return when(GPR_U64(ctx, rs) != GPR_U64(ctx, rt), f.op() == 0x15);
    case 0x06:
    case 0x16: return when(GPR_S64(ctx, rs) <= 0, f.op() == 0x16);
    case 0x07:
    case 0x17: return when(GPR_S64(ctx, rs) > 0, f.op() == 0x17);
    case 0x11:
        if (rs == 0x08 && rt < 4u) return when(((ctx->fcr31 & 0x800000u) != 0) == ((rt & 1u) != 0), (rt & 2u) != 0);
        return {};
    default: return {};
    }
}

void unknown(std::uint32_t instruction, std::uint32_t pc) {
    static int told = 0;
    if (++told <= 8) std::fprintf(stderr, "[mods] %08X: %08X is not an instruction the PS2's processor has here\n", pc, instruction);
}

} // namespace

void interpret(std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    using Kind = PS2Runtime::GuestBranchKind;
    std::uint32_t pc = ctx->pc;
    while (known_changed(pc) || runs_from_memory(pc)) {
        ctx->pc = pc;
        const std::uint32_t instruction = FAST_READ32(pc);
        if ((instruction & 0xFC00003Fu) == 0x0000000Cu) { // SYSCALL
            ctx->pc = pc + 4u;
            runtime->handleSyscall(rdram, ctx, (instruction >> 6) & 0xFFFFFu);
            if (ctx->pc != pc + 4u || runtime->isStopRequested()) return;
            pc += 4u;
            continue;
        }
        const Branch branch = branch_at(instruction, pc, ctx);
        if (branch.flow == Flow::None) {
            if (!execute_instruction(instruction, rdram, ctx, runtime)) unknown(instruction, pc);
            if (ctx->pc != pc) return; // an exception's handler
            pc += 4u;
            continue;
        }
        const std::uint32_t after = pc + 8u;
        if (branch.flow == Flow::Skips) {
            pc = after;
            continue;
        }
        if (branch.link != 0) SET_GPR_U32(ctx, branch.link, after);
        ctx->pc = pc + 4u;
        ctx->in_delay_slot = true;
        ctx->branch_pc = pc;
        const std::uint32_t slot = FAST_READ32(pc + 4u);
        if ((slot & 0xFC00003Fu) == 0x0000000Cu) {
            ctx->pc = after;
            runtime->handleSyscall(rdram, ctx, (slot >> 6) & 0xFFFFFu);
        } else if (!execute_instruction(slot, rdram, ctx, runtime)) {
            unknown(slot, pc + 4u);
        }
        ctx->in_delay_slot = false;
        if (branch.flow == Flow::Stays) {
            pc = after;
            continue;
        }
        ctx->pc = branch.target;
        if (branch.link != 0) {
            if (!runtime->dispatchGuestBranch(rdram, ctx, branch.target, pc, after, branch.by_register ? Kind::IndirectCall : Kind::DirectCall, "mod")) return;
            pc = after;
            continue;
        }
        if (branch.by_register && Fields{instruction}.rs() == 31u) return; // to whoever called
        const bool jump = branch.by_register || Fields{instruction}.op() == 2u; // to another function, which may be the host's
        if (!runs_from_memory(branch.target) || (jump && ps2IsReplaced(branch.target))) {
            (void)runtime->dispatchGuestBranch(rdram, ctx, branch.target, pc, 0u, branch.by_register ? Kind::IndirectJump : Kind::DirectJump, "mod");
            return;
        }
        if (branch.target <= pc && runtime->eeCheckpointDue()) return;
        pc = branch.target;
    }
    // Recompiled code from here on.
    ctx->pc = pc;
    (void)runtime->dispatchGuestBranch(rdram, ctx, pc, pc - 4u, 0u, Kind::DirectJump, "mod");
}

} // namespace mhf::ps2
