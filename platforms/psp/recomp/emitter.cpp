#include "emitter.hpp"

#include "instruction_emitter.hpp"
#include "mini_toml.hpp"

#include "psprecomp/common.hpp"
#include "psprecomp/decoder.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace mhf::psp::recomp {

using psprecomp::DecodedInstruction;
using psprecomp::OpcodeKind;
using psprecomp::hex32;

namespace {

std::string hex_digits(std::uint32_t v) { return hex32(v).substr(2); }
std::string label(std::uint32_t pc) { return "L_" + hex_digits(pc); }
std::string fn_name(std::uint32_t entry) { return "f_" + hex_digits(entry); }

bool is_likely(OpcodeKind kind) {
    return kind == OpcodeKind::Beql || kind == OpcodeKind::Bnel || kind == OpcodeKind::Blezl ||
           kind == OpcodeKind::Bgtzl || kind == OpcodeKind::Bltzl || kind == OpcodeKind::Bgezl ||
           kind == OpcodeKind::Bltzall || kind == OpcodeKind::Bgezall || kind == OpcodeKind::Bc1fl ||
           kind == OpcodeKind::Bc1tl || kind == OpcodeKind::Bvfl || kind == OpcodeKind::Bvtl;
}

bool is_link_branch(OpcodeKind kind) {
    return kind == OpcodeKind::Bltzal || kind == OpcodeKind::Bgezal || kind == OpcodeKind::Bltzall ||
           kind == OpcodeKind::Bgezall;
}

// Branch conditions. Derived from PSPRecomp's codegen_main.cpp (MIT, see third_party/psprecomp/LICENSE).
std::string branch_condition(const DecodedInstruction &d) {
    switch (d.kind) {
    case OpcodeKind::Beq: case OpcodeKind::Beql: return reg(d.rs) + " == " + reg(d.rt);
    case OpcodeKind::Bne: case OpcodeKind::Bnel: return reg(d.rs) + " != " + reg(d.rt);
    case OpcodeKind::Blez: case OpcodeKind::Blezl: return "static_cast<std::int32_t>(" + reg(d.rs) + ") <= 0";
    case OpcodeKind::Bgtz: case OpcodeKind::Bgtzl: return "static_cast<std::int32_t>(" + reg(d.rs) + ") > 0";
    case OpcodeKind::Bltz: case OpcodeKind::Bltzl: case OpcodeKind::Bltzal: case OpcodeKind::Bltzall:
        return "static_cast<std::int32_t>(" + reg(d.rs) + ") < 0";
    case OpcodeKind::Bgez: case OpcodeKind::Bgezl: case OpcodeKind::Bgezal: case OpcodeKind::Bgezall:
        return "static_cast<std::int32_t>(" + reg(d.rs) + ") >= 0";
    case OpcodeKind::Bc1f: case OpcodeKind::Bc1fl: return "!ctx.fpu_condition()";
    case OpcodeKind::Bc1t: case OpcodeKind::Bc1tl: return "ctx.fpu_condition()";
    case OpcodeKind::Bvf: case OpcodeKind::Bvfl:
        return "((ctx.vfpu_ctrl[3] >> " + std::to_string((d.word >> 18u) & 7u) + "u) & 1u) == 0u";
    case OpcodeKind::Bvt: case OpcodeKind::Bvtl:
        return "((ctx.vfpu_ctrl[3] >> " + std::to_string((d.word >> 18u) & 7u) + "u) & 1u) != 0u";
    default:
        throw std::logic_error("branch_condition: not a conditional branch");
    }
}

class FunctionWriter {
public:
    FunctionWriter(const ProgramInput &input, const Analysis &analysis, const Function &function)
        : input_(input), analysis_(analysis), function_(function) {}

