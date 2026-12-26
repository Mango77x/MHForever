#pragma once

// Mods that change the game's code (docs/23-mods.md). The game's functions are compiled ahead of time, so a changed word
// in guest memory would do nothing by itself: every recompiled function asks on entry whether a mod changed it, and a
// changed one runs in the interpreter (abi::run_changed). Nothing here exists, and nothing is asked, without a mod.

#include "code_mod.hpp"

#include "mhf/psp/runtime.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace mhf::psp {

class CodeMods {
public:
    explicit CodeMods(Runtime &rt);

    // Puts a mod's blocks in memory, before the game starts. Code it runs by itself waits for start().
    void add(const std::vector<mhf::mhfu::CodeBlock> &blocks);
    // Blocks for the overlay with this id, put in each time the game loads it.
    void add_to_overlay(std::int32_t overlay, std::vector<mhf::mhfu::CodeBlock> blocks);
    // The overlay's own code, when a mod replaces its whole file: what is different from it is changed code.
    void replace_overlay(std::int32_t overlay, std::uint32_t load_address, std::vector<std::uint8_t> original);

    // Runs the code mods asked to run: on the game's thread, once its imports work.
    void start(Context &ctx);
    // The game loaded an overlay and has not run any of it.
    void overlay_loaded(const Program &overlay, Context *ctx);
    // Interpreted code, a mod's among it, wrote to memory.
    void written(std::uint32_t address, std::uint32_t size);

    [[nodiscard]] bool changed(std::uint32_t function) const noexcept {
        const std::uint32_t word = (function - kFirst) >> 2u;
        return (word >> 3u) < bits_.size() && ((bits_[word >> 3u] >> (word & 7u)) & 1u) != 0;
    }

private:
    static constexpr std::uint32_t kFirst = 0x08800000u;

    struct Overlay {
        std::vector<mhf::mhfu::CodeBlock> blocks;
        std::uint32_t load_address{};
        std::vector<std::uint8_t> original;
        std::map<std::size_t, std::uint32_t> once;
    };

    // `once`: where each block that only runs was put the last time, for those placed again and again.
    void place(const std::vector<mhf::mhfu::CodeBlock> &blocks, std::map<std::size_t, std::uint32_t> *once = nullptr);
    void run(Context &ctx, std::uint32_t address);
    void set(std::uint32_t function, bool on);

    Runtime &rt_;
    std::vector<std::uint8_t> bits_;            // one for each word of memory: the function that starts there changed
    std::map<std::uint32_t, std::uint32_t> ids_; // where each main block is, by its id
    std::vector<std::uint32_t> to_run_;
    std::map<std::int32_t, Overlay> overlays_;
};

} // namespace mhf::psp
