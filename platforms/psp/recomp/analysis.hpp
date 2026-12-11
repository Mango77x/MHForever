#pragma once

// Function discovery for the function-level recompiler (docs/04-recompiler.md §3).
//
// Model: one C++ function per guest function. Calls (`jal`, `jalr`, link branches) become C++ calls that return to the
// instruction after the delay slot; `jr $ra` becomes `return`. A function's body is everything reachable from its entry
// through branches, intra-function jumps and jump tables. A block reachable from two functions is emitted in both, which
// is harmless because instructions have no identity of their own.

#include "psprecomp/decoder.hpp"
#include "psprecomp/guest_memory.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mhf::psp::recomp {

struct CodeRange {
    std::uint32_t start{};
    std::uint32_t end{}; // exclusive
};

struct ImportStub {
    std::string library;
    std::uint32_t nid{};
    std::uint32_t address{};
};

struct JumpTable {
    std::uint32_t jump_pc{};       // address of the `jr`
    std::uint32_t table_address{};
    std::vector<std::uint32_t> targets;
};

struct Function {
    std::uint32_t entry{};
    std::set<std::uint32_t> instructions; // addresses of every instruction in the body (delay slots included)
    std::set<std::uint32_t> labels;       // block starts: entry, branch targets, call continuations, table targets
    std::map<std::uint32_t, JumpTable> jump_tables;
    std::set<std::uint32_t> tail_jumps;   // `jr`s that leave for another function (a virtual call at the end)
    bool has_unresolved_jump{};           // a `jr` that is none of a return, a recognized table and a tail jump
};

// An instruction the generated code can change while the program runs (region map [patches], docs/04-recompiler.md
// §6): the original and the changed form are both emitted, and the game program switches the named patch on. A Call
// patch instead runs the host hook the game program registers under its name, when there is one.
struct InstructionPatch {
    enum class Kind {
        Immediate, // an ALU instruction with an immediate operand gets `immediate` instead
        Never,     // a conditional branch is never taken (its delay slot runs as it does when not taken)
        Call,      // the host hook registered under the patch's name runs first, then the instruction as it is
        AfterCall, // AOT-only observer after a direct JAL returns with its expected link register
    };
    std::string name;
    Kind kind{Kind::Immediate};
    std::uint16_t immediate{};
    std::uint32_t expected_target{}; // AfterCall: the exact guest destination
};

struct ProgramInput {
    const psprecomp::GuestMemory *memory{};
    std::vector<CodeRange> code;               // executable ranges (import stubs excluded)
    std::vector<CodeRange> data;               // ranges scanned for code pointers
    std::vector<ImportStub> imports;
    std::vector<std::uint32_t> extra_entries;  // entry point, exports, known callbacks, calls from other modules
    // Possible entries reported by other modules (calls into a shared overlay region): promoted like code pointers,
    // only when they do not land inside a known body.
    std::vector<std::uint32_t> weak_entries;
    // Addresses whose functions call a named host hook on entry (games/<id>/regions/<id>/symbols.toml).
    std::map<std::uint32_t, std::string> hooks;
    // Instructions emitted in both forms, by address (only this module's).
    std::map<std::uint32_t, InstructionPatch> patches;
    // Addresses the game may rewrite at run time (region map [guards], only this module's): a function holding one
    // checks it on entry and runs in the interpreter when the word changed.
    std::set<std::uint32_t> guards;
};

struct Analysis {
    std::map<std::uint32_t, Function> functions; // by entry
    std::map<std::uint32_t, std::size_t> import_by_stub;
    std::set<std::uint32_t> external_calls; // call or tail-call targets outside this module's code
    std::set<std::uint32_t> external_pointers; // addresses outside this module's code that its code builds (lui + addiu)
    std::size_t data_pointer_seeds{};
    std::size_t constant_pointer_seeds{};
    std::size_t jump_tables{};
    std::size_t unresolved_jumps{};
};

// `b` and friends: conditional encodings whose condition is always true (no fall-through path).
[[nodiscard]] bool is_unconditional_branch(const psprecomp::DecodedInstruction &d);

[[nodiscard]] bool in_ranges(const std::vector<CodeRange> &ranges, std::uint32_t address) noexcept;

[[nodiscard]] Analysis analyze(const ProgramInput &input);

} // namespace mhf::psp::recomp