    std::string write() {
        out_ << "void " << fn_name(function_.entry) << "(Runtime &rt, Context &ctx) {\n"
             << "    psprecomp::GuestMemory &mem = abi::memory(rt);\n"
             << "    std::uint32_t jump_target = 0u;\n"
             << "    (void)mem; (void)jump_target;\n"
             << "@FRAME@";
        if (const auto hook = input_.hooks.find(function_.entry); hook != input_.hooks.end()) {
            out_ << "    { static const HookFunction hook = abi::find_hook(rt, \"" << cpp_escape(hook->second) << "\");\n"
                 << "      if (hook != nullptr) hook(rt, ctx); }\n";
        }
        // Guarded words (region map [guards]): code the game itself may rewrite while it runs. When any of them no
        // longer holds the word this function was compiled from, the interpreter runs the function as it now is.
        std::set<std::uint32_t> guarded;
        for (const auto g : input_.guards) {
            const std::uint32_t word = g & ~3u;
            if (function_.instructions.contains(word)) guarded.insert(word);
        }
        if (!guarded.empty()) {
            out_ << "    if (";
            const char *separator = "";
            for (const auto word : guarded) {
                out_ << separator << "mem.aot_load32(" << hex32(word) << "u) != " << hex32(input_.memory->load32(word))
                     << "u";
                separator = " ||\n        ";
            }
            out_ << ") [[unlikely]] {\n        abi::interpret(rt, ctx, " << hex32(function_.entry)
                 << "u);\n        return;\n    }\n";
        }
        // The entry block first, then the others in address order.
        write_block(function_.entry);
        for (const auto l : function_.labels) {
            if (l != function_.entry) {
                write_block(l);
            }
        }
        if (unknown_jumps_) {
            out_ << "UNKNOWN_JUMP:\n";
            write_jump_switch(function_.labels);
        }
        out_ << "RETURN_MISMATCH:\n";
        const bool many_calls = continuations_.size() > kMostContinuations;
        if (many_calls) {
            out_ << "    static constexpr std::uint32_t kContinuations[] = {";
            for (const auto c : continuations_) out_ << hex32(c) << "u, ";
            out_ << "};\n    abi::resume(rt, ctx, kContinuations, caller, caller_sp);\n";
        } else if (!continuations_.empty()) {
            out_ << "    switch (ctx.gpr[31]) {\n";
            for (const auto c : continuations_) {
                out_ << "    case " << hex32(c) << "u: goto " << label(c) << ";\n";
            }
            out_ << "    default: break;\n    }\n";
        }
        out_ << "    return;\n}\n\n";
        // Data that something points at like code decodes into a "function" full of words that are no instruction, often a
        // huge one (a monster's tables in Portable 3rd: tens of thousands of lines that compile for many minutes and never
        // run). The interpreter runs it, if anything ever does.
        std::string text = out_.str();
        constexpr std::string_view kFrame = "@FRAME@";
        text.replace(text.find(kFrame), kFrame.size(),
                     many_calls ? "    const std::uint32_t caller = ctx.gpr[31], caller_sp = ctx.gpr[29];\n" : "");
        std::size_t undecodable = 0;
        constexpr std::string_view kUndecodable = "    abi::unsupported(";
        for (auto at = text.find(kUndecodable); at != std::string::npos; at = text.find(kUndecodable, at + 1)) ++undecodable;
        if (undecodable >= kDataWords) {
            text = "void " + fn_name(function_.entry) + "(Runtime &rt, Context &ctx) { abi::interpret(rt, ctx, " +
                   hex32(function_.entry) + "u); } // data read as code\n\n";
        }
        return text;
    }

private:
    static constexpr std::size_t kDataWords = 32; // this many undecodable words make a function data
    // Past this many calls, a non-local return is resumed by the interpreter instead of by jumping to the call: the jumps
    // from every call to every other one are what MSVC spends most of its time on in a long function (minutes each).
    static constexpr std::size_t kMostContinuations = 48;

    [[nodiscard]] DecodedInstruction decode(std::uint32_t pc) const {
        return psprecomp::decode_allegrex(input_.memory->load32(pc));
    }

