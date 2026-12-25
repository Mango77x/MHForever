// Synthetic Allegrex instructions only; no game executable or region map needed.

#include "analysis.hpp"
#include "check.hpp"

#include <cstdint>
#include <initializer_list>

namespace {

constexpr std::uint32_t base = psprecomp::GuestMemory::kPhysicalBase;
constexpr std::uint32_t target = base + 0x100u;
// Far enough that an immediate with bit 15 set (0x8000) lands on it.
constexpr std::uint32_t far_target = base + 0x8000u;
constexpr std::uint32_t jr_ra = 0x03E00008u;

constexpr std::uint32_t lui(std::uint32_t rt, std::uint32_t imm) {
    return 0x3C000000u | (rt << 16u) | imm;
}

constexpr std::uint32_t ori(std::uint32_t rt, std::uint32_t rs, std::uint32_t imm) {
    return 0x34000000u | (rs << 21u) | (rt << 16u) | imm;
}

constexpr std::uint32_t addiu(std::uint32_t rt, std::uint32_t rs, std::uint32_t imm) {
    return 0x24000000u | (rs << 21u) | (rt << 16u) | imm;
}

mhf::psp::recomp::Analysis discover(std::initializer_list<std::uint32_t> words,
                                    std::uint32_t pointee) {
    psprecomp::GuestMemory memory(32u * 1024u * 1024u); // the constructor only accepts 32 or 64 MiB
    std::uint32_t pc = base;
    for (const auto word : words) {
        memory.store32(pc, word);
        pc += 4u;
    }
    memory.store32(pointee, jr_ra);
    memory.store32(pointee + 4u, 0u);

    mhf::psp::recomp::ProgramInput input;
    input.memory = &memory;
    input.code = {{base, pointee + 8u}};
    input.extra_entries = {base};
    return mhf::psp::recomp::analyze(input);
}

void expect_pointer(std::initializer_list<std::uint32_t> words, bool expected,
                    std::uint32_t pointee = target) {
    const auto result = discover(words, pointee);
    MHF_CHECK(result.functions.contains(base));
    MHF_CHECK(result.functions.contains(pointee) == expected);
    MHF_CHECK(result.constant_pointer_seeds == (expected ? 1u : 0u));
}

} // namespace

