#pragma once

// Putting a function of ours in front of one of the game's. The recompiled code finds its functions in a table, by address.

#include "ps2_runtime.h"

#include <cstdint>
#include <cstring>

namespace mhf::mhdos {

template <std::uint32_t Address>
struct Hook {
    static inline PS2Runtime::RecompiledFunction original = nullptr; // the game's
    static void install(PS2Runtime& runtime, PS2Runtime::RecompiledFunction fn) {
        original = g_ps2RecompiledFunctionTable[(Address - g_ps2RecompiledFunctionTableBase) / 4];
        runtime.replaceFunction(Address, fn);
    }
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
