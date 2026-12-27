#pragma once

#include <cstdint>
#include <vector>

#include "ps2_runtime.h"
#include "runtime/ps2_changed_code.h"
#include "pnach.hpp"

namespace mhf::ps2 {

// Mods that change the game's code (docs/23-mods.md, section 10). The recompiled code is that of the copy as it is, so from here
// on every function is compared, the first time it is called after its module is loaded, with what it was made from. One that
// is not the same any more runs from memory (interpreter.hpp), and so does code where the game had none.
// Before the game starts, with its program in memory. `code` stays as it is while the game runs.
void watch_code(PS2Runtime& runtime, const Ps2Code& code, std::vector<PatchGroup> patches);

// The patches for each frame. On the game's thread.
void patch_frame();

// Whether the game's code at an address runs from memory. On the game's thread.
[[nodiscard]] bool runs_from_memory(std::uint32_t address);
// The same for the code around one that does, without looking for changes: quick, for each instruction.
[[nodiscard]] bool known_changed(std::uint32_t address);

} // namespace mhf::ps2
