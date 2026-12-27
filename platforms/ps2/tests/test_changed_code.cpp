// Code a mod changed (changed_code.*, interpreter.*): what runs from memory, what runs recompiled, and how they call each other.
// The "recompiled code" here is written by hand, doing what generated code does.

#include "changed_code.hpp"
#include "interpreter.hpp"
#include "ps2_runtime_macros.h"

#include "check.hpp"

#include <cstring>
#include <memory>
#include <vector>

constexpr std::uint32_t kFirst = 0x100000, kSlots = 0x21000 / 4;
extern const std::uint32_t g_ps2RecompiledFunctionTableBase = kFirst;
extern const std::uint32_t g_ps2RecompiledFunctionTableEnd = kFirst + kSlots * 4;
extern const std::uint32_t g_ps2RecompiledFunctionTableSlotCount = kSlots;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[kSlots] = {};

namespace {

using namespace mhf::ps2;

// The program: `twice` at kTwice adds a0 to itself; `sum` at kSum adds twice(1) to twice(a0).
constexpr std::uint32_t kSum = 0x100000, kTwice = 0x100100, kEnd = 0x100200, kCave = 0x180000, kStack = 0x1F0000, kReturn = 0x100180;
constexpr std::uint32_t kModules = 0x120000;

const std::vector<std::uint32_t> kSumCode{
    0x27BDFFF0, // addiu sp, sp, -16
    0xFFBF0000, // sd ra, 0(sp)
    0x00008021, // addu s0, zero, zero
    0x0C040040, // jal twice
    0x00000000, // nop
    0x02028021, // addu s0, s0, v0
    0x2484FFFF, // addiu a0, a0, -1
    0x1C80FFFB, // bgtz a0, the jal
    0x00000000, // nop
    0x02001021, // addu v0, s0, zero
    0xDFBF0000, // ld ra, 0(sp)
    0x03E00008, // jr ra
    0x27BD0010, // addiu sp, sp, 16
};
const std::vector<std::uint32_t> kTwiceCode{0x03E00008, 0x00841021}; // jr ra; addu v0, a0, a0

int g_sums = 0, g_twices = 0, g_modules = 0;

void twice(std::uint8_t*, R5900Context* ctx, PS2Runtime*) {
    ++g_twices;
    SET_GPR_S32(ctx, 2, static_cast<std::int32_t>(GPR_U32(ctx, 4) * 2u));
    ctx->pc = GPR_U32(ctx, 31);
}

void sum(std::uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    ++g_sums;
    const std::uint32_t back = GPR_U32(ctx, 31);
    std::uint32_t total = 0;
    for (std::int32_t n = GPR_S32(ctx, 4); n > 0; --n) {
        SET_GPR_S32(ctx, 4, n);
        SET_GPR_U32(ctx, 31, kSum + 0x14);
        if (!runtime->dispatchGuestBranch(rdram, ctx, kTwice, kSum + 0xC, kSum + 0x14, PS2Runtime::GuestBranchKind::DirectCall, "JAL")) return;
        total += GPR_U32(ctx, 2);
    }
    SET_GPR_U32(ctx, 2, total);
    ctx->pc = back;
}

void module_code(std::uint8_t*, R5900Context* ctx, PS2Runtime*) {
    ++g_modules;
    ctx->pc = GPR_U32(ctx, 31);
}

PS2Runtime::RecompiledFunction entry(std::uint32_t module, std::uint32_t address) {
    if (module == 0) return address == kSum ? sum : address == kTwice ? twice : address == kModules + 0x40 ? module_code : nullptr;
    return module == 7 && address == kModules + 0x40 ? module_code : nullptr;
}

std::uint32_t print_of(const std::vector<std::uint32_t>& code, std::size_t words) {
    std::uint32_t h = 0x811C9DC5u;
    for (std::size_t i = 0; i < words; ++i) h = (h ^ (i < code.size() ? code[i] : 0u)) * 0x01000193u;
    return h;
}

struct Game {
    std::unique_ptr<PS2Runtime> runtime = std::make_unique<PS2Runtime>();
    std::vector<Ps2CodeFunction> functions, module_functions;
    std::vector<Ps2CodeModule> modules;

