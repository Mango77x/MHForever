"""Puts the recompiled program and modules together as one program's sources.

Modules that share an address get their functions renamed ovN_..., and their places in the function table go to a function
that asks which of them the game has loaded there."""
import re
import zlib

# Functions go into a fixed number of files, picked by a hash of the function's file name and with only the declarations
# each file uses: a changed or new function builds one file again and not the whole program.
BUNDLES = 640
HEAD = ('#include <stdexcept>\n#include "ps2_runtime_macros.h"\n#include "ps2_runtime.h"\n#include "ps2_syscalls.h"\n'
        '#include "ps2_stubs.h"\n\n')
TABLE = re.compile(r"g_ps2RecompiledFunctionTable\[(\d+)\] = (\w+);")
TOKEN = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
# Every generated function's name ends in _0x<address> (sub_..., entry_..., or a library's name such as sceVu0CopyMatrix_0x...).
NAME = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*?_0x[0-9a-fA-F]+)\b")
REGION = '''// Which modules a region has held, the last one first, and where each one ended. A module loaded over a longer one leaves
// the longer one's end in memory, and the game still returns into it (Quit in the village does).
struct Region {
    uint32_t index[4] = {}, end[4] = {};
    void loaded(const uint8_t* header) {
        uint32_t h[8]; std::memcpy(h, header, 8);
        if (h[1] == index[0] || h[0] != 0x336f574du) return;
        std::memcpy(h, header, sizeof h);
        int at = 1;
        while (at < 3 && index[at] != h[1]) ++at;
        for (; at > 0; --at) { index[at] = index[at - 1]; end[at] = end[at - 1]; }
        index[0] = h[1]; end[0] = h[6] + h[5]; // its text, data and zeroed memory
    }
    uint32_t at(uint32_t pc) const { // the module whose code is at pc
        for (int i = 0; i < 4 && index[i]; ++i) if (pc < end[i]) return index[i];
        return 0;
    }
};
'''


def read_table(path):
    text = path.read_text(encoding="utf8")
    base = int(re.search(r"TableBase = (0x[0-9a-f]+)u", text).group(1), 16)
    return base, [(base + 4 * int(i), function) for i, function in TABLE.findall(text)]


def sources(folder):
    for path in folder.iterdir():
        if path.suffix == ".cpp" and path.name != "register_functions.cpp":
            yield path.name, path.read_text(encoding="utf8")


def merge(main_dir, module_dirs, modules):
    """file name -> text. `main_dir`: the recompiler's output for the program; `module_dirs`: number -> that of a module."""
    bundles = [[] for _ in range(BUNDLES)]

    def add_source(name, text):
        lines = [l for l in text.splitlines() if not l.startswith("#include") and not l.lstrip().startswith("// 0x")]
        bundles[zlib.crc32(name.encode()) % BUNDLES].append((name, "\n".join(lines)))

    for name, text in sources(main_dir):
        add_source(name, text)
    main_base, main_entries = read_table(main_dir / "register_functions.cpp")
    headers = ("ps2_recompiled_functions.h", "ps2_recompiled_stubs.h")
    declarations = {h: (main_dir / h).read_text(encoding="utf8").splitlines() for h in headers}

    regions = {}  # address -> {module: {address: function}}
    for n, folder in module_dirs.items():
        for name, text in sources(folder):
            add_source(f"ov{n}_{name}", NAME.sub(rf"ov{n}_\1", text))
        for h in headers:
            lines = (folder / h).read_text(encoding="utf8").splitlines()
            declarations[h] += [NAME.sub(rf"ov{n}_\1", l) for l in lines if l.startswith("void ")]
        _, entries = read_table(folder / "register_functions.cpp")
        regions.setdefault(modules[n].address, {})[n] = {a: f"ov{n}_{function}" for a, function in entries}

    declared = {}
    for l in declarations[headers[0]] + declarations[headers[1]]:
        if m := re.match(r"void\s+(\w+)\s*\(", l):
            declared[m.group(1)] = l
    files = {}
    for i, parts in enumerate(bundles):
        body = "\n\n".join(text for _, text in sorted(parts))
        used = sorted(set(TOKEN.findall(body)) & declared.keys())
        files[f"g{i:03}.cpp"] = HEAD + "\n".join(declared[u] for u in used) + "\n\n" + body + "\n"
    files["register_functions.cpp"] = table(main_base, main_entries, regions, declared, modules)
    return files


def table(main_base, main_entries, regions, declared, modules):
    end = max([a + 4 for a, _ in main_entries] + [modules[n].end for members in regions.values() for n in members])
    slots = (end - main_base) // 4
    out = ['#include "ps2_runtime.h"', '#include "ps2_stubs.h"',
           '#include "ps2_syscalls.h"', "#include <cstring>", "#include <iostream>", "",
           f"extern const uint32_t g_ps2RecompiledFunctionTableBase = {main_base:#x}u;",
           f"extern const uint32_t g_ps2RecompiledFunctionTableEnd = {end:#x}u;",
           f"extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = {slots}u;",
           f"PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[{slots}u] = {{}};", "", *declared.values(), "", "namespace {"]
    out.append(REGION.rstrip())
    for base, members in sorted(regions.items()):
        # Text end, or further when code sits past it (patch code inside a module's data part).
        top = max(max(modules[n].end, max(entries) + 4) for n, entries in members.items())
        count = (top - base) // 4
        for n, entries in members.items():
            out.append(f"PS2Runtime::RecompiledFunction g_ov{n}[{count}u] = {{}};")
        out.append(f"void ovl_dispatch_{base:x}(uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {{")
        out.append(f"    static Region region; region.loaded(rdram + {base:#x}u);")
        out.append("    PS2Runtime::RecompiledFunction* table = nullptr;")
        out.append("    switch (region.at(ctx->pc)) {")
        for n in members:
            out.append(f"        case {n}u: table = g_ov{n}; break;")
        out.append("        default: break; }")
        out.append(f"    const uint32_t slot = (ctx->pc - {base:#x}u) >> 2;")
        out.append(f"    if (table && slot < {count}u && table[slot]) {{ table[slot](rdram, ctx, runtime); return; }}")
        out.append(f'    std::cerr << "[mhdos] no code for pc 0x" << std::hex << ctx->pc << " in overlay region {base:#x} (loaded index "'
                   ' << std::dec << region.index[0] << ")" << std::endl;')
        out.append("    runtime->reportMissingFunction(rdram, ctx, ctx->pc, 0u, PS2Runtime::GuestBranchKind::IndirectJump, \"overlay\");")
        out.append("}")
    # Table contents as data arrays (a constructor with ~400k statements compiles very slowly).
    out.append("struct Slot { PS2Runtime::RecompiledFunction* table; uint32_t slot; PS2Runtime::RecompiledFunction fn; };")
    out.append("const Slot kSlots[] = {")
    for addr, fn in main_entries:
        out.append(f"    {{g_ps2RecompiledFunctionTable, {(addr - main_base) // 4}u, {fn}}},")
    for base, members in sorted(regions.items()):
        covered = set()
        for n, entries in members.items():
            for addr, fn in entries.items():
                out.append(f"    {{g_ov{n}, {(addr - base) // 4}u, {fn}}},")
                covered.add(addr)
        for addr in sorted(covered):
            out.append(f"    {{g_ps2RecompiledFunctionTable, {(addr - main_base) // 4}u, ovl_dispatch_{base:x}}},")
    out.append("};")
    out.append("struct Init { Init() { for (const Slot& s : kSlots) s.table[s.slot] = s.fn;")
    out += ["} };", "static const Init g_init;", "}", ""]
    return "\n".join(out)