    // Transfer that leaves the current function at `target` (tail position: the caller returns right after).
    [[nodiscard]] std::string call_expression(std::uint32_t target) const {
        if (const auto it = analysis_.import_by_stub.find(target); it != analysis_.import_by_stub.end()) {
            return "abi::call_import(rt, ctx, kImports[" + std::to_string(it->second) + "])";
        }
        if (analysis_.functions.contains(target)) {
            return fn_name(target) + "(rt, ctx)";
        }
        return "abi::call(rt, ctx, " + hex32(target) + "u)";
    }

    // A callee normally returns with the link register still holding the address after the call. Anything else is
    // a non-local return (longjmp): resume at the matching call continuation of this frame, or leave this frame too.
    void return_check(std::uint32_t link, std::uint32_t after) {
        out_ << "    if (ctx.gpr[" << link << "] != " << hex32(after) << "u) goto RETURN_MISMATCH;\n";
        if (function_.labels.contains(after)) {
            continuations_.insert(after);
        }
    }

    [[nodiscard]] const InstructionPatch *patch_at(std::uint32_t pc) const {
        const auto it = input_.patches.find(pc);
        return it != input_.patches.end() ? &it->second : nullptr;
    }

    // Looks the patch's switch up once (the game program sets it before the game starts).
    [[nodiscard]] static std::string patch_switch(const InstructionPatch &patch) {
        return "static const bool patch_on = abi::patch_enabled(rt, \"" + cpp_escape(patch.name) + "\");";
    }

    // The statements of a non-control-flow instruction; with an Immediate patch, both forms behind its switch.
    [[nodiscard]] std::string instruction_code(const DecodedInstruction &d, std::uint32_t pc) const {
        const InstructionPatch *patch = patch_at(pc);
        if (patch == nullptr || patch->kind != InstructionPatch::Kind::Immediate) {
            return emit_instruction(d, pc);
        }
        const auto patched = psprecomp::decode_allegrex((d.word & 0xFFFF0000u) | patch->immediate);
        return "    { " + patch_switch(*patch) + "\n    if (patch_on) {\n" + emit_instruction(patched, pc) +
               "    } else {\n" + emit_instruction(d, pc) + "    } }\n";
    }

    // Goes to the block at jump_target when it is one of `cases`, else leaves the function for that address.
    void write_jump_switch(const std::set<std::uint32_t> &cases) {
        out_ << "    switch (jump_target) {\n";
        for (const auto c : cases) {
            out_ << "    case " << hex32(c) << "u: goto " << label(c) << ";\n";
        }
        out_ << "    default: break;\n    }\n"
             << "    abi::jump(rt, ctx, jump_target); return;\n";
    }

    // Continue at `target` inside this function if it is a block of ours, otherwise tail-call it.
    void goto_or_tail(std::uint32_t target, const char *indent) {
        if (function_.labels.contains(target)) {
            // A backward jump closes a loop: let pending interrupts (vblank, GE callbacks) run there, as the real CPU
            // would be interrupted inside a busy-wait.
            if (target <= transfer_pc_) out_ << indent << "abi::poll_interrupts(rt);\n";
            out_ << indent << "goto " << label(target) << ";\n";
        } else {
            out_ << indent << call_expression(target) << "; return;\n";
        }
    }

    void write_block(std::uint32_t start) {
        out_ << label(start) << ":\n";
        std::uint32_t pc = start;
        for (;;) {
            if (pc != start && function_.labels.contains(pc)) {
                out_ << "    goto " << label(pc) << ";\n";
                return;
            }
            if (!function_.instructions.contains(pc)) {
                // Fell off the analyzed body (end of code, or undecodable instruction before).
                out_ << "    abi::jump(rt, ctx, " << hex32(pc) << "u); return;\n";
                return;
            }
            const auto d = decode(pc);
            // A Call patch runs its host hook (when the game program registered one) before the instruction.
            if (const InstructionPatch *patch = patch_at(pc);
                patch != nullptr && patch->kind == InstructionPatch::Kind::Call) {
                out_ << "    { static const HookFunction hook = abi::find_hook(rt, \"" << cpp_escape(patch->name)
                     << "\");\n      if (hook != nullptr) hook(rt, ctx); }\n";
            }
            if (!d.has_delay_slot() && d.kind != OpcodeKind::Jr && d.kind != OpcodeKind::Jalr) {
                out_ << instruction_code(d, pc);
                if (ends_block(d)) {
                    return; // emit_instruction already reported and returned
                }
                ++instruction_count_;
                pc += 4u;
                continue;
            }
            write_control_transfer(d, pc);
            return;
        }
    }

