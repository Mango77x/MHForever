#include "analysis.hpp"

#include "instruction_emitter.hpp"
#include "psprecomp/decoder.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <deque>
#include <optional>

namespace mhf::psp::recomp {

using psprecomp::DecodedInstruction;
using psprecomp::OpcodeKind;

bool in_ranges(const std::vector<CodeRange> &ranges, std::uint32_t address) noexcept {
    return std::any_of(ranges.begin(), ranges.end(),
                       [address](const CodeRange &r) { return address >= r.start && address < r.end; });
}

namespace {

constexpr std::size_t kJumpTableWindow = 24; // instructions scanned before a `jr` for the table pattern
constexpr std::size_t kMaxJumpTableEntries = 1024;

bool is_conditional_branch(OpcodeKind kind) {
    switch (kind) {
    case OpcodeKind::Beq: case OpcodeKind::Bne: case OpcodeKind::Beql: case OpcodeKind::Bnel:
    case OpcodeKind::Blez: case OpcodeKind::Bgtz: case OpcodeKind::Blezl: case OpcodeKind::Bgtzl:
    case OpcodeKind::Bltz: case OpcodeKind::Bgez: case OpcodeKind::Bltzl: case OpcodeKind::Bgezl:
    case OpcodeKind::Bc1f: case OpcodeKind::Bc1t: case OpcodeKind::Bc1fl: case OpcodeKind::Bc1tl:
    case OpcodeKind::Bvf: case OpcodeKind::Bvt: case OpcodeKind::Bvfl: case OpcodeKind::Bvtl:
        return true;
    default:
        return false;
    }
}

} // namespace

bool is_unconditional_branch(const psprecomp::DecodedInstruction &d) {
    switch (d.kind) {
    case OpcodeKind::Beq: case OpcodeKind::Beql: return d.rs == d.rt;
    case OpcodeKind::Bgez: case OpcodeKind::Bgezl: case OpcodeKind::Blez: case OpcodeKind::Blezl: return d.rs == 0u;
    default: return false;
    }
}

namespace {

bool is_link_branch(OpcodeKind kind) {
    return kind == OpcodeKind::Bltzal || kind == OpcodeKind::Bgezal || kind == OpcodeKind::Bltzall ||
           kind == OpcodeKind::Bgezall;
}

std::uint32_t branch_target(const DecodedInstruction &d, std::uint32_t pc) {
    return pc + 4u + static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate) * 4);
}

std::uint32_t jump_target(const DecodedInstruction &d, std::uint32_t pc) {
    return ((pc + 4u) & 0xF0000000u) | (d.target << 2u);
}

// Register that an instruction writes (0 when none or not a GPR write we track).
std::uint32_t written_gpr(const DecodedInstruction &d) {
    switch (d.kind) {
    case OpcodeKind::Addiu: case OpcodeKind::Slti: case OpcodeKind::Sltiu: case OpcodeKind::Andi:
    case OpcodeKind::Ori: case OpcodeKind::Xori: case OpcodeKind::Lui: case OpcodeKind::Lw: case OpcodeKind::Lh:
    case OpcodeKind::Lhu: case OpcodeKind::Lb: case OpcodeKind::Lbu: case OpcodeKind::Lwl: case OpcodeKind::Lwr:
    case OpcodeKind::Ext: case OpcodeKind::Ins: case OpcodeKind::Mfc1: case OpcodeKind::Cfc1: case OpcodeKind::Mfv:
        return d.rt;
    case OpcodeKind::Jal: case OpcodeKind::Bltzal: case OpcodeKind::Bgezal: case OpcodeKind::Bltzall:
    case OpcodeKind::Bgezall:
        return 31u;
    case OpcodeKind::Jalr:
        return d.rd == 0u ? 31u : d.rd;
    default:
        break;
    }
    // R-type ALU writes rd.
    switch (d.kind) {
    case OpcodeKind::Add: case OpcodeKind::Addu: case OpcodeKind::Sub: case OpcodeKind::Subu: case OpcodeKind::And:
    case OpcodeKind::Or: case OpcodeKind::Xor: case OpcodeKind::Nor: case OpcodeKind::Slt: case OpcodeKind::Sltu:
    case OpcodeKind::Max: case OpcodeKind::Min: case OpcodeKind::Movz: case OpcodeKind::Movn: case OpcodeKind::Sll:
    case OpcodeKind::Srl: case OpcodeKind::Sra: case OpcodeKind::Rotr: case OpcodeKind::Sllv: case OpcodeKind::Srlv:
    case OpcodeKind::Srav: case OpcodeKind::Rotrv: case OpcodeKind::Clz: case OpcodeKind::Clo: case OpcodeKind::Seb:
    case OpcodeKind::Seh: case OpcodeKind::Bitrev: case OpcodeKind::Wsbh: case OpcodeKind::Wsbw: case OpcodeKind::Mfhi:
    case OpcodeKind::Mflo:
        return d.rd;
    default:
        return 0u;
    }
}

