#pragma once

#include <cstdint>
#include <string>

#include "ps2_runtime.h"

namespace mhf::ps2 {

// Runs the game's code as it is in memory, an instruction at a time, where it is not what was recompiled (changed_code.hpp).
// For the runtime it is a function like any other (PS2Runtime::RecompiledFunction): it starts at ctx->pc, goes on until it comes
// to code that can run recompiled, calls whatever it calls through the runtime, and returns as recompiled code does.
void interpret(std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

// One instruction that is not a branch. False: not one there is (an empty place, or data).
bool execute_instruction(std::uint32_t instruction, std::uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

} // namespace mhf::ps2