    void write_control_transfer(const DecodedInstruction &d, std::uint32_t pc) {
        transfer_pc_ = pc;
        const auto slot = decode(pc + 4u);
        instruction_count_ += 2;
        if (slot.is_control_flow() || slot.kind == OpcodeKind::Jr || slot.kind == OpcodeKind::Jalr) {
            out_ << "    abi::unsupported(rt, " << hex32(pc + 4u) << "u, " << hex32(slot.word)
                 << "u, \"control transfer in a delay slot\"); return;\n";
            return;
        }
        const std::string slot_code = instruction_code(slot, pc + 4u);
        const std::uint32_t after = pc + 8u;

        if (is_link_branch(d.kind)) {
            const std::uint32_t target = pc + 4u + static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate) * 4);
            out_ << "    { const bool taken = " << branch_condition(d) << ";\n"
                 << "    ctx.set_gpr(31, " << hex32(after) << "u);\n";
            if (is_likely(d.kind)) {
                out_ << "    if (taken) {\n" << slot_code << "    " << call_expression(target) << ";\n    }\n";
            } else {
                out_ << slot_code << "    if (taken) " << call_expression(target) << ";\n";
            }
            out_ << "    }\n";
            return_check(31u, after);
            goto_or_tail(after, "    ");
            return;
        }

        switch (d.kind) {
        case OpcodeKind::J: {
            const std::uint32_t target = ((pc + 4u) & 0xF0000000u) | (d.target << 2u);
            out_ << slot_code;
            goto_or_tail(target, "    ");
            return;
        }
        case OpcodeKind::Jal: {
            const std::uint32_t target = ((pc + 4u) & 0xF0000000u) | (d.target << 2u);
            out_ << "    ctx.set_gpr(31, " << hex32(after) << "u);\n" << slot_code
                 << "    " << call_expression(target) << ";\n";
            return_check(31u, after);
            // Observation belongs to this call edge, not to the continuation label:
            // a branch into that label and a nonlocal return must not fire it.
            if (const auto *patch = patch_at(pc);
                patch && patch->kind == InstructionPatch::Kind::AfterCall) {
                if (patch->expected_target != target)
                    throw std::invalid_argument("after-call target mismatch");
                out_ << "    { const HookFunction hook = abi::find_hook(rt, \"" << cpp_escape(patch->name)
                     << "\");\n      if (hook != nullptr) hook(rt, ctx); }\n";
            }
            goto_or_tail(after, "    ");
            return;
        }
        case OpcodeKind::Jalr: {
            const std::uint32_t link = d.rd == 0u ? 31u : d.rd;
            out_ << "    jump_target = " << reg(d.rs) << ";\n"
                 << "    ctx.set_gpr(" << link << ", " << hex32(after) << "u);\n" << slot_code
                 << "    abi::call(rt, ctx, jump_target);\n";
            return_check(link, after);
            goto_or_tail(after, "    ");
            return;
        }
        case OpcodeKind::Jr: {
            if (d.rs == 31u) {
                out_ << slot_code << "    return;\n";
                return;
            }
            if (d.rs == 0u) { // data read as code (analysis.cpp)
                out_ << "    abi::unsupported(rt, " << hex32(pc) << "u, " << hex32(d.word) << "u, \"jump to address 0\"); return;\n";
                return;
            }
            out_ << "    jump_target = " << reg(d.rs) << ";\n" << slot_code;
            if (function_.tail_jumps.contains(pc)) {
                out_ << "    abi::jump(rt, ctx, jump_target); return;\n";
                return;
            }
            const auto it = function_.jump_tables.find(pc);
            if (it == function_.jump_tables.end()) {
                // Unknown computed jump: any block of ours, else leave. One switch per function: they are as long as the
                // function, and some functions have over a hundred of these jumps.
                unknown_jumps_ = true;
                out_ << "    goto UNKNOWN_JUMP;\n";
                return;
            }
            write_jump_switch(std::set<std::uint32_t>(it->second.targets.begin(), it->second.targets.end()));
            return;
        }
        default:
            break;
        }