// Tiny forward constant tracker over a straight run of instructions.
struct RegisterValue {
    bool known{};
    std::uint32_t value{};
    bool indexed{};        // value = known constant + some runtime index
    bool table_load{};     // register holds a word loaded from [value]
};

class Explorer {
public:
    explicit Explorer(const ProgramInput &input) : input_(input) {}

    [[nodiscard]] bool is_code(std::uint32_t address) const {
        return (address & 3u) == 0u && in_ranges(input_.code, address);
    }
    [[nodiscard]] bool is_import(std::uint32_t address) const { return imports_.contains(address); }

    void set_imports(const std::map<std::uint32_t, std::size_t> &imports) { imports_ = imports; }

    // Takes a stack frame (addiu $sp, $sp, -N): the start of a function, never a place inside one.
    [[nodiscard]] bool is_prologue(std::uint32_t address) const {
        return is_code(address) && (input_.memory->load32(address) & 0xFFFF8000u) == 0x27BD8000u;
    }

    // A plausible function start: the first word is not zero and the first instructions decode.
    [[nodiscard]] bool looks_like_code(std::uint32_t address) const {
        if (!is_code(address) || input_.memory->load32(address) == 0) {
            return false;
        }
        for (std::uint32_t i = 0; i < 4 && is_code(address + i * 4u); ++i) {
            if (decode(address + i * 4u).kind == OpcodeKind::Unsupported) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] DecodedInstruction decode(std::uint32_t address) const {
        return psprecomp::decode_allegrex(input_.memory->load32(address));
    }

    // The constant a callee-saved register holds all through the function, if there is one. Compilers build a switch's
    // table address once, before the loop the switch is in, and keep it in $s0-$s7 or $fp: far from the jump, or on the
    // other side of a branch. Every write of the register between the entry and the jump has to build that one constant;
    // the reload from the stack at the end of the function does not count.
    [[nodiscard]] std::optional<std::uint32_t> function_constant(std::uint32_t reg, std::uint32_t function_entry,
                                                                 std::uint32_t jump_pc) const {
        if ((reg < 16u || reg > 23u) && reg != 30u) return std::nullopt;
        if (jump_pc < function_entry || jump_pc - function_entry > 0x40000u) return std::nullopt;
        std::optional<std::uint32_t> value;
        for (std::uint32_t pc = function_entry; pc < jump_pc; pc += 4u) {
            if (!is_code(pc)) return std::nullopt;
            const auto d = decode(pc);
            if (written_gpr(d) != reg || (d.kind == OpcodeKind::Lw && d.rs == 29u)) continue;
            if (d.kind == OpcodeKind::Lui && !value) {
                value = static_cast<std::uint32_t>(static_cast<std::uint16_t>(d.immediate)) << 16u;
            } else if (d.kind == OpcodeKind::Addiu && d.rs == reg && value && (*value & 0xFFFFu) == 0u) {
                *value += static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate));
            } else {
                return std::nullopt;
            }
        }
        return value;
    }

    // Recognizes `lui/addiu/addu/lw/jr` (and close variants) ending at `jump_pc` and reads the table.
    [[nodiscard]] std::optional<JumpTable> find_jump_table(std::uint32_t jump_pc, std::uint32_t function_entry) const {
        const auto jr = decode(jump_pc);
        std::uint32_t start = jump_pc;
        for (std::size_t i = 0; i < kJumpTableWindow && start > function_entry && is_code(start - 4u); ++i) {
            start -= 4u;
        }
        std::array<RegisterValue, 32> regs{};
        std::array<bool, 32> fixed{}; // already known for the whole function: the run below does not build them again
        for (std::uint32_t r = 16u; r <= 30u; ++r) {
            if (const auto value = function_constant(r, function_entry, jump_pc)) {
                regs[r] = {true, *value, false, false};
                fixed[r] = true;
            }
        }
        std::optional<std::uint32_t> bound;
        for (std::uint32_t pc = start; pc < jump_pc; pc += 4u) {
            const auto d = decode(pc);
            const auto &rs = regs[d.rs];
            const auto &rt = regs[d.rt];
            RegisterValue result{};
            std::uint32_t dest = written_gpr(d);
            switch (d.kind) {
            case OpcodeKind::Lui:
                result = {true, static_cast<std::uint32_t>(static_cast<std::uint16_t>(d.immediate)) << 16u, false, false};
                break;
            case OpcodeKind::Addiu:
                if (rs.known && !rs.table_load) {
                    result = {true, rs.value + static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate)),
                              rs.indexed, false};
                }
                break;
            case OpcodeKind::Ori:
                if (rs.known && !rs.indexed && !rs.table_load) {
                    result = {true, rs.value | static_cast<std::uint16_t>(d.immediate), false, false};
                }
                break;
            case OpcodeKind::Addu: {
                const bool s_const = rs.known && !rs.indexed && !rs.table_load;
                const bool t_const = rt.known && !rt.indexed && !rt.table_load;
                if (s_const != t_const) {
                    result = {true, s_const ? rs.value : rt.value, true, false};
                }
                break;
            }
            case OpcodeKind::Lw:
                if (rs.known && !rs.table_load) {
                    result = {true, rs.value + static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate)),
                              rs.indexed, true};
                }
                break;
            case OpcodeKind::Sltiu:
                bound = static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate));
                break;
            default:
                break;
            }
            if (dest != 0u && !fixed[dest]) {
                regs[dest] = result;
            }
        }
        const auto &target = regs[jr.rs];
        if (!target.known || !target.table_load || !target.indexed) {
            return std::nullopt;
        }
        JumpTable table;
        table.jump_pc = jump_pc;
        table.table_address = target.value;
        const std::uint32_t limit = bound && *bound > 0u && *bound <= kMaxJumpTableEntries
                                        ? *bound
                                        : static_cast<std::uint32_t>(kMaxJumpTableEntries);
        for (std::uint32_t i = 0; i < limit; ++i) {
            const std::uint32_t entry_address = table.table_address + i * 4u;
            if (!input_.memory->contains(entry_address, 4u)) {
                break;
            }
            const std::uint32_t entry = input_.memory->load32(entry_address);
            if (!is_code(entry)) {
                break;
            }
            // Without a bound, stop at entries that leave the function's neighbourhood.
            if (!bound && (entry < function_entry || entry - function_entry > 0x40000u)) {
                break;
            }
            table.targets.push_back(entry);
        }
        if (table.targets.empty()) {
            return std::nullopt;
        }
        return table;
    }

    // Whether the computed jump at `jump_pc` leaves the function, as a call through a pointer does at the end of one:
    // the straight run before it gives the function's stack back, or the target is a word of a table that was itself
    // loaded from memory (an object's virtual functions). A switch does neither.
    [[nodiscard]] bool is_tail_jump(std::uint32_t jump_pc) const {
        const auto releases_stack = [](const DecodedInstruction &d) {
            return d.kind == OpcodeKind::Addiu && d.rs == 29u && d.rt == 29u && d.immediate > 0;
        };
        std::uint32_t wanted = decode(jump_pc).rs; // the register whose last write is looked for
        int loads = 0;                             // how many loads from memory the target has come through so far
        if (is_code(jump_pc + 4u) && releases_stack(decode(jump_pc + 4u))) return true;
        for (std::uint32_t i = 1; i <= kJumpTableWindow * 2u; ++i) {
            const std::uint32_t pc = jump_pc - i * 4u;
            // Past a branch or a jump (and its delay slot) is another run.
            if (!is_code(pc) || !is_code(pc - 4u) || decode(pc).has_delay_slot() || decode(pc - 4u).has_delay_slot()) return false;
            const auto d = decode(pc);
            if (releases_stack(d)) return true;
            if (wanted != 0u && written_gpr(d) == wanted) {
                if (d.kind != OpcodeKind::Lw) wanted = 0u; // not a chain of loads: only the stack can tell now
                else if (++loads == 2) return true;
                else wanted = d.rs;
            }
        }
        return false;
    }

    // Walks the body reachable from `entry`. `seeds` decides whether a `j` leaves the function (tail call).
    // Collects call targets and code-pointer constants into `discovered`.
    Function explore(std::uint32_t entry, const std::set<std::uint32_t> &roots, const std::set<std::uint32_t> &seeds,
                     std::set<std::uint32_t> &calls, std::set<std::uint32_t> &pointers) const {
        Function function;
        function.entry = entry;
        std::deque<std::uint32_t> work{entry};
        function.labels.insert(entry);
        for (const auto r : roots) {
            if (is_code(r)) {
                function.labels.insert(r);
                work.push_back(r);
            }
        }
        auto add_label = [&](std::uint32_t address) {
            if (!is_code(address)) {
                return;
            }
            function.labels.insert(address);
            if (!function.instructions.contains(address)) {
                work.push_back(address);
            }
        };
        auto add_call = [&](std::uint32_t address) {
            if (!is_import(address) && (address & 3u) == 0u) {
                calls.insert(address); // may lie outside this module: the caller sorts that out
            }
        };

        while (!work.empty()) {
            std::uint32_t pc = work.front();
            work.pop_front();
            while (is_code(pc) && !function.instructions.contains(pc)) {
                function.instructions.insert(pc);
                const auto d = decode(pc);
                if (!d.has_delay_slot()) {
                    if (ends_block(d)) {
                        break; // undecodable: the emitter reports it at runtime
                    }
                    pc += 4u;
                    continue;
                }
                function.instructions.insert(pc + 4u); // delay slot
                if (is_conditional_branch(d.kind)) {
                    add_label(branch_target(d, pc));
                    if (!is_unconditional_branch(d)) {
                        add_label(pc + 8u);
                    }
                } else if (is_link_branch(d.kind)) {
                    add_call(branch_target(d, pc));
                    add_label(pc + 8u);
                } else if (d.kind == OpcodeKind::J) {
                    const std::uint32_t target = jump_target(d, pc);
                    if (!is_code(target) || (target != entry && is_prologue(target))) {
                        add_call(target); // tail call, into another module or another function of this one
                    } else if (!seeds.contains(target) || target == entry) {
                        add_label(target);
                    }
                } else if (d.kind == OpcodeKind::Jal) {
                    add_call(jump_target(d, pc));
                    add_label(pc + 8u);
                } else if (d.kind == OpcodeKind::Jalr) {
                    add_label(pc + 8u);
                } else if (d.kind == OpcodeKind::Jr && d.rs == 0u) {
                    // Data read as code (the word 8): no real function jumps to address 0.
                } else if (d.kind == OpcodeKind::Jr && d.rs != 31u) {
                    if (auto table = find_jump_table(pc, entry)) {
                        for (const auto t : table->targets) {
                            add_label(t);
                        }
                        function.jump_tables.emplace(pc, std::move(*table));
                    } else if (is_tail_jump(pc)) {
                        function.tail_jumps.insert(pc);
                    } else {
                        function.has_unresolved_jump = true;
                    }
                }
                break; // every control transfer ends the linear run
            }
        }
        // Code addresses built with lui + addiu/ori. Scanned in address order over the whole body, delay slots
        // included, because compilers often put one half of the pair in a delay slot.
        std::array<std::optional<std::uint32_t>, 32> lui{};
        for (const auto address : function.instructions) {
            const auto d = decode(address);
            if (d.kind == OpcodeKind::Lui) {
                // Writes to $zero are discarded by Allegrex.
                if (d.rt != 0u) {
                    lui[d.rt] = static_cast<std::uint32_t>(static_cast<std::uint16_t>(d.immediate)) << 16u;
                }
                continue;
            }
            // A result written to $zero is discarded, so it is not a pointer.
            if ((d.kind == OpcodeKind::Addiu || d.kind == OpcodeKind::Ori) && d.rt != 0u && lui[d.rs]) {
                const std::uint32_t value = d.kind == OpcodeKind::Addiu
                    ? *lui[d.rs] + static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate))
                    : *lui[d.rs] | static_cast<std::uint16_t>(d.immediate);
                if ((value & 3u) == 0u && !is_import(value)) {
                    pointers.insert(value);
                }
            }
            // The scan is linear, not path-sensitive. Keep LUI candidates across
            // addiu/ori for alternative control-flow paths.
            if (const auto w = written_gpr(d); w != 0u && d.kind != OpcodeKind::Addiu && d.kind != OpcodeKind::Ori) {
                lui[w].reset();
            }
        }
        return function;
    }

