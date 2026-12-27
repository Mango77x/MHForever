#pragma once

// Putting a function of ours in front of one of the game's. The recompiled code finds its functions in a table, by address.

#include "ps2_runtime.h"
#include "runtime/ps2_changed_code.h"

#include <cstdint>
#include <cstring>

namespace mhf::mhdos {

template <std::uint32_t Address>
struct Hook {
    // The game's, or a mod's version of it.
    static void original(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) { ps2CallOriginal(Address, recompiled, rdram, ctx, runtime); }
    static void install(PS2Runtime& runtime, PS2Runtime::RecompiledFunction fn) {
        recompiled = g_ps2RecompiledFunctionTable[(Address - g_ps2RecompiledFunctionTableBase) / 4];
        runtime.replaceFunction(Address, fn);
    }

private:
    static inline PS2Runtime::RecompiledFunction recompiled = nullptr;
};

inline std::uint32_t read32(const std::uint8_t* rdram, std::uint32_t a) {
    std::uint32_t v;
    std::memcpy(&v, rdram + (a & 0x1FFFFFFu), 4);
    return v;
}
inline void write32(std::uint8_t* rdram, std::uint32_t a, std::uint32_t v) { std::memcpy(rdram + (a & 0x1FFFFFFu), &v, 4); }
inline float read_float(const std::uint8_t* rdram, std::uint32_t a) {
    float v;
    std::memcpy(&v, rdram + (a & 0x1FFFFFFu), 4);
    return v;
}
inline void write_float(std::uint8_t* rdram, std::uint32_t a, float v) { std::memcpy(rdram + (a & 0x1FFFFFFu), &v, 4); }

} // namespace mhf::mhdos