        // Conditional branches.
        const std::uint32_t target = pc + 4u + static_cast<std::uint32_t>(static_cast<std::int32_t>(d.immediate) * 4);
        if (is_unconditional_branch(d)) {
            out_ << slot_code;
            goto_or_tail(target, "    ");
            return;
        }
        // A Never patch makes the branch behave as not taken while its switch is on.
        const InstructionPatch *patch = patch_at(pc);
        const bool never = patch != nullptr && patch->kind == InstructionPatch::Kind::Never;
        const std::string condition = never ? "!patch_on && (" + branch_condition(d) + ")" : branch_condition(d);
        if (never) out_ << "    { " << patch_switch(*patch) << "\n";
        if (is_likely(d.kind)) {
            out_ << "    if (" << condition << ") {\n" << slot_code;
            goto_or_tail(target, "        ");
            out_ << "    }\n";
        } else {
            out_ << "    { const bool taken = " << condition << ";\n" << slot_code
                 << "    if (taken) {\n";
            goto_or_tail(target, "        ");
            out_ << "    } }\n";
        }
        goto_or_tail(after, "    ");
        if (never) out_ << "    }\n";
    }

public:
    std::size_t instruction_count_{};

private:
    const ProgramInput &input_;
    const Analysis &analysis_;
    const Function &function_;
    std::ostringstream out_;
    std::set<std::uint32_t> continuations_;
    bool unknown_jumps_{}; // the function has a computed jump whose targets are not known
    std::uint32_t transfer_pc_{}; // address of the branch being emitted
};

void write_if_changed(const std::filesystem::path &path, const std::string &text) {
    {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            const std::string current{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            if (current == text) {
                return;
            }
        }
    }
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("cannot write " + path.string());
    }
    out << text;
}

} // namespace