private:
    const ProgramInput &input_;
    std::map<std::uint32_t, std::size_t> imports_;
};

} // namespace

Analysis analyze(const ProgramInput &input) {
    Analysis result;
    for (std::size_t i = 0; i < input.imports.size(); ++i) {
        result.import_by_stub.emplace(input.imports[i].address, i);
    }
    Explorer explorer{input};
    explorer.set_imports(result.import_by_stub);

    // Every aligned data word that points into code, with the address of the word.
    std::map<std::uint32_t, std::uint32_t> data_pointers; // word address -> value
    for (const auto &range : input.data) {
        for (std::uint32_t a = (range.start + 3u) & ~3u; a + 4u <= range.end; a += 4u) {
            if (input.memory->contains(a, 4u)) {
                const std::uint32_t value = input.memory->load32(a);
                if (explorer.is_code(value) && !explorer.is_import(value)) {
                    data_pointers.emplace(a, value);
                }
            }
        }
    }

    // Seeds are function entries. Call targets always become seeds. Code pointers (data words, lui/addiu constants)
    // become seeds only when they do not land inside a known body. Interior pointers are labels of the function that
    // contains them; for functions with a computed jump we could not decode, runs of data pointers into the function's
    // address extent are taken as its jump tables and their targets become extra roots of the body.
    std::set<std::uint32_t> seeds;
    std::map<std::uint32_t, Function> bodies;
    std::map<std::uint32_t, std::set<std::uint32_t>> roots; // extra roots per function
    std::set<std::uint32_t> covered;
    std::set<std::uint32_t> table_words;
    std::set<std::uint32_t> constant_pointers;
    std::deque<std::uint32_t> pending;
    auto add_seed = [&](std::uint32_t entry) {
        if (explorer.is_code(entry) && seeds.insert(entry).second) {
            pending.push_back(entry);
        }
    };
    auto explore_one = [&](std::uint32_t entry) {
        std::set<std::uint32_t> calls, pointers;
        Function f = explorer.explore(entry, roots[entry], seeds, calls, pointers);
        covered.insert(f.instructions.begin(), f.instructions.end());
        for (const auto &[pc, table] : f.jump_tables) {
            for (std::size_t i = 0; i < table.targets.size(); ++i) {
                table_words.insert(table.table_address + static_cast<std::uint32_t>(i) * 4u);
            }
        }
        for (const auto c : calls) {
            if (explorer.is_code(c)) {
                add_seed(c);
            } else {
                result.external_calls.insert(c);
            }
        }
        for (const auto p : pointers) {
            (explorer.is_code(p) ? constant_pointers : result.external_pointers).insert(p);
        }
        bodies[entry] = std::move(f);
    };
    auto explore_pending = [&]() {
        while (!pending.empty()) {
            const std::uint32_t entry = pending.front();
            pending.pop_front();
            explore_one(entry);
        }
    };
    auto extent_end = [&](std::uint32_t entry) {
        const auto next = seeds.upper_bound(entry);
        std::uint32_t end = next != seeds.end() ? *next : entry;
        for (const auto &r : input.code) {
            if (entry >= r.start && entry < r.end) {
                end = next != seeds.end() && *next < r.end ? *next : r.end;
            }
        }
        return end;
    };
    // Finds runs of >= 3 consecutive data pointers into [entry, end) not already known as table words. A run with a
    // pointer to a stack-frame prologue is a table of functions (a C++ vtable), not a jump table: no case of a switch
    // starts with one.
    auto guess_tables = [&](std::uint32_t entry) {
        const std::uint32_t end = extent_end(entry);
        std::set<std::uint32_t> targets;
        for (auto it = data_pointers.begin(); it != data_pointers.end();) {
            auto run_end = it;
            std::size_t run = 0;
            while (run_end != data_pointers.end() && run_end->first == it->first + run * 4u &&
                   run_end->second >= entry && run_end->second < end && !table_words.contains(run_end->first)) {
                ++run_end;
                ++run;
            }
            const bool functions =
                std::any_of(it, run_end, [&](const auto &pointer) { return explorer.is_prologue(pointer.second); });
            if (run >= 3 && functions) {
                it = run_end;
            } else if (run >= 3) {
                for (auto w = it; w != run_end; ++w) {
                    table_words.insert(w->first);
                    targets.insert(w->second);
                }
                it = run_end;
            } else {
                ++it;
            }
        }
        return targets;
    };

    for (const auto e : input.extra_entries) {
        add_seed(e);
    }
    std::size_t data_seeds = 0, constant_seeds = 0;
    std::set<std::uint32_t> guessed;
    std::set<std::uint32_t> rejected;
    for (;;) {
        explore_pending();
        // Functions with undecoded computed jumps: absorb their likely tables.
        bool grew = false;
        for (const auto &[entry, f] : bodies) {
            if (f.has_unresolved_jump && guessed.insert(entry).second) {
                const auto targets = guess_tables(entry);
                if (!targets.empty()) {
                    roots[entry].insert(targets.begin(), targets.end());
                    pending.push_back(entry);
                    grew = true;
                }
            }
        }
        if (grew) {
            continue;
        }
        // Promote the lowest code pointer that is neither a seed nor inside a known body. Constants built by code
        // (callbacks passed to the kernel, function pointers) go first: they are almost always real entries, and
        // exploring them first lets their bodies absorb the data pointers that are really jump-table targets.
        std::optional<std::uint32_t> next;
        bool from_constant = false;
        for (const auto value : input.weak_entries) {
            if (explorer.is_code(value) && !seeds.contains(value) && !covered.contains(value)) {
                next = value;
                from_constant = true;
                break;
            }
        }
        for (const auto value : constant_pointers) {
            if (next) {
                break;
            }
            if (!seeds.contains(value) && !covered.contains(value)) {
                next = value;
                from_constant = true;
                break;
            }
        }
        if (!next) {
            for (const auto &[word, value] : data_pointers) {
                if (!table_words.contains(word) && !seeds.contains(value) && !covered.contains(value) &&
                    !rejected.contains(value) && (!next || value < *next)) {
                    next = value;
                }
            }
            // Data words also point at data that sits next to code: only take targets that look like code.
            if (next && !explorer.looks_like_code(*next)) {
                rejected.insert(*next);
                continue;
            }
        }
        if (!next) {
            break;
        }
        (from_constant ? constant_seeds : data_seeds) += 1;
        if (std::getenv("MHF_RECOMP_VERBOSE") != nullptr) {
            std::fprintf(stderr, "promoted %08X (%s)\n", *next, from_constant ? "constant" : "data");
        }
        add_seed(*next);
    }

    // Final bodies with the final seed set (so `j` to another function becomes a tail call). Interior code pointers
    // become labels so unresolved computed jumps can reach them.
    std::set<std::uint32_t> interior;
    for (const auto &[word, value] : data_pointers) {
        if (!seeds.contains(value)) {
            interior.insert(value);
        }
    }
    for (const auto value : constant_pointers) {
        if (!seeds.contains(value)) {
            interior.insert(value);
        }
    }
    for (const auto entry : seeds) {
        std::set<std::uint32_t> calls, pointers;
        Function f = explorer.explore(entry, roots[entry], seeds, calls, pointers);
        for (const auto p : interior) {
            if (f.instructions.contains(p)) {
                f.labels.insert(p);
            }
        }
        result.jump_tables += f.jump_tables.size();
        result.unresolved_jumps += f.has_unresolved_jump ? 1u : 0u;
        result.functions.emplace(entry, std::move(f));
    }
    result.data_pointer_seeds = data_seeds;
    result.constant_pointer_seeds = constant_seeds;
    return result;
}

} // namespace mhf::psp::recomp
