#include "changed_code.hpp"

#include <algorithm>
#include <bitset>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>

#include "interpreter.hpp"

namespace mhf::ps2 {

namespace {

constexpr std::uint32_t kRam = 32u * 1024u * 1024u;
constexpr std::uint32_t kFirstCode = 0x80000u; // below it is the console's own system

struct Region {
    std::uint32_t first;             // where the game loads its modules, one over another
    const Ps2CodeModule* module = nullptr; // the one there now
};

struct Watch {
    Ps2Code code;
    std::uint8_t* memory;
    PatchedMemory patched;
    std::vector<PatchGroup> patches;
    const Ps2CodeModule* program = nullptr;
    std::vector<Region> regions; // the highest first
    std::bitset<kRam / 4> known;   // functions already compared
    std::bitset<kRam / 4> changed; // those that are not what they were
    unsigned told = 0;
};
std::unique_ptr<Watch> g_watch;

std::uint32_t word_at(std::uint32_t address) {
    std::uint32_t word = 0;
    std::memcpy(&word, g_watch->memory + address, 4);
    return word;
}

// FNV-1a over 32-bit words, as the program's list has them (games/mhdos/tools/code_prints.py).
std::uint32_t print_of(std::uint32_t first, std::uint32_t words) {
    std::uint32_t print = 0x811C9DC5u;
    for (std::uint32_t i = 0; i < words; ++i) print = (print ^ word_at(first + i * 4u)) * 0x01000193u;
    return print;
}

const Ps2CodeFunction* function_at(const Ps2CodeModule& module, std::uint32_t address) {
    const Ps2CodeFunction* const end = module.functions + module.count;
    const Ps2CodeFunction* f = std::upper_bound(module.functions, end, address, [](std::uint32_t a, const Ps2CodeFunction& b) { return a < b.first; });
    if (f == module.functions) return nullptr;
    --f;
    return address < f->first + f->words * 4u ? f : nullptr;
}

void forget(std::uint32_t first, std::uint32_t last) {
    for (std::uint32_t at = first; at < last; at += 4u) {
        g_watch->known.reset(at / 4u);
        g_watch->changed.reset(at / 4u);
    }
}

void apply_patches(bool start);

// The module an address belongs to now.
const Ps2CodeModule* module_at(std::uint32_t address) {
    for (Region& region : g_watch->regions) {
        if (address < region.first) continue;
        if (word_at(region.first) == 0x336F574Du) { // "MWo3"
            const std::uint32_t index = word_at(region.first + 4u);
            if (region.module == nullptr || region.module->index != index) {
                for (const Ps2CodeModule *m = g_watch->code.modules, *end = m + g_watch->code.count; m != end; ++m) {
                    if (m->index != index || m->first != region.first || address >= m->last) continue;
                    region.module = m;
                    forget(m->first, m->last);
                    apply_patches(false); // the game would run it for a frame without them
                }
            }
        }
        // Past its end is the end of the one before it, which the game still returns into.
        return region.module != nullptr && address < region.module->last ? region.module : nullptr;
    }
    return g_watch->program != nullptr && address >= g_watch->program->first && address < g_watch->program->last ? g_watch->program : nullptr;
}

// To compare the interpreter with the recompiled code: MHF_FROM_MEMORY=<first>-<last>, in hexadecimal, runs that part so.
bool compared(std::uint32_t function) {
    static const auto range = [] {
        std::pair<std::uint32_t, std::uint32_t> out{};
        if (const char* v = std::getenv("MHF_FROM_MEMORY")) (void)std::sscanf(v, "%x-%x", &out.first, &out.second);
        return out;
    }();
    return function >= range.first && function < range.second;
}

// Compares the function at an address with what it was made from.
void compare(const Ps2CodeModule& module, std::uint32_t address) {
    const Ps2CodeFunction* const f = function_at(module, address);
    if (f == nullptr) {
        g_watch->known.set(address / 4u);
        return;
    }
    const std::uint32_t last = f->first + f->words * 4u;
    for (const PatchGroup& group : g_watch->patches) {
        for (const PatternPatch& pattern : group.patterns) g_watch->patched.apply(pattern, f->first, last);
    }
    const std::uint32_t print = print_of(f->first, f->words);
    const bool changed = !f->system && (compared(f->first) || std::ranges::find(f->prints, print) == std::end(f->prints));
    for (std::uint32_t at = f->first; at < last; at += 4u) {
        g_watch->known.set(at / 4u);
        g_watch->changed.set(at / 4u, changed);
    }
    if (changed && ++g_watch->told <= 40) std::fprintf(stderr, "[mods] the code at %08X is a mod's (module %u)\n", f->first, module.index);
}

void look_again() {
    for (const std::uint32_t address : g_watch->patched.take_changed()) {
        if (!g_watch->known.test(address / 4u)) continue;
        const Ps2CodeModule* const module = module_at(address);
        const Ps2CodeFunction* const f = module != nullptr ? function_at(*module, address) : nullptr;
        if (f != nullptr) forget(f->first, f->first + f->words * 4u);
    }
}

void apply_patches(bool start) {
    for (const PatchGroup& group : g_watch->patches) g_watch->patched.apply(group.patches, start);
    look_again();
}

} // namespace

void watch_code(PS2Runtime& runtime, const Ps2Code& code, std::vector<PatchGroup> patches) {
    std::uint8_t* const memory = runtime.memory().getRDRAM();
    g_watch.reset(new Watch{code, memory, PatchedMemory({memory, kRam}), std::move(patches), nullptr, {}, {}, {}});
    for (std::size_t i = 0; i < code.count; ++i) {
        const Ps2CodeModule& m = code.modules[i];
        if (m.index == 0) g_watch->program = &m;
        else if (std::ranges::find(g_watch->regions, m.first, &Region::first) == g_watch->regions.end()) g_watch->regions.push_back({m.first});
    }
    std::ranges::sort(g_watch->regions, std::ranges::greater{}, &Region::first);
    apply_patches(true);
    ps2SetChangedCode(runs_from_memory, interpret);
}

void patch_frame() {
    if (g_watch != nullptr) apply_patches(false);
}

bool known_changed(std::uint32_t address) {
    address &= 0x1FFFFFFFu;
    return g_watch != nullptr && address < kRam && address % 4u == 0 && g_watch->changed.test(address / 4u);
}

bool runs_from_memory(std::uint32_t address) {
    address &= 0x1FFFFFFFu;
    if (g_watch == nullptr || address < kFirstCode || address >= kRam || address % 4u != 0) return false;
    const Ps2CodeModule* const module = module_at(address);
    if (module == nullptr) {
        // Recompiled in a module that is no longer whole, or a mod's where the game has none. Nothing is not code.
        const auto entry = g_watch->code.entry(0, address);
        return entry == nullptr && (word_at(address) != 0 || (address + 4u < kRam && word_at(address + 4u) != 0));
    }
    if (!g_watch->known.test(address / 4u)) compare(*module, address);
    return g_watch->changed.test(address / 4u) || g_watch->code.entry(module->index, address) == nullptr;
}

} // namespace mhf::ps2