EmitResult emit_program(const ProgramInput &input, const Analysis &analysis, const EmitOptions &options,
                        const std::filesystem::path &out_dir) {
    if (options.parts == 0) {
        throw std::invalid_argument("emit_program: parts must be at least 1");
    }
    std::filesystem::create_directories(out_dir);
    EmitResult result;
    const std::string ns = "mhf_gen::" + options.program_name;
    const std::string header_name = options.program_name + ".hpp";

    // Header with every declaration.
    std::ostringstream header;
    header << "// Generated by mhf_recomp. Do not edit and never commit (see CONTRIBUTING.md).\n"
           << "#pragma once\n#include \"mhf/psp/generated.hpp\"\n\n"
           << "namespace " << ns << " {\n"
           << "using namespace mhf::psp::generated;\n"
           << "extern ImportEntry kImports[];\n";
    for (const auto &[entry, f] : analysis.functions) {
        header << "void " << fn_name(entry) << "(Runtime &rt, Context &ctx);\n";
    }
    header << "} // namespace " << ns << "\n";
    write_if_changed(out_dir / header_name, header.str());
    result.files.push_back(out_dir / header_name);

    // Function bodies split into `parts` files of similar instruction counts.
    std::size_t total_instructions = 0;
    for (const auto &[entry, f] : analysis.functions) {
        total_instructions += f.instructions.size();
    }
    const std::size_t per_part = total_instructions / options.parts + 1;
    auto it = analysis.functions.begin();
    for (std::size_t part = 0; part < options.parts; ++part) {
        std::ostringstream src;
        std::size_t in_part = 0;
        while (it != analysis.functions.end() && (in_part < per_part || part + 1 == options.parts)) {
            FunctionWriter writer{input, analysis, it->second};
            src << writer.write();
            in_part += it->second.instructions.size();
            result.instructions += writer.instruction_count_;
            ++result.functions;
            ++it;
        }
        const std::string code = src.str();
        std::ostringstream file;
        file << "// Generated by mhf_recomp. Do not edit and never commit (see CONTRIBUTING.md).\n"
             << "#include \"" << header_name << "\"\n"
             << (code.find("abi::resume(") != std::string::npos ? "#include \"mhf/psp/resume.hpp\"\n" : "") << "\n"
             << "namespace " << ns << " {\n\n"
             << code << "} // namespace " << ns << "\n";
        const auto path = out_dir / (options.program_name + "_part" + std::to_string(part) + ".cpp");
        write_if_changed(path, file.str());
        result.files.push_back(path);
    }

    // Tables: functions (sorted by address), imports and the program description.
    std::ostringstream table;
    table << "// Generated by mhf_recomp. Do not edit and never commit (see CONTRIBUTING.md).\n"
          << "#include \"" << header_name << "\"\n\n"
          << "namespace " << ns << " {\n\n"
          << "ImportEntry kImports[] = {\n";
    for (const auto &imp : input.imports) {
        table << "    {\"" << cpp_escape(imp.library) << "\", " << hex32(imp.nid) << "u, " << hex32(imp.address)
              << "u, nullptr},\n";
    }
    if (input.imports.empty()) {
        table << "    {\"\", 0u, 0u, nullptr},\n";
    }
    table << "};\n\nnamespace {\n";
    for (std::size_t i = 0; i < input.imports.size(); ++i) {
        table << "void imp_" << i << "(Runtime &rt, Context &ctx) { abi::call_import(rt, ctx, kImports[" << i
              << "]); }\n";
    }
    table << "\nconst FunctionEntry kFunctions[] = {\n";
    // Import stubs and functions in one address-sorted table.
    std::map<std::uint32_t, std::string> all;
    for (const auto &[entry, f] : analysis.functions) {
        all.emplace(entry, fn_name(entry));
    }
    for (std::size_t i = 0; i < input.imports.size(); ++i) {
        all.emplace(input.imports[i].address, "imp_" + std::to_string(i));
    }
    for (const auto &[address, name] : all) {
        table << "    {" << hex32(address) << "u, &" << name << "},\n";
    }
    if (all.empty()) {
        table << "    {0u, nullptr},\n"; // no functions found; the span below is empty
    }
    table << "};\n";
    // The call patches, for the interpreter (abi.hpp CallPatchEntry).
    std::size_t call_patches = 0;
    table << "\nconst CallPatchEntry kCallPatches[] = {\n";
    for (const auto &[address, patch] : input.patches) { // a std::map: sorted by address
        if (patch.kind != InstructionPatch::Kind::Call) continue;
        table << "    {" << hex32(address) << "u, \"" << cpp_escape(patch.name) << "\"},\n";
        ++call_patches;
    }
    if (call_patches == 0) table << "    {0u, nullptr},\n"; // none: the span below is empty
    table << "};\n} // namespace\n\n"
          << "} // namespace " << ns << "\n\n"
          << "namespace mhf::psp::generated {\n"
          << "const Program &" << options.program_name << "_program() {\n"
          << "    static const Program program{\"" << cpp_escape(options.program_name) << "\", "
          << hex32(options.entry) << "u, " << hex32(options.gp) << "u,\n"
          << "        std::span<const FunctionEntry>(" << ns << "::kFunctions, " << all.size() << "u),\n"
          << "        std::span<ImportEntry>(" << ns << "::kImports, " << input.imports.size() << "u),\n"
          << "        " << hex32(options.code_start) << "u, " << hex32(options.code_end) << "u, "
          << options.overlay_id << ",\n"
          << "        std::span<const CallPatchEntry>(" << ns << "::kCallPatches, " << call_patches << "u)};\n"
          << "    return program;\n}\n"
          << "} // namespace mhf::psp::generated\n";
    const auto table_path = out_dir / (options.program_name + "_table.cpp");
    write_if_changed(table_path, table.str());
    result.files.push_back(table_path);
    return result;
}

} // namespace mhf::psp::recomp

