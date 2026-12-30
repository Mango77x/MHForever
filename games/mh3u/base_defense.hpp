#pragma once

#include "addresses.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace mhf::mh3u {

// The two displayed totals and the effective-defense recomputation add the same base to equipment.
// Both cartridges, Europe's and North America's, have it at the same places. This changes only the scalar immediate, before Process loads the executable and CodeLibrary checks it.
class BaseDefense {
public:
    static constexpr std::uint32_t kBase = 0x00100000;
    static constexpr std::uint32_t kDisplayPrimary = 0x008ec7b8, kDisplaySecondary = 0x008ecb30, kEffective = 0x008f2fc0;
    static constexpr std::array<std::uint32_t, 3> kSites{kDisplayPrimary, kDisplaySecondary, kEffective};
    static constexpr std::uint32_t kOriginal = 0xe2800032, kReplacement = 0xe2800001; // add r0, r0, #50 / #1

    // No flag means no validation and no changes. A requested but unsupported executable fails explicitly;
    // validate every site before writing any, so conflicting code mods cannot leave a partial change.
    static bool apply(std::vector<std::uint8_t>& code, std::uint64_t program_id, std::uint32_t text_size, bool enabled) {
        if (!enabled) return false;
        if (addresses_for(program_id, text_size) == nullptr) {
            throw std::runtime_error("--mh3u-no-defense-bonus: only the executables of the MH3U cartridges, Europe's and North America's (text size 0x9ff5d0), are supported");
        }
        if (code.size() < text_size) throw std::runtime_error("--mh3u-no-defense-bonus: executable is truncated");
        for (const auto at : kSites) {
            std::uint32_t word = 0;
            const std::size_t offset = at - kBase;
            if (offset > code.size() || code.size() - offset < 4) {
                throw std::runtime_error("--mh3u-no-defense-bonus: defense instruction is outside the executable");
            }
            std::memcpy(&word, &code[offset], 4);
            if (word != kOriginal) {
                throw std::runtime_error("--mh3u-no-defense-bonus: defense instructions differ from the cartridge's (unsupported version or conflicting code mod)");
            }
        }
        for (const auto at : kSites) std::memcpy(&code[at - kBase], &kReplacement, 4);
        return true;
    }
};

} // namespace mhf::mh3u
