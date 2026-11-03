#pragma once

#include "recomp_abi.hpp"

#include <cstdint>
#include <filesystem>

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
    [[nodiscard]] std::uint32_t function_count() const noexcept { return tables_.origins ? tables_.origins->count : 0; }

    // The code for an address (bit 0 set for Thumb), or null; entries of stale functions are skipped.
    [[nodiscard]] recomp::Code lookup(std::uint32_t address) const;

    // Hashes the executable's code in memory against what each function was made from, and marks the functions
    // whose bytes differ so they never run. Returns how many are stale (0 when the code matches the title exactly).
    std::uint32_t check(const GuestMemory& memory);

private:
    Tables tables_;
    void* handle_{}; // the loaded library, when there is one
};

} // namespace mhf::ctr