namespace mhf::psp::recomp {

void emit_registry(const std::string &registry_name, const std::vector<std::string> &program_names,
                   const std::filesystem::path &out_dir) {
    std::ostringstream src;
    src << "// Generated by mhf_recomp. Do not edit and never commit (see CONTRIBUTING.md).\n"
        << "#include \"mhf/psp/generated.hpp\"\n\n"
        << "namespace mhf::psp::generated {\n";
    for (const auto &name : program_names) {
        src << "const Program &" << name << "_program();\n";
    }
    src << "\nstd::span<const Program *const> " << registry_name << "_programs() {\n"
        << "    static const Program *const programs[] = {\n";
    for (const auto &name : program_names) {
        src << "        &" << name << "_program(),\n";
    }
    src << "    };\n    return programs;\n}\n} // namespace mhf::psp::generated\n";
    write_if_changed(out_dir / (registry_name + "_programs.cpp"), src.str());
}

RegionData region_data_entries(const std::filesystem::path &symbols) {
    namespace fs = std::filesystem;
    RegionData entries;
    for (const auto &region : fs::directory_iterator(fs::absolute(symbols).parent_path().parent_path())) {
        const auto sibling = region.path() / "symbols.toml";
        if (!fs::is_regular_file(sibling)) continue;
        const auto doc = toml::parse_file(sibling);
        if (const auto data = doc.tables.find("data"); data != doc.tables.end()) {
            for (const auto &[key, value] : data->second) entries.try_emplace(key);
        }
    }
    const auto doc = toml::parse_file(symbols);
    if (const auto data = doc.tables.find("data"); data != doc.tables.end()) {
        for (const auto &[key, value] : data->second) {
            entries[key] = static_cast<std::uint32_t>(toml::to_integer(value));
        }
    }
    return entries;
}

std::filesystem::path emit_region_data(const std::string &program_name, const RegionData &entries,
                                       const std::filesystem::path &out_dir) {
    const auto identifier_char = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    std::ostringstream src;
    src << "// Generated by mhf_recomp. Do not edit and never commit (see CONTRIBUTING.md).\n"
        << "// The region map's [data] entries (games/<id>/regions/<disc>/symbols.toml) for this release.\n"
        << "#pragma once\n#include <cstdint>\n#include <optional>\n\n"
        << "namespace mhf::psp::generated::" << program_name << "_region_data {\n";
    for (const auto &[name, address] : entries) {
        if (name.empty() || std::isdigit(static_cast<unsigned char>(name.front())) != 0 ||
            !std::all_of(name.begin(), name.end(), identifier_char)) {
            throw std::invalid_argument("emit_region_data: \"" + name + "\" is not a C++ identifier");
        }
        src << "inline constexpr std::optional<std::uint32_t> " << name << " = "
            << (address ? hex32(*address) + "u" : std::string("std::nullopt")) << ";\n";
    }
    src << "} // namespace mhf::psp::generated::" << program_name << "_region_data\n";
    const auto path = out_dir / (program_name + "_region_data.hpp");
    write_if_changed(path, src.str());
    return path;
}

std::vector<RegionPatch> region_patches(const std::filesystem::path &symbols) {
    std::vector<RegionPatch> result;
    const auto doc = toml::parse_file(symbols);
    const auto table = doc.tables.find("patches");
    if (table == doc.tables.end()) return result;
    for (const auto &[name, value] : table->second) {
        std::istringstream words(value);
        std::string module, address, kind, immediate, extra;
        words >> module >> address >> kind >> immediate >> extra;
        const auto fail = [&](const std::string &why) {
            throw std::invalid_argument(symbols.string() + ": patch " + name + ": " + why);
        };
        if (module.empty() || address.rfind("0x", 0) != 0) fail("expected \"<module> 0x<address> <kind>\"");
        RegionPatch p;
        p.module = module;
        p.address = static_cast<std::uint32_t>(toml::to_integer(address));
        p.patch.name = name;
        if (kind == "immediate" && !immediate.empty() && extra.empty()) {
            const auto v = toml::to_integer(immediate);
            if (v > 0xFFFFu) fail("the immediate does not fit in 16 bits");
            p.patch.kind = InstructionPatch::Kind::Immediate;
            p.patch.immediate = static_cast<std::uint16_t>(v);
        } else if (kind == "never" && immediate.empty()) {
            p.patch.kind = InstructionPatch::Kind::Never;
        } else if (kind == "call" && immediate.empty()) {
            p.patch.kind = InstructionPatch::Kind::Call;
        } else if (kind == "after-call" && immediate.rfind("0x", 0) == 0 && extra.empty()) {
            const auto strict_address = [&](const std::string &text) {
                std::uint32_t value{};
                const auto [end, error] = std::from_chars(text.data() + 2, text.data() + text.size(), value, 16);
                if (error != std::errc{} || end != text.data() + text.size() || value == 0u || (value & 3u))
                    fail("after-call addresses must be aligned nonzero 32-bit hexadecimal values");
                return value;
            };
            p.address = strict_address(address);
            p.patch.kind = InstructionPatch::Kind::AfterCall;
            p.patch.expected_target = strict_address(immediate);
        } else {
            fail("the kind is \"immediate <value>\", \"never\", \"call\" or \"after-call <target>\"");
        }
        result.push_back(std::move(p));
    }
    return result;
}

std::vector<RegionGuard> region_guards(const std::filesystem::path &symbols) {
    std::vector<RegionGuard> result;
    const auto doc = toml::parse_file(symbols);
    const auto table = doc.tables.find("guards");
    if (table == doc.tables.end()) return result;
    for (const auto &[name, value] : table->second) {
        std::istringstream words(value);
        RegionGuard g;
        words >> g.module;
        for (std::string address; words >> address;) {
            if (address.rfind("0x", 0) != 0) {
                throw std::invalid_argument(symbols.string() + ": guard " + name + ": " + address + " is not 0x<address>");
            }
            g.addresses.push_back(static_cast<std::uint32_t>(toml::to_integer(address)));
        }
        if (g.module.empty() || g.module.rfind("0x", 0) == 0 || g.addresses.empty()) {
            throw std::invalid_argument(symbols.string() + ": guard " + name + ": expected \"<module> 0x<address> ...\"");
        }
        result.push_back(std::move(g));
    }
    return result;
}

std::string patch_mismatch(const DecodedInstruction &d, const InstructionPatch &patch, std::uint32_t pc) {
    switch (patch.kind) {
    case InstructionPatch::Kind::Immediate:
        switch (d.kind) {
        case OpcodeKind::Addiu: case OpcodeKind::Slti: case OpcodeKind::Sltiu:
        case OpcodeKind::Andi: case OpcodeKind::Ori: case OpcodeKind::Xori:
            return {};
        default:
            return "not an instruction with an immediate operand (" + d.mnemonic + ")";
        }
    case InstructionPatch::Kind::Never:
        switch (d.kind) {
        case OpcodeKind::Beq: case OpcodeKind::Bne: case OpcodeKind::Beql: case OpcodeKind::Bnel:
        case OpcodeKind::Blez: case OpcodeKind::Bgtz: case OpcodeKind::Blezl: case OpcodeKind::Bgtzl:
        case OpcodeKind::Bltz: case OpcodeKind::Bgez: case OpcodeKind::Bltzl: case OpcodeKind::Bgezl:
            if (is_unconditional_branch(d)) return "a branch that is always taken (" + d.mnemonic + ")";
            return {};
        default:
            return "not a conditional branch (" + d.mnemonic + ")";
        }
    case InstructionPatch::Kind::Call:
        return {}; // any instruction, but not in a delay slot (main.cpp checks the one before it)
    case InstructionPatch::Kind::AfterCall:
        if (d.kind != OpcodeKind::Jal) return "after-call requires a direct JAL";
        if ((((pc + 4u) & 0xF0000000u) | (d.target << 2u)) != patch.expected_target)
            return "after-call target does not match the declared destination";
        return {};
    }
    return "unknown patch kind";
}

} // namespace mhf::psp::recomp
