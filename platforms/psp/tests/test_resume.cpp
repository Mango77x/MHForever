// A non-local return (longjmp) into a long recompiled function: abi::resume, on synthetic code.
#include "mhf/psp/resume.hpp"
#include "mhf/psp/runtime.hpp"
#include "check.hpp"

#include <array>

using mhf::psp::Context;
using mhf::psp::Runtime;

int main() {
    Runtime rt{{}};
    auto &mem = rt.memory();
    constexpr std::uint32_t kAfterCall = 0x08900010u, kCaller = 0x08900100u, kStack = 0x09F00000u;
    // What the function does after the call: restore $ra, release its 16 bytes of stack and return 7.
    const std::array<std::uint32_t, 5> code{0x8FBF000Cu,  // lw $ra, 12($sp)
                                            0x24020007u,  // addiu $v0, $zero, 7
                                            0x27BD0010u,  // addiu $sp, $sp, 16
                                            0x03E00008u,  // jr $ra
                                            0x00000000u}; // nop
    for (std::uint32_t i = 0; i < code.size(); ++i) mem.store32(kAfterCall + i * 4u, code[i]);
    mem.store32(kStack - 16u + 12u, kCaller);
    static constexpr std::uint32_t kContinuations[] = {0x08900008u, kAfterCall, 0x08900040u};

    Context ctx{};
    ctx.gpr[29] = kStack - 16u;
    ctx.gpr[31] = kAfterCall;
    mhf::psp::abi::resume(rt, ctx, kContinuations, kCaller, kStack);
    MHF_CHECK(ctx.gpr[2] == 7u);
    MHF_CHECK(ctx.gpr[29] == kStack);
    MHF_CHECK(ctx.gpr[31] == kCaller);

    // A return for a frame further out: nothing runs here.
    Context outer{};
    outer.gpr[29] = kStack + 64u;
    outer.gpr[31] = 0x08900200u;
    mhf::psp::abi::resume(rt, outer, kContinuations, kCaller, kStack);
    MHF_CHECK(outer.gpr[2] == 0u);
    MHF_CHECK(outer.gpr[31] == 0x08900200u);
    return mhf::test::finish("test_resume");
}
