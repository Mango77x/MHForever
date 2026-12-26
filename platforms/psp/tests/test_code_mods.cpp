// Mods that change the game's code: their format (tools/code_mod.hpp) and what the runtime does with them
// (runtime/src/code_mods.hpp), on synthetic programs. No game data.
#include "code_mods.hpp"
#include "interpreter.hpp"

#include "mhf/psp/generated.hpp"
#include "check.hpp"

#include <array>
#include <initializer_list>
#include <string_view>

namespace {

using namespace mhf::psp;
using mhf::mhfu::CodeBlock;
using mhf::mhfu::read_code_mod;
using Bytes = std::vector<std::uint8_t>;

Bytes words(std::initializer_list<std::uint32_t> values) {
    Bytes out;
    for (const std::uint32_t v : values) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    return out;
}
Bytes operator+(Bytes a, const Bytes &b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
const Bytes kVersion{'0', '.', '0', '1'};

// MIPS, for the made-up mods.
constexpr std::uint32_t kReturn = 0x03E00008u, kNop = 0;
constexpr std::uint32_t addiu(std::uint32_t rt, std::uint32_t rs, std::uint32_t value) { return 9u << 26u | rs << 21u | rt << 16u | (value & 0xFFFFu); }
constexpr std::uint32_t lui(std::uint32_t rt, std::uint32_t value) { return 15u << 26u | rt << 16u | value; }
constexpr std::uint32_t sw(std::uint32_t rt, std::uint32_t base, std::uint32_t offset) { return 43u << 26u | base << 21u | rt << 16u | (offset & 0xFFFFu); }
constexpr std::uint32_t jump(std::uint32_t target) { return 2u << 26u | (target & 0x0FFFFFFFu) >> 2u; }
constexpr std::uint32_t kV0 = 2, kT0 = 8, kT1 = 9;

// "Recompiled" functions, as the generator writes them: v0 = 1, 2, 3, 4.
template <std::uint32_t entry, std::uint32_t value>
void function(Runtime &rt, Context &ctx) {
    if (abi::code_mods) [[unlikely]] { if (abi::run_changed(rt, ctx, entry)) return; }
    ctx.gpr[kV0] = value;
}
constexpr std::uint32_t kFirst = 0x08804000u, kSecond = 0x08804010u, kThird = 0x08804020u, kInOverlay = 0x09000040u;
const std::array<FunctionEntry, 3> kMain{{{kFirst, function<kFirst, 1>}, {kSecond, function<kSecond, 2>}, {kThird, function<kThird, 3>}}};
const std::array<FunctionEntry, 1> kOverlay{{{kInOverlay, function<kInOverlay, 4>}}};
// The first function's body goes on in the third's: a change there changes both.
const std::array<FunctionReach, 1> kReach{{{kFirst, kThird, kThird + 4}}};
const Program kMainProgram{"main", 0, 0, kMain, {}, kFirst, kFirst + 0x30u, -1, {}, kReach};
const Program kOverlayProgram{"overlay", 0, 0, kOverlay, {}, kInOverlay, kInOverlay + 0x40u, 7, {}, {}};

struct Game {
    Runtime rt{{}};
    CodeMods mods{rt};
    Context ctx{};

    Game() {
        rt.add_program(kMainProgram);
        rt.add_overlay(kOverlayProgram);
        for (std::uint32_t i = 0; i < 3; ++i) load(kFirst + 0x10u * i, i + 1);
        ctx.gpr[29] = 0x09F00000u;
    }
    void load(std::uint32_t at, std::uint32_t value) {
        rt.memory().store32(at, kReturn);
        rt.memory().store32(at + 4, addiu(kV0, 0, value));
    }
    std::uint32_t call(std::uint32_t address) {
        ctx.gpr[31] = 0x08000010u;
        rt.call(ctx, address);
        return ctx.gpr[kV0];
    }
};

void test_format() {
    const Bytes code = words({addiu(kV0, 0, 5), kReturn});
    const auto mod = read_code_mod(kVersion + words({0, kFirst, 4, 0x1234}) + words({1, 0x80000008u, 0x54534554u}) + code +
                                   words({2, kSecond, 0x02080004u}) + words({3, 8}) + code + words({0xFFFFFFFFu, 99}));
    MHF_CHECK(mod && mod->size() == 4);
    if (mod && mod->size() == 4) {
        const auto &m = *mod;
        MHF_CHECK(m[0].kind == CodeBlock::Kind::Patch && m[0].address == kFirst && m[0].bytes == words({0x1234}) && !m[0].run);
        MHF_CHECK(m[1].kind == CodeBlock::Kind::Main && m[1].id == 0x54534554u && m[1].bytes == code && m[1].run);
        MHF_CHECK(m[2].kind == CodeBlock::Kind::Hook && m[2].address == kSecond && m[2].offset == 4 && m[2].opcode == 8 && m[2].nops == 2);
        MHF_CHECK(m[3].kind == CodeBlock::Kind::Init && m[3].bytes == code && m[3].run);
    }
    // Without the version or the end, as files made to go over one of the game's are; and the oldest form.
    MHF_CHECK(read_code_mod(words({0, kFirst, 4, 1, 0, kSecond, 4, 2}))->size() == 2);
    const auto old = read_code_mod(words({kFirst, 4, 1, kSecond, 8, 2, 3, 0xFFFFFFFFu, 0}));
    MHF_CHECK(old && old->size() == 2 && (*old)[1].address == kSecond && (*old)[1].bytes == words({2, 3}));
    // Two bytes, as for a texture coordinate: the next block starts right after them.
    const auto half = read_code_mod(words({0, kFirst, 2}) + Bytes{0x90, 0} + words({0, kSecond, 4, 1, 0xFFFFFFFFu}));
    MHF_CHECK(half && half->size() == 2 && (*half)[0].bytes.size() == 2);

    const std::string_view text = "just a text file, not a mod";
    MHF_CHECK(!read_code_mod(Bytes(text.begin(), text.end())));
    MHF_CHECK(!read_code_mod({}));
    MHF_CHECK(!read_code_mod(kVersion));
    MHF_CHECK(!read_code_mod(kVersion + words({0xFFFFFFFFu})));
    MHF_CHECK(!read_code_mod(kVersion + words({0, kFirst, 400, 1}))); // cut short
    MHF_CHECK(!read_code_mod(kVersion + words({0, 0x00001000u, 4, 1}))); // outside the game's memory
    MHF_CHECK(!read_code_mod(kVersion + words({2, kFirst, 0x00FF0000u}))); // neither a jump nor a call
    MHF_CHECK(!read_code_mod(kVersion + words({0, kFirst, 0xFFFFFFFCu, 1})));
}

std::vector<CodeBlock> blocks(const Bytes &file) { return read_code_mod(kVersion + file).value(); }

void test_changes() {
    Game g;
    // `code_mods` is Runtime's own member in a game; here the hooks go through the object under test.
    MHF_CHECK(g.call(kFirst) == 1 && g.call(kSecond) == 2);
    g.mods.add(blocks(words({0, kSecond + 4, 4, addiu(kV0, 0, 20)})));
    MHF_CHECK(!g.mods.changed(kFirst) && g.mods.changed(kSecond) && !g.mods.changed(kThird));
    // Code two functions share.
    g.mods.add(blocks(words({0, kThird + 4, 4, addiu(kV0, 0, 30)})));
    MHF_CHECK(g.mods.changed(kFirst) && g.mods.changed(kThird));
    MHF_CHECK(g.rt.memory().load32(kThird + 4) == addiu(kV0, 0, 30));
}

void test_hook() {
    Game g;
    // A call goes to the mod's code, which adds 100 and goes back into the middle of the function.
    const Bytes own = words({addiu(kT0, 0, 100), jump(kSecond + 8), addiu(kV0, kT0, 2)});
    g.mods.add(blocks(words({1, static_cast<std::uint32_t>(own.size()), 0x54534554u}) + own + words({2, kSecond, 0x01080000u})));
    g.rt.memory().store32(kSecond + 8, kReturn);
    g.rt.memory().store32(kSecond + 12, kNop);
    MHF_CHECK(g.mods.changed(kSecond));
    interpret_call(g.rt, g.ctx, kSecond);
    MHF_CHECK(g.ctx.gpr[kV0] == 102);
    // The same mod twice is there once: its hook leads to the first.
    const std::uint32_t before = g.rt.memory().load32(kSecond);
    g.mods.add(blocks(words({1, static_cast<std::uint32_t>(own.size()), 0x54534554u}) + own + words({2, kSecond, 0x01080000u})));
    MHF_CHECK(g.rt.memory().load32(kSecond) == before);
}

void test_run() {
    Game g;
    // Code that runs by itself: it leaves a mark, and the game's registers are as they were.
    const Bytes own = words({lui(kT0, 0x0900), addiu(kT1, 0, 77), kReturn, sw(kT1, kT0, 0x1000)});
    g.mods.add(blocks(words({1, 0x80000000u | static_cast<std::uint32_t>(own.size()), 1}) + own));
    MHF_CHECK(g.rt.memory().load32(0x09001000u) == 0);
    g.ctx.gpr[kT0] = 5;
    g.mods.start(g.ctx);
    MHF_CHECK(g.rt.memory().load32(0x09001000u) == 77);
    MHF_CHECK(g.ctx.gpr[kT0] == 5 && g.ctx.gpr[29] == 0x09F00000u);
    g.rt.memory().store32(0x09001000u, 0);
    g.mods.start(g.ctx); // once
    MHF_CHECK(g.rt.memory().load32(0x09001000u) == 0);
}

void test_overlay() {
    Game g;
    g.mods.add_to_overlay(7, blocks(words({0, kInOverlay + 4, 4, addiu(kV0, 0, 40)})));
    g.mods.written(kInOverlay, 4); // not in memory yet: nobody's code
    MHF_CHECK(!g.mods.changed(kInOverlay));
    MHF_CHECK(g.rt.activate_overlay(7));
    g.load(kInOverlay, 4);
    g.mods.overlay_loaded(kOverlayProgram, &g.ctx);
    MHF_CHECK(g.mods.changed(kInOverlay));
    MHF_CHECK(g.rt.memory().load32(kInOverlay + 4) == addiu(kV0, 0, 40));

    // A whole overlay of the mod's: only what is different is changed code.
    Game other;
    MHF_CHECK(other.rt.activate_overlay(7));
    other.load(kInOverlay, 4);
    Bytes original(0x40, 0);
    original = original + words({kReturn, addiu(kV0, 0, 4)});
    other.mods.replace_overlay(7, kInOverlay - 0x40u, original);
    other.mods.overlay_loaded(kOverlayProgram, nullptr);
    MHF_CHECK(!other.mods.changed(kInOverlay));
    other.load(kInOverlay, 41);
    other.mods.overlay_loaded(kOverlayProgram, nullptr);
    MHF_CHECK(other.mods.changed(kInOverlay));
}

} // namespace

int main() {
    test_format();
    test_changes();
    test_hook();
    test_run();
    test_overlay();
    return mhf::test::finish("test_code_mods");
}
