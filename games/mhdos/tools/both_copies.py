"""Makes the code of the copy with the English patch serve the Japanese one too, and gives bounces the console's results.

The two copies differ in 32 instructions of 8 functions; each place below asks the memory which one is loaded."""
import re

JP = "mhdos_japanese(rdram)"
HELP = '''
// The Japanese copy has a branch at 0x2E84FC (always in memory) where the translation has nothing.
static inline bool mhdos_japanese(uint8_t* rdram) { uint32_t w; __builtin_memcpy_(&w, rdram + 0x2E84FCu, 4); return w != 0u; }
'''.replace("__builtin_memcpy_", "std::memcpy")
HIT = '''
// Hitzones and motions are percentages. The console divides to the nearest value, and its multiplier gives the value
// just below 0.2 and 0.8 when it multiplies them by 1: weapons bounce or not on those last bits.
struct MhdosPercent { float v[256]; constexpr MhdosPercent() : v{} { for (int i = 0; i < 256; ++i) v[i] = i / 100.0f; } };
static constexpr MhdosPercent kMhdosPercent;
static inline float mhdos_percent(float x) { return x >= 0.0f && x < 256.0f ? kMhdosPercent.v[static_cast<int>(x)] : x / 100.0f; }
static inline float mhdos_mul_percent(float a, float b) {
    const uint32_t u = std::bit_cast<uint32_t>(b);
    if (std::bit_cast<uint32_t>(a) == 0x3F800000u && (u == 0x3E4CCCCDu || u == 0x3F4CCCCDu)) return std::bit_cast<float>(u - 1u);
    return FPU_MUL_S(a, b);
}
'''


class Code:
    """The merged files, and changes to one function of them at a time."""

    def __init__(self, files):
        self.files = files

    def function(self, name):
        """(file, start, end) of a function's body."""
        head = "void " + name + "(uint8_t* rdram, R5900Context* ctx, PS2Runtime *runtime) {"
        for f, text in self.files.items():
            if re.fullmatch(r"g\d+\.cpp", f) and (at := text.find(head)) >= 0:
                return f, at, text.index("\n}\n", at) + 3
        raise ValueError(f"no function {name}: is this the copy with version 1.03 of the English patch?")

    def edit(self, name, changes, helpers):
        f, a, b = self.function(name)
        body = self.files[f][a:b]
        for old, new in changes:
            if body.count(old) != 1:
                raise ValueError(f"{name} is not as expected: {old}")
            body = body.replace(old, new)
        text = self.files[f][:a] + body + self.files[f][b:]
        if helpers not in text:
            at = text.index("\nvoid ")
            text = text[:at] + "\n#include <bit>\n#include <cstring>" + helpers + text[at:]
        self.files[f] = text


def before(line, code):
    return line, code + "\n    " + line


def here(addr):  # a plain instruction's line
    return f"ctx->pc = {addr:#x}u;\n"


def branch(addr):  # a branch's line and the block it opens
    return f"ctx->pc = 0x{addr:X}u;\n    {{\n"


def store(addr, reg, to):
    return f"if ({JP}) WRITE8({to:#x}u, (uint8_t)GPR_U32(ctx, {reg}));"


def after(addr, old, new):  # what an instruction does
    return here(addr) + "    " + old, here(addr) + "    " + new