int main() {
    // Both normal LUI pairs and a pair completed in a delay slot still work.
    expect_pointer({lui(8u, 0x0800u), ori(9u, 8u, 0x100u), jr_ra, 0u}, true);
    expect_pointer({lui(8u, 0x0800u), addiu(8u, 8u, 0x100u), jr_ra, 0u}, true);
    expect_pointer({lui(8u, 0x0800u), jr_ra, addiu(9u, 8u, 0x100u)}, true);
    // Completing a pair into another register does not overwrite the LUI source.
    expect_pointer({lui(8u, 0x0800u), ori(9u, 8u, 0x8000u),
                    addiu(10u, 8u, 0x100u), jr_ra, 0u}, true);

    // A linear scan must retain candidates across alternative branch paths.
    // beq a0, zero, +4 branches to the second addiu; the fallthrough returns.
    constexpr std::uint32_t branch = 0x10800004u;
    expect_pointer({lui(8u, 0x0800u), branch, 0u,
                    addiu(8u, 8u, 0x200u), jr_ra, 0u,
                    addiu(8u, 8u, 0x100u), jr_ra, 0u}, true);
    expect_pointer({lui(8u, 0x0800u), branch, 0u,
                    ori(8u, 8u, 0x200u), jr_ra, 0u,
                    ori(8u, 8u, 0x100u), jr_ra, 0u}, true);
    // LUI cannot change $zero.
    expect_pointer({lui(0u, 0x0800u), ori(9u, 0u, 0x100u), jr_ra, 0u}, false);

    // Neither can ORI or ADDIU: a pair completed into $zero builds nothing.
    expect_pointer({lui(8u, 0x0800u), ori(0u, 8u, 0x100u), jr_ra, 0u}, false);
    expect_pointer({lui(8u, 0x0800u), addiu(0u, 8u, 0x100u), jr_ra, 0u}, false);

    // ADDIU sign-extends its immediate: 0x08010000 + 0xFFFF8000 = 0x08008000
    // (zero extension would give 0x08018000).
    expect_pointer({lui(8u, 0x0801u), addiu(9u, 8u, 0x8000u), jr_ra, 0u}, true, far_target);
    // ORI zero-extends its immediate: 0x08000000 | 0x00008000 = 0x08008000
    // (sign extension would give 0xFFFF8000).
    expect_pointer({lui(8u, 0x0800u), ori(9u, 8u, 0x8000u), jr_ra, 0u}, true, far_target);

    // A jump through a register nobody can follow counts; `jr $zero` is data read as code and does not.
    constexpr std::uint32_t jr_t0 = 0x01000008u, jr_zero = 0x00000008u;
    MHF_CHECK(discover({jr_t0, 0u}, target).unresolved_jumps == 1u);
    MHF_CHECK(discover({jr_zero, 0u}, target).unresolved_jumps == 0u);

    // A jump through a register at the end of a function is a call: the stack frame is gone (also in the delay slot), or
    // the target comes from an object's table of virtual functions.
    constexpr std::uint32_t release = addiu(29u, 29u, 16u), take = addiu(29u, 29u, 0xFFF0u);
    constexpr std::uint32_t lw_v0_a0 = 0x8C820000u, lw_t0_v0 = 0x8C480008u, lw_t0_a0 = 0x8C880008u;
    MHF_CHECK(discover({0u, release, jr_t0, 0u}, target).unresolved_jumps == 0u);
    MHF_CHECK(discover({jr_t0, release}, target).unresolved_jumps == 0u);
    MHF_CHECK(discover({0u, lw_v0_a0, lw_t0_v0, jr_t0, 0u}, target).unresolved_jumps == 0u);
    MHF_CHECK(discover({0u, lw_t0_a0, jr_t0, 0u}, target).unresolved_jumps == 1u);
    // Only the run the jump ends counts: past a branch is another one.
    MHF_CHECK(discover({release, branch, 0u, jr_t0, 0u, jr_ra, 0u}, target).unresolved_jumps == 1u);

    // A jump to a stack-frame prologue is a call to another function; to anything else, a place in the same one.
    constexpr std::uint32_t j_16 = 0x08000000u | ((base + 16u) >> 2u);
    const auto called = discover({j_16, 0u, jr_ra, 0u, take, jr_ra, release}, target);
    MHF_CHECK(called.functions.contains(base + 16u));
    const auto inside = discover({j_16, 0u, jr_ra, 0u, lw_v0_a0, jr_ra, 0u}, target);
    MHF_CHECK(!inside.functions.contains(base + 16u));
    MHF_CHECK(inside.functions.at(base).instructions.contains(base + 16u));


    // A switch in a loop whose table address was built before the loop, in a callee-saved register: the cases are places
    // in the function, not functions (Portable 3rd HD Ver.'s file loader, which called itself once per file otherwise).
    {
        constexpr std::uint32_t table = base + 0x800u;
        const auto hoisted = [&](std::uint32_t between) {
            psprecomp::GuestMemory memory(32u * 1024u * 1024u);
            const std::uint32_t words[] = {
                addiu(29u, 29u, 0xFFF0u), lui(30u, 0x0800u), 0u, between, // the prologue; $fp = the table's high half
                0x2CA30002u,                                              // loop (+0x10): sltiu $v1, $a1, 2
                0x10600009u, 0u,                                          // beqz $v1, end (+0x3C)
                0x00051080u, addiu(3u, 30u, 0x800u), 0x00431021u,         // sll $v0, $a1, 2; $v1 = table; addu
                0x8C440000u, 0x00800008u, 0u,                             // lw $a0, 0($v0); jr $a0
                0x1000FFF6u, 0u,                                          // case 0 (+0x34): b loop
                0x8FBE0000u, jr_ra, 0u,                                   // end (+0x3C): lw $fp, 0($sp); jr $ra
                0x1000FFF1u, 0u,                                          // case 1 (+0x48): b loop
            };
            std::uint32_t pc = base;
            for (const auto word : words) {
                memory.store32(pc, word);
                pc += 4u;
            }
            memory.store32(table, base + 0x34u);
            memory.store32(table + 4u, base + 0x48u);
            mhf::psp::recomp::ProgramInput input;
            input.memory = &memory;
            input.code = {{base, pc}};
            input.data = {{table, table + 8u}};
            input.extra_entries = {base};
            return mhf::psp::recomp::analyze(input);
        };
        const auto found = hoisted(0u);
        MHF_CHECK(found.jump_tables == 1u);
        MHF_CHECK(found.unresolved_jumps == 0u);
        MHF_CHECK(found.functions.size() == 1u);
        MHF_CHECK(found.functions.at(base).labels.contains(base + 0x48u));
        // A register that something else writes is no constant.
        MHF_CHECK(hoisted(addiu(30u, 4u, 0u)).jump_tables == 0u);
    }
    return mhf::test::finish("recomp_analysis");
}
