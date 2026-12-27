#pragma once

#include "recomp_abi.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace mhf::ctr {

class CodeLibrary;
class GuestMemory;

// Runs the guest's code one instruction at a time where there is no recompiled code for it: functions only reached
// through pointers that 3dsrecomp's analysis did not find, and the rare instructions the generated code hands back
// (docs/15-mh4u-plan.md, M2). The ARM11's instruction sets as compilers use them: ARM and Thumb of ARMv6K, and VFPv2.
// It works on the same Context the recompiled code does.
class Interpreter {
public:
    enum class Result {
        Ok,        // the instruction ran; r15 is the next one
        Svc,       // an svc: its number is in `svc`, r15 points after it
        Undefined, // an instruction the interpreter does not know; r15 is left at it
    };

    explicit Interpreter(GuestMemory& memory) : memory_(memory) {}

    // Runs the instruction at ctx.r[15] (Thumb when ctx.thumb). Memory faults throw GuestFault, with r15 at the
    // instruction.
    Result step(recomp::Context& ctx);
    // Runs a given instruction as if it were at `address`: what the recompiled code's interpret callback asks.
    Result execute(recomp::Context& ctx, std::uint32_t address, std::uint32_t opcode, bool thumb);

    // Runs from ctx.r[15] until recompiled code starts there, an instruction does not end with Ok, or `most` ran; `ran` is
    // how many did. For a mod's code and the functions it changes, which run here for good: what an ARM instruction does
    // is worked out once and kept, with the instruction itself, so code that is written over is seen.
    Result run(recomp::Context& ctx, const CodeLibrary& code, std::uint32_t most, std::uint32_t& ran);

    // An ARM instruction ready to run (interpreter_run.cpp).
    struct Ready {
        using Run = Result (*)(Interpreter&, recomp::Context&, const Ready&);
        std::uint32_t address{0xFFFFFFFF};
        std::uint32_t opcode{};
        Run run{};
        std::uint8_t condition{}, d{}, n{}, m{};
        std::uint32_t value{}; // an immediate operand, an offset, a shift's amount or where a branch goes
    };

    std::uint32_t svc{};
    // The instruction that stopped the last step with Undefined, for the message that names it.
    std::uint32_t undefined_opcode{};

private:
    friend struct Handlers;
    void prepare(Ready& ready, std::uint32_t address, std::uint32_t opcode);
    Result arm(recomp::Context& c, std::uint32_t op, std::uint32_t pc);
    Result thumb(recomp::Context& c, std::uint16_t op, std::uint32_t pc);
    Result vfp(recomp::Context& c, std::uint32_t op);

    GuestMemory& memory_;
    std::vector<Ready> ready_; // each in the slot its address picks; empty until run() is used
};

} // namespace mhf::ctr