def serve_both(files):
    code = Code(files)
    # Two-byte characters: a letter from 0xE0 on is a pair too.
    code.edit("ov1_sub_002E84D0_0x2e84d0", [before(here(0x2E84FC), f"""if ({JP}) {{
        SET_GPR_U64(ctx, 1, ((int64_t)GPR_S64(ctx, 6) < (int64_t)(int32_t)256) ? 1 : 0);
        if (GPR_U64(ctx, 3) != 0 || GPR_U64(ctx, 1) == 0) {{ ctx->pc = 0x2E8528u; goto label_2e8528; }}
    }}""")], HELP)

    # The seven stores the translation takes out. A store after a branch happens whether it jumps or not.
    A, C = 0x5AEA38, 0x5AEA40
    code.edit("ov1_sub_00315200_0x315200", [
        before(branch(0x315224), store(0x315228, 4, A)), before(branch(0x3152A8), store(0x3152AC, 2, C)),
        before(branch(0x3152C0), store(0x3152C4, 3, C)), before(branch(0x3152CC), store(0x3152D0, 0, C)),
        before(branch(0x3152DC), store(0x3152E0, 4, C)), before(branch(0x31531C), store(0x315320, 0, C)),
        before(here(0x31532C), store(0x31532C, 4, C))], HELP)

    # How wide a character is after a full stop.
    code.edit("ov1_sub_003597E0_0x3597e0", [before(branch(0x3598F0), f"""if ({JP}) {{
        SET_GPR_S32(ctx, 5, 3);
        if (GPR_U64(ctx, 4) != GPR_U64(ctx, 2)) {{
            SET_GPR_S32(ctx, 2, 0x2E);
            if (GPR_U64(ctx, 4) == 0) {{
                const bool stop = GPR_U64(ctx, 3) == GPR_U64(ctx, 2);
                if (!stop) SET_GPR_S32(ctx, 2, 0x3F);
                if (stop || GPR_U64(ctx, 3) == GPR_U64(ctx, 2)) SET_GPR_S32(ctx, 5, 0xF);
            }}
            ctx->pc = 0x359968u;
            goto label_359968;
        }}
    }}""")], HELP)
    f, a, b = code.function("ov1_sub_003597E0_0x3597e0")
    body = code.files[f][a:b]
    one = "SET_GPR_U64(ctx, 5, GPR_U64(ctx, 0) | (uint64_t)(uint16_t)1);"
    at = body.index(one, body.index(branch(0x3598F0)))
    body = body[:at] + f"SET_GPR_S32(ctx, 5, {JP} ? 3 : 1);" + body[at + len(one):]
    code.files[f] = code.files[f][:a] + body + code.files[f][b:]

    # The call the translation sends through its own code.
    hook = "ctx->pc = 0x4901B0u;\n"
    code.edit("ov2_sub_006B5CF0_0x6b5cf0", [before(hook, f"""if ({JP}) {{
        SET_GPR_U32(ctx, 31, 0x6B5DE0u);
        ctx->pc = 0x6B62C0u;
        if (!runtime->dispatchGuestBranch(rdram, ctx, 0x6B62C0u, 0x6B5DD8u, 0x6B5DE0u, PS2Runtime::GuestBranchKind::DirectCall, "JAL")) return;
        ctx->pc = 0x6B5DE0u;
        goto label_6b5de0;
    }}""")], HELP)

    # Tables the translation moved.
    LUI, ADD = "(int32_t)((uint32_t)73 << 16)", "4294954752"

    for name, lui, add in (("ov4_sub_006CAF40_0x6caf40", 0x6CAFE8, 0x6CAFF4), ("ov4_sub_006CE410_0x6ce410", 0x6CE514, 0x6CE520),
                           ("ov4_sub_0071E170_0x71e170", 0x71E214, 0x71E220)):
        changes = [after(lui, f"SET_GPR_S32(ctx, 2, {LUI});", f"SET_GPR_S32(ctx, 2, (int32_t)((uint32_t)({JP} ? 0x81 : 0x49) << 16));"),
                   after(add, f"SET_GPR_S32(ctx, 2, (int32_t)ADD32(GPR_U32(ctx, 2), {ADD}));",
                         f"SET_GPR_S32(ctx, 2, (int32_t)ADD32(GPR_U32(ctx, 2), {JP} ? 0xFFFFC6B0u : 0xFFFFCF00u));")]
        if lui == 0x6CE514:
            changes.append(after(0x6CE518, "SET_GPR_S32(ctx, 3, (int8_t)FAST_READ8(0x8C0D3Au));",
                                 f"if ({JP}) SET_GPR_ZE32(ctx, 3, (uint8_t)FAST_READ8(0x8C0D3Au)); else SET_GPR_S32(ctx, 3, (int8_t)FAST_READ8(0x8C0D3Au));"))
        code.edit(name, changes, HELP)
    code.edit("ov4_sub_007B1C70_0x7b1c70", [
        after(0x7B2530, f"SET_GPR_S32(ctx, 1, {LUI});", f"SET_GPR_S32(ctx, 1, (int32_t)((uint32_t)({JP} ? 0x81 : 0x49) << 16));"),
        after(0x7B2538, "SET_GPR_S32(ctx, 5, (int32_t)FAST_READ32(0x48CF14u));",
              f"SET_GPR_S32(ctx, 5, (int32_t)({JP} ? FAST_READ32(0x80D704u) : FAST_READ32(0x48CF14u)));")], HELP)

    # Bounces and hit stop (sub_main 0x3C49E0), as on the console.
    HITS = "ov1_sub_003C49E0_0x3c49e0"
    DIV = "{ if (ctx->f[0] == 0.0f) ctx->fcr31 |= 0x100000; /* DZ flag */ ctx->f[%d] = %s; }"
    code.edit(HITS, [after(addr, DIV % (reg, "FPU_DIV_S(ctx->f[1], ctx->f[0])"), f"ctx->f[{reg}] = mhdos_percent(ctx->f[1]);")
                for addr, reg in ((0x3C4F44, 3), (0x3C4F90, 2), (0x3C4FDC, 0), (0x3C5024, 0))] + [
        ("ctx->branch_pc = 0x3C4FE8u;\n        ctx->f[3] = FPU_MUL_S(", "ctx->branch_pc = 0x3C4FE8u;\n        ctx->f[3] = mhdos_mul_percent("),
        (here(0x3C502C) + "    ctx->f[2] = FPU_MUL_S(", here(0x3C502C) + "    ctx->f[2] = mhdos_mul_percent("),
        # 0.45 itself, and the value after it, count as below it.
        (here(0x3C50BC) + "    SET_GPR_U64(ctx, 2, GPR_U64(ctx, 2) | (uint64_t)(uint16_t)26214);",
         here(0x3C50BC) + "    SET_GPR_U64(ctx, 2, GPR_U64(ctx, 2) | (uint64_t)(uint16_t)26215);"),
        (here(0x3C50C8) + "    ctx->fcr31 = (FPU_C_OLT_S(", here(0x3C50C8) + "    ctx->fcr31 = (FPU_C_OLE_S(")], HIT)
