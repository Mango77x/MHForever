#pragma once

// Mods that change a game's code, in the format of mhp3reload, Portable 3rd's mod loader (docs/23-mods.md): a version,
// "0.01", then blocks until one of type -1. Written from the format's description; what a block does with the memory is
// the runtime's part (runtime/src/code_mods.hpp). The launcher reads them too, to tell a mod it cannot use.

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace mhf::mhfu {

struct CodeBlock {
    enum class Kind : std::uint8_t {
        Patch, // `bytes` go to `address`
        Main,  // `bytes` are code of the mod's own, for any place that is free; `id` names it
        Hook,  // a jump or call at `address` to `offset` bytes into the main block before it, then `nops` empty instructions
        Init,  // `bytes` are code to run once
    };
    Kind kind{};
    std::uint32_t address{};
    std::uint32_t id{};
    std::uint16_t offset{};
    std::uint8_t opcode{}; // 0x08 j, 0x0C jal: the instruction's top byte
    std::uint8_t nops{};
    bool run{}; // the block's code runs as soon as it is in place
    std::vector<std::uint8_t> bytes;
};

// The blocks of a mod file, or std::nullopt when it is not one. A file to be put over one of the game's (Type="Patch")
// may leave out the version, and the oldest ones are pairs of an address and a length, ended by an address of -1.
[[nodiscard]] std::optional<std::vector<CodeBlock>> read_code_mod(std::span<const std::uint8_t> file);

} // namespace mhf::mhfu
