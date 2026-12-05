// Region data (recomp/emitter.*): the entries of the active region map with the names only other region maps list,
// the header written from them (address or std::nullopt), the file left as it is when nothing changed, and a name that
// is not a C++ identifier refused; the [patches] entries read or refused, and which instructions each patch kind fits.
// Everything is written in a temporary folder from synthetic maps.

#include "emitter.hpp"

#include "check.hpp"

#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;
using mhf::psp::recomp::RegionData;
using mhf::psp::recomp::emit_region_data;
using mhf::psp::recomp::region_data_entries;

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("mhf_region_data_test_" + std::to_string(std::random_device{}()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write(const fs::path &file, const std::string &text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

} // namespace

int main() {
    TempDir dir;

    // The active region maps one entry; another region maps it too and one more; a third folder has no map.
    const auto active = dir.path / "regions" / "active_region" / "symbols.toml";
    write(active, "[functions]\nentry_point = 0x08804000\n\n[data]\nmapped_entry = 0x08800100 # u32\n");
    write(dir.path / "regions" / "other_region" / "symbols.toml",
          "[data]\nmapped_entry = 0x08800200\nunmapped_entry = 0x08800300\n");
    fs::create_directories(dir.path / "regions" / "region_without_map");
    const RegionData entries = region_data_entries(active);
    MHF_CHECK(entries.size() == 2);
    MHF_CHECK(entries.at("mapped_entry") == 0x08800100u);
    MHF_CHECK(!entries.at("unmapped_entry").has_value());
    MHF_CHECK(!entries.contains("entry_point")); // [functions] are not data

    const auto out = dir.path / "generated";
    fs::create_directories(out);
    const auto path = emit_region_data("test_program", entries, out);
    MHF_CHECK(path == out / "test_program_region_data.hpp");
    const auto text = read(path);
    MHF_CHECK(contains(text, "#pragma once"));
    MHF_CHECK(contains(text, "namespace mhf::psp::generated::test_program_region_data {"));
    MHF_CHECK(contains(text, "inline constexpr std::optional<std::uint32_t> mapped_entry = 0x08800100u;"));
    MHF_CHECK(contains(text, "inline constexpr std::optional<std::uint32_t> unmapped_entry = std::nullopt;"));

    // Same entries: the file is left as it is, so builds that include it are not redone.
    const auto written = fs::last_write_time(path);
    emit_region_data("test_program", entries, out);
    MHF_CHECK(fs::last_write_time(path) == written);

    bool refused = false;
    try {
        emit_region_data("test_program", {{"2nd-entry", 0x08800100u}}, out);
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    MHF_CHECK(refused);

    // Instruction patches ([patches]): every kind read, with its module and address; an entry that cannot be read is
    // refused; each kind only fits the instructions it can change.
    using mhf::psp::recomp::InstructionPatch;
    using mhf::psp::recomp::patch_mismatch;
    using mhf::psp::recomp::region_patches;
    const auto patched = dir.path / "regions" / "patched_region" / "symbols.toml";
    write(patched, "[patches]\nclear_flag_test = \"lobby_task.ovl 0x09AA2F3C immediate 0\"\n"
                   "skip_branch = \"executable 0x08804010 never\" # comment\n"
                   "host_step = \"executable 0x08804020 call\"\n");
    const auto patches = region_patches(patched);
    MHF_CHECK(patches.size() == 3);
    for (const auto &p : patches) {
        if (p.patch.name == "clear_flag_test") {
            MHF_CHECK(p.module == "lobby_task.ovl" && p.address == 0x09AA2F3Cu);
            MHF_CHECK(p.patch.kind == InstructionPatch::Kind::Immediate && p.patch.immediate == 0);
        } else if (p.patch.name == "skip_branch") {
            MHF_CHECK(p.module == "executable" && p.address == 0x08804010u);
            MHF_CHECK(p.patch.kind == InstructionPatch::Kind::Never);
        } else {
            MHF_CHECK(p.patch.name == "host_step" && p.module == "executable" && p.address == 0x08804020u);
            MHF_CHECK(p.patch.kind == InstructionPatch::Kind::Call);
        }
    }
    for (const char *bad : {"\"lobby_task.ovl 0x09AA2F3C immediate\"", "\"lobby_task.ovl 0x09AA2F3C sometimes\"",
                            "\"lobby_task.ovl 0x09AA2F3C immediate 0x10000\"", "\"0x09AA2F3C never\"",
                            "\"executable 0x08804020 call 1\""}) {
        write(patched, std::string("[patches]\nbad = ") + bad + "\n");
        bool rejected = false;
        try {
            (void)region_patches(patched);
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        MHF_CHECK(rejected);
    }
    // Guarded words ([guards]): a module and one or more addresses; an entry without either is refused.
    using mhf::psp::recomp::region_guards;
    const auto guarded = dir.path / "regions" / "guarded_region" / "symbols.toml";
    write(guarded, "[guards]\noption_hooks = \"option_task.ovl 0x09A5AE14 0x09A5AE18\" # comment\n"
                   "boot = \"executable 0x08804010\"\n");
    const auto guards = region_guards(guarded);
    MHF_CHECK(guards.size() == 2);
    for (const auto &g : guards) {
        if (g.module == "option_task.ovl") {
            MHF_CHECK(g.addresses == (std::vector<std::uint32_t>{0x09A5AE14u, 0x09A5AE18u}));
        } else {
            MHF_CHECK(g.module == "executable" && g.addresses == std::vector<std::uint32_t>{0x08804010u});
        }
    }
    for (const char *bad : {"\"option_task.ovl\"", "\"0x09A5AE14\"", "\"option_task.ovl 0x09A5AE14 later\""}) {
        write(guarded, std::string("[guards]\nbad = ") + bad + "\n");
        bool rejected = false;
        try {
            (void)region_guards(guarded);
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        MHF_CHECK(rejected);
    }

    InstructionPatch immediate;
    immediate.kind = InstructionPatch::Kind::Immediate;
    InstructionPatch never;
    never.kind = InstructionPatch::Kind::Never;
    const auto andi = psprecomp::decode_allegrex(0x30420020u);  // andi v0, v0, 0x20
    const auto bne = psprecomp::decode_allegrex(0x1440015Fu);   // bne v0, zero, +0x15F
    const auto b = psprecomp::decode_allegrex(0x10000004u);     // beq zero, zero (always taken)
    const auto lw = psprecomp::decode_allegrex(0x8E62004Cu);    // lw v0, 0x4C(s3)
    MHF_CHECK(patch_mismatch(andi, immediate).empty());
    MHF_CHECK(!patch_mismatch(lw, immediate).empty());
    MHF_CHECK(!patch_mismatch(bne, immediate).empty());
    MHF_CHECK(patch_mismatch(bne, never).empty());
    MHF_CHECK(!patch_mismatch(b, never).empty());
    MHF_CHECK(!patch_mismatch(andi, never).empty());
    InstructionPatch call;
    call.kind = InstructionPatch::Kind::Call;
    MHF_CHECK(patch_mismatch(andi, call).empty() && patch_mismatch(lw, call).empty() && patch_mismatch(bne, call).empty());

    // A post-JAL observer is tied to one call and its exact expected target.
    using namespace mhf::psp::recomp;
    write(patched, "[patches]\nobserve = \"executable 0x08000000 after-call 0x08000100\"\n");
    const auto observers = region_patches(patched);
    MHF_CHECK(observers.size() == 1);
    if (observers.size() == 1) {
        const auto &observer = observers[0].patch;
        MHF_CHECK(observer.kind == InstructionPatch::Kind::AfterCall && observer.expected_target == 0x08000100u);
        const auto jal = psprecomp::decode_allegrex(0x0e000040u);
        MHF_CHECK(patch_mismatch(jal, observer, 0x08000000u).empty());
        MHF_CHECK(!patch_mismatch(psprecomp::decode_allegrex(0x0e000044u), observer, 0x08000000u).empty());
        MHF_CHECK(!patch_mismatch(jal, observer, 0x18000000u).empty());
        MHF_CHECK(!patch_mismatch(andi, observer, 0x08000000u).empty());
        psprecomp::GuestMemory memory;
        constexpr std::uint32_t caller = 0x08000000u, callee = 0x08000100u;
        memory.store32(caller, 0x0e000040u); // synthetic JAL
        memory.store32(caller + 4u, 0x24840001u); // addiu a0, a0, 1 in delay slot
        memory.store32(caller + 8u, 0x03e00008u);
        memory.store32(caller + 12u, 0u);
        memory.store32(callee, 0x03e00008u);
        memory.store32(callee + 4u, 0u);
        ProgramInput input;
        input.memory = &memory;
        input.code = {{caller, caller + 16u}, {callee, callee + 8u}};
        input.extra_entries = {caller};
        input.patches[caller] = observer;
        EmitOptions options;
        options.program_name = "observer_test";
        options.entry = caller;
        options.parts = 1;
        options.code_start = caller;
        options.code_end = callee + 8u;
        emit_program(input, analyze(input), options, out);
        const auto emitted = read(out / "observer_test_part0.cpp");
        const auto call_at = emitted.find("f_08000100(rt, ctx);");
        const auto check_at = emitted.find("if (ctx.gpr[31] != 0x08000008u) goto RETURN_MISMATCH;");
        const auto observe_at = emitted.find("abi::find_hook(rt, \"observe\")");
        const auto continuation_at = emitted.find("goto L_08000008;", observe_at);
        MHF_CHECK(call_at != std::string::npos && check_at != std::string::npos &&
                  observe_at != std::string::npos && continuation_at != std::string::npos);
        MHF_CHECK(call_at < check_at && check_at < observe_at && observe_at < continuation_at);
        // No interpreter pre-instruction hook entry for an AOT-only observer.
        MHF_CHECK(!contains(read(out / "observer_test_table.cpp"), "\"observe\""));
    }
    for (const char *target : {"", "0x0", "0x08000102", "0x100000000", "0x08000100 extra", "0x08000100junk"}) {
        write(patched, std::string("[patches]\nbad = \"executable 0x08000000 after-call ") + target + "\"\n");
        bool rejected = false;
        try { (void)region_patches(patched); } catch (const std::invalid_argument &) { rejected = true; }
        MHF_CHECK(rejected);
    }
    for (const char *site : {"0x0", "0x08000002", "0x108000000", "0x08000000junk"}) {
        write(patched, std::string("[patches]\nbad = \"executable ") + site + " after-call 0x08000100\"\n");
        bool rejected = false;
        try { (void)region_patches(patched); } catch (const std::invalid_argument &) { rejected = true; }
        MHF_CHECK(rejected);
    }

    return mhf::test::finish("region_data");
}
