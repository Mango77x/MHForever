#pragma once

#include "recomp_abi.hpp"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace mhf::ctr {

class GuestMemory;

// The recompiled code of a title: the tables 3dsrecomp's generated code exports (recomp_abi.hpp), from a library
// loaded at run time or from tables linked in (tests, and later the release build).
class CodeLibrary {
public:
    struct Tables {
        std::uint32_t abi{};
        std::uint32_t generation{};
        std::uint32_t entry_count{};
        const recomp::Entry* entries{};
        std::uint32_t module_count{};
        const recomp::Module* modules{};
        const recomp::Origins* origins{}; // the executable's first; null when the code predates them
    };

    explicit CodeLibrary(const Tables& tables);
    // Loads a library 3dsrecomp built (.dll, .so or .dylib). Throws std::runtime_error when it cannot be loaded or
    // speaks another version of the interface.
    static CodeLibrary open(const std::filesystem::path& path);

    CodeLibrary(CodeLibrary&& other) noexcept;
    CodeLibrary& operator=(CodeLibrary&&) = delete;
    CodeLibrary(const CodeLibrary&) = delete;
    CodeLibrary& operator=(const CodeLibrary&) = delete;
    ~CodeLibrary();

    [[nodiscard]] const Tables& tables() const noexcept { return tables_; }
    // Whether check() has the metadata needed to invalidate functions whose executable bytes changed.
    [[nodiscard]] bool has_origins() const noexcept { return tables_.origins != nullptr; }
    [[nodiscard]] std::uint32_t function_count() const noexcept { return tables_.origins ? tables_.origins->count : 0; }

    // The code for an address (bit 0 set for Thumb), or null; entries of stale functions are skipped.
    [[nodiscard]] recomp::Code lookup(std::uint32_t address) const {
        const Found& found = found_[(address >> 1) & (kFoundSlots - 1)];
        return found.address == address ? found.code : search(address);
    }

    // Whether any code may start at an address, whatever its instruction set: the interpreter asks after each instruction.
    [[nodiscard]] bool may_start(std::uint32_t address) const {
        const std::uint32_t bit = (address >> 1) - starts_first_;
        return bit < starts_count_ && (starts_[bit >> 6] >> (bit & 63) & 1) != 0;
    }

    // Runs `code` instead of the function at `address` wherever the title reaches it through a register (a virtual
    // call, a pointer to a function), and returns the recompiled function it replaces, or null when there is none.
    // Calls the generated code makes directly still reach the original. For a title's enhancements (games/).
    recomp::Code replace(std::uint32_t address, recomp::Code code);

    // Hashes the executable's code in memory against what each function was made from, and marks the functions
    // whose bytes differ so they never run. Returns how many are stale (0 when the code matches the title exactly).
    std::uint32_t check(const GuestMemory& memory);

private:
    // The code found for addresses lately, each in a slot its address picks: a jump through a register looks its
    // target up, and searching every entry each time costs more than the code it finds.
    static constexpr std::uint32_t kFoundSlots = 1u << 16;
    struct Found {
        std::uint32_t address{0xFFFFFFFF};
        recomp::Code code{};
    };

    [[nodiscard]] recomp::Code search(std::uint32_t address) const;

    void mark_starts();

    [[nodiscard]] bool dropped(std::uint32_t entry) const; // whether check() found its bytes changed
    std::vector<std::uint32_t> dropped_;                     // of the entries that name no function
    std::vector<std::pair<std::uint32_t, recomp::Code>> replaced_;
    // A bit for each halfword from the first entry to the last, set where recompiled code starts.
    std::vector<std::uint64_t> starts_;
    std::uint32_t starts_first_{};
    std::uint32_t starts_count_{};
    Tables tables_;
    void* handle_{}; // the loaded library, when there is one
    mutable std::vector<Found> found_ = std::vector<Found>(kFoundSlots);
};

} // namespace mhf::ctr
