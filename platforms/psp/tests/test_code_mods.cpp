// Mods that change the game's code: their format (tools/code_mod.hpp) and what the runtime does with them
// (runtime/src/code_mods.hpp), on synthetic programs. No game data.
#include "code_mods.hpp"
#include "interpreter.hpp"
#include "kernel.hpp"

#include "mhf/psp/generated.hpp"
#include "check.hpp"

#include <array>
#include <initializer_list>
#include <map>
#include <string>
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

using mhf::mhfu::ModOption;

// The options of a [Settings], as mod.ini has them: "section/key" and its value.
std::vector<ModOption> read(const std::map<std::string, std::string> &ini, std::string &problem) {
    return mhf::mhfu::read_mod_options([&](std::string_view section, std::string_view key) {
        const auto it = ini.find(std::string(section) + "/" + std::string(key));
        return it == ini.end() ? std::string() : it->second;
    }, problem);
}

const std::map<std::string, std::string> kIni{
    {"Settings/Items", "on;speed;side;"},
    {"Setting on/Type", "Switch"}, {"Setting on/Default", "1"}, {"Setting on/Label", "Turn"},
    {"Setting speed/Type", "Number"}, {"Setting speed/Format", "F32"}, {"Setting speed/Default", "0.25"}, {"Setting speed/Min", "-0.5"},
    {"Setting speed/Max", "2"}, {"Setting speed/Step", "0.05"}, {"Setting speed/ShownWith", "on"},
    {"Setting side/Type", "Choice"}, {"Setting side/Options", "Left; Right;Both"}, {"Setting side/Default", "2"}, {"Setting side/Live", "0"},
};

void test_options() {
    std::string problem;
    const auto options = read(kIni, problem);
    MHF_CHECK(problem.empty() && options.size() == 3);
    if (options.size() != 3) return;
    const ModOption &speed = options[1];
    MHF_CHECK(options[0].label == "Turn" && options[0].value == 1 && options[0].live);
    MHF_CHECK(speed.real && speed.decimals == 2 && speed.value == 25 && speed.min == -50 && speed.max == 200 && speed.step == 5);
    MHF_CHECK(speed.label == "speed" && speed.shown_with == "on");
    MHF_CHECK(options[2].choices == std::vector<std::string>({"Left", "Right", "Both"}) && options[2].value == 2 && !options[2].live);

    // As text and as the mod reads them.
    MHF_CHECK(mhf::mhfu::value_text(speed, 25) == "0.25" && mhf::mhfu::value_text(speed, -5) == "-0.05" && mhf::mhfu::value_text(options[0], 1) == "1");
    MHF_CHECK(mhf::mhfu::read_value(speed, "0.3") == 30 && mhf::mhfu::read_value(speed, "-0.50") == -50);
    for (const char *bad : {"", "nan", "inf", "2.01", "0.001", "1e1", "-", ".", "99999999999999999999"}) MHF_CHECK(!mhf::mhfu::read_value(speed, bad));
    MHF_CHECK(mhf::mhfu::value_bits(speed, 25) == 0x3E800000u && mhf::mhfu::value_bits(options[2], 2) == 2u);

    // One line each, there and back.
    for (const ModOption &o : options) {
        const auto back = mhf::mhfu::read_option_line(mhf::mhfu::option_line(o));
        MHF_CHECK(back && mhf::mhfu::option_line(*back) == mhf::mhfu::option_line(o));
        MHF_CHECK(back && back->value == o.value && back->choices == o.choices && back->label == o.label && back->live == o.live);
    }
    MHF_CHECK(!mhf::mhfu::read_option_line("") && !mhf::mhfu::read_option_line("on\t0\t0"));

    // A mistake in one leaves out all of them, and says which.
    const std::vector<std::pair<std::string, std::string>> mistakes{
        {"Settings/Items", "on;on"}, {"Settings/Items", "on;a b"}, {"Setting on/Type", "Slider"}, {"Setting on/Default", "2"},
        {"Setting speed/Format", ""}, {"Setting speed/Default", "3"}, {"Setting speed/Max", "nan"}, {"Setting speed/Step", "0"},
        {"Setting speed/Max", "-0.5"}, {"Setting speed/ShownWith", "side"}, {"Setting speed/Step", "0.00001"}, {"Setting side/Options", "Left"},
    };
    for (const auto &[key, value] : mistakes) {
        auto ini = kIni;
        ini[key] = value;
        MHF_CHECK(read(ini, problem).empty() && !problem.empty());
    }
    MHF_CHECK(read({}, problem).empty() && problem.empty()); // a mod without any
}

void test_options_in_memory() {
    Game g;
    auto &memory = g.rt.memory();
    std::string problem;
    const auto mod = g.mods.add_options({"turn", "Turn", read(kIni, problem)});
    MHF_CHECK(mod == 0u);
    if (!mod) return;
    Bytes own = words({kReturn, kNop, 0x4F46484Du, 0x31305450u, 0, 0});
    auto code = blocks(words({1, static_cast<std::uint32_t>(own.size()), 7}) + own);
    MHF_CHECK(mhf::mhfu::count_marks(code) == 1);
    g.mods.tell_options(*mod, code);
    const auto word = [&](std::size_t at) {
        const auto &b = code[0].bytes;
        return static_cast<std::uint32_t>(b[at] | b[at + 1] << 8 | b[at + 2] << 16) | static_cast<std::uint32_t>(b[at + 3]) << 24;
    };
    const std::uint32_t values = word(16);
    MHF_CHECK(word(20) == 3u && word(8) == 0x4F46484Du);
    MHF_CHECK(memory.load32(values) == 1u && memory.load32(values + 4) == 0x3E800000u && memory.load32(values + 8) == 2u);
    MHF_CHECK(memory.load32(values - 4) == 0u);
    g.mods.set_option(0, 1, 50);
    MHF_CHECK(memory.load32(values + 4) == 0x3F000000u && memory.load32(values - 4) == 1u);
    g.mods.set_option(0, 1, 50);  // the same: not a change
    g.mods.set_option(0, 1, 900); // outside its limits
    MHF_CHECK(memory.load32(values + 4) == 0x3F000000u && memory.load32(values - 4) == 1u);
    g.mods.set_option(0, 2, 0); // not live: kept for the next start
    MHF_CHECK(memory.load32(values + 8) == 2u && memory.load32(values - 4) == 1u && g.mods.options()[0].options[2].value == 0);

    auto two = blocks(words({1, static_cast<std::uint32_t>(own.size()), 7}) + own + words({1, static_cast<std::uint32_t>(own.size()), 8}) + own);
    MHF_CHECK(!mhf::mhfu::fill_mark(two, 1, 1)); // which of them?
}

// What we give the game is never where it may put its own: the 4 MB it borrows from the system.
void test_borrowed_memory() {
    Game g;
    for (int i = 0; i < 3; ++i) {
        const auto at = g.rt.allocate_kernel_block("ours", 0x100000u);
        MHF_CHECK(at && *at + 0x100000u <= Kernel::kVolatileStart);
    }
}

} // namespace

int main() {
    test_format();
    test_changes();
    test_hook();
    test_run();
    test_overlay();
    test_options();
    test_options_in_memory();
    test_borrowed_memory();
    return mhf::test::finish("test_code_mods");
}