    Game() {
        MHF_CHECK(runtime->initialize());
        put(kSum, kSumCode);
        put(kTwice, kTwiceCode);
        const std::uint32_t all = (kTwice - kSum) / 4, rest = (kEnd - kTwice) / 4;
        functions = {{kSum, all, {print_of(kSumCode, all), 1}, false}, {kTwice, rest, {2, print_of(kTwiceCode, rest)}, false}};
        module_functions = {{kModules + 0x40, 4, {print_of({0x03E00008, 0}, 4), 0}, false}};
        modules = {{0, kSum, kEnd, functions.data(), functions.size()}, {7, kModules, kModules + 0x50, module_functions.data(), 1}};
    }
    void put(std::uint32_t at, const std::vector<std::uint32_t>& code) { std::memcpy(runtime->memory().getRDRAM() + at, code.data(), code.size() * 4); }
    void watch(const char* patches = "") { watch_code(*runtime, {modules.data(), modules.size(), entry}, read_pnach(patches)); }
    // As the runtime calls a function.
    std::uint32_t call(std::uint32_t address, std::uint32_t argument) {
        R5900Context& ctx = runtime->cpu();
        ctx.pc = address;
        SET_GPR_U32(&ctx, 4, argument);
        SET_GPR_U32(&ctx, 29, kStack);
        SET_GPR_U32(&ctx, 31, kReturn);
        const auto run = runs_from_memory(address) ? interpret : entry(0, address);
        run(runtime->memory().getRDRAM(), &ctx, runtime.get());
        MHF_CHECK((ctx.pc) == (kReturn));
        MHF_CHECK((GPR_U32((&ctx), 29)) == (kStack));
        return GPR_U32((&ctx), 2);
    }
};

void clear() { g_sums = g_twices = g_modules = 0; }

} // namespace

int main() {
    for (const std::uint32_t at : {kSum, kTwice, kModules + 0x40}) g_ps2RecompiledFunctionTable[(at - kFirst) / 4] = entry(0, at);
    // As it is: nothing runs from memory.
    {
        Game g;
        g.watch();
        clear();
        MHF_CHECK(!runs_from_memory(kSum) && !runs_from_memory(kTwice) && !runs_from_memory(kCave));
    }
    // The outer function changed: it runs from memory and calls the recompiled one. Three times twice(n) for 3, 2, 1, plus one.
    {
        Game g;
        g.watch("patch=0,EE,00100024,word,26020001\n"); // addiu v0, s0, 1
        clear();
        MHF_CHECK(runs_from_memory(kSum) && !runs_from_memory(kTwice));
        MHF_CHECK((g.call(kSum, 3)) == (13u));
        MHF_CHECK(g_sums == 0 && g_twices == 3);
    }
    // Code of the mod's own, where the game has none: `twice` jumps to it, and it goes back.
    {
        Game g;
        g.watch("patch=0,EE,00100100,word,08060000\n"  // j the cave
                "patch=0,EE,00100104,word,00000000\n"
                "patch=0,EE,00180000,word,00041080\n"  // sll v0, a0, 2
                "patch=0,EE,00180004,word,03E00008\n"
                "patch=0,EE,00180008,word,24420001\n"); // jr ra; addiu v0, v0, 1
        MHF_CHECK(runs_from_memory(kTwice) && runs_from_memory(kCave) && !runs_from_memory(kSum));
        MHF_CHECK((g.call(kTwice, 5)) == (21u));
    }
    // A patch of each frame, and one that puts the code back.
    {
        Game g;
        g.watch("patch=1,EE,D0190000,extended,00000001\npatch=1,EE,20100104,extended,00001021\n"   // v0 = 0
                "patch=1,EE,D0190000,extended,00000000\npatch=1,EE,20100104,extended,00841021\n");
        MHF_CHECK(!runs_from_memory(kTwice));
        g.put(0x190000, {1});
        patch_frame();
        MHF_CHECK(runs_from_memory(kTwice));
        MHF_CHECK((g.call(kTwice, 5)) == (0u));
        g.put(0x190000, {0});
        patch_frame();
        MHF_CHECK(!runs_from_memory(kTwice));
    }
    // A pattern, looked for when the function is called.
    {
        Game g;
        g.watch("dpatch=0,2,1,0,03E00008,4,00841021,4,24820007\n"); // addiu v0, a0, 7
        MHF_CHECK(!runs_from_memory(kSum) && runs_from_memory(kTwice));
        MHF_CHECK((g.call(kTwice, 5)) == (12u));
    }
    // One of the console's libraries: the runtime does it, whatever is in memory.
    {
        Game g;
        g.functions[1].system = true;
        g.watch("patch=0,EE,00100100,word,00000000\n");
        MHF_CHECK(!runs_from_memory(kTwice));
    }
    // A module: nothing before it is loaded, its own code, a mod's version of it, and its code again.
    {
        Game g;
        g.watch();
        const std::uint32_t at = kModules + 0x40;
        g.put(kModules, {0x336F574D, 7});
        g.put(at, {0x03E00008, 0, 0, 0});
        MHF_CHECK(!runs_from_memory(at));
        g.put(kModules, {0x336F574D, 9}); // one the program does not know
        g.put(kModules, {0, 0});
        g.put(at, {0x03E00008, 0x24020063, 0, 0}); // addiu v0, zero, 99
        g.watch();
        g.put(kModules, {0x336F574D, 7});
        MHF_CHECK(runs_from_memory(at));
        MHF_CHECK((g.call(at, 0)) == (99u));
    }
    return mhf::test::finish("ps2_changed_code");
}
