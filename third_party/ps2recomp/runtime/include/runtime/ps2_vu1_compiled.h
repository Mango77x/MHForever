#ifndef PS2_VU1_COMPILED_H
#define PS2_VU1_COMPILED_H

#include "runtime/ps2_vu1.h"

#include <cstddef>
#include <cstdint>

// VU1 microprograms translated to C++ ahead of time (games/mhdos/tools/vu1_programs.py writes the table).
// A program is used only while VU1 code memory holds exactly the bytes it was made from.
struct Vu1CompiledContext
{
    VU1State *state;
    uint8_t *mem; // 16 KB of VU1 data memory
    void (*kick)(Vu1CompiledContext &context, uint32_t qwordAddress);
    void *user;
};

struct Vu1CompiledProgram
{
    uint32_t pc;               // entry point (byte address)
    uint32_t rangeCount;       // code ranges the program is made of
    const uint16_t *ranges;    // {byte address, byte count} pairs
    const uint8_t *code;       // the ranges' bytes, one after another
    bool (*run)(Vu1CompiledContext &context); // false: carry on in the interpreter from state->pc
};

void ps2RegisterVu1Programs(const Vu1CompiledProgram *programs, size_t count);
bool ps2RunVu1Compiled(VU1State &state, const uint8_t *code, uint8_t *data, uint64_t codeGeneration,
                       GS *gs, PS2Memory *memory, bool &needsInterpreter);

#endif
