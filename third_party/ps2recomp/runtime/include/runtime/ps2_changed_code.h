#pragma once

#include "ps2_runtime.h"

// Code that is not run as it was recompiled, because it is no longer what it was made from (a mod changed it): which it is, and
// what runs it. In a header of its own, for the game's recompiled code not to depend on it.
using Ps2IsChangedCode = bool (*)(uint32_t address);
void ps2SetChangedCode(Ps2IsChangedCode isChanged, PS2Runtime::RecompiledFunction run);

// A function the host replaced (PS2Runtime::replaceFunction) stays the host's.
bool ps2IsReplaced(uint32_t address);
// For the host's function to call the game's: `original`, or what runs the game's code now that it is changed.
void ps2CallOriginal(uint32_t address, PS2Runtime::RecompiledFunction original, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

// What the recompiled code was made from. The game's program gives it (docs/23-mods.md, section 10).
struct Ps2CodeFunction
{
    uint32_t first; // its address
    uint32_t words;
    uint32_t prints[2]; // of its instructions, in each copy the program serves
    bool system;        // of the console's libraries for its devices and its kernel: the runtime does it, whatever it says
};

struct Ps2CodeModule
{
    uint32_t index; // as its header has it; 0: the game's program
    uint32_t first, last;
    const Ps2CodeFunction *functions; // in order, one after another
    size_t count;
};

struct Ps2Code
{
    const Ps2CodeModule *modules = nullptr;
    size_t count = 0;
    // The function a module has recompiled at an address, or nullptr. One can start in the middle of another.
    PS2Runtime::RecompiledFunction (*entry)(uint32_t module, uint32_t address) = nullptr;
};
