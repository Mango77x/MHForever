"""What each recompiled function was made from, so that the game program knows the ones a mod changed (docs/23-mods.md,
section 10): code_prints.cpp, and a way into the modules' tables in register_functions.cpp."""
import re
import struct

# The console's libraries for its devices and its kernel, which the runtime does itself. Those of maths and text are like any other.
SYSTEM = re.compile(r"ps2_syscalls::|ps2_stubs::(?!sceVu0|__divdi3|__ieee754|__kernel|atan|fabs|floor|mem(?:chr|clr|cmp|cpy|move|set)|rand|str|tan|vsprintf)")


def print_of(words):
    """FNV-1a over 32-bit words, as platforms/ps2/changed_code.cpp has it."""
    h = 0x811C9DC5
    for w in words:
        h = ((h ^ w) * 0x01000193) & 0xFFFFFFFF
    return h


def add_prints(files, discs):
    """`discs`: the copies the program serves, the one it was made from first."""
    text = files["register_functions.cpp"]
    copies = [{0: d.program_memory(), **{n: (m.address, m.data) for n, m in d.modules.items()}} for d in discs]
    copies *= 3 - len(copies)  # the runtime has room for two
    base = int(re.search(r"TableBase = (0x[0-9a-f]+)u", text).group(1), 16)
    tables = {}
    for table, slot, function in re.findall(r"\{(g_\w+), (\d+)u, (\w+)\}", text):
        if not function.startswith("ovl_dispatch"):
            tables.setdefault(table, []).append((int(slot), function))

    system = set()
    for name, source in files.items():
        if re.fullmatch(r"g\d+\.cpp", name):
            for part in source.split("\nvoid ")[1:]:
                if SYSTEM.search(part.split("\n}\n")[0]):
                    system.add(part[:part.index("(")])

    out = ["// Made by games/mhdos/tools/code_prints.py.", '#if __has_include("runtime/ps2_changed_code.h")', '#include "runtime/ps2_changed_code.h"', "",
           "PS2Runtime::RecompiledFunction ps2CodeEntry(uint32_t module, uint32_t address); // register_functions.cpp", "", "namespace {"]
    rows = []
    for table, entries in sorted(tables.items()):
        index = 0 if table == "g_ps2RecompiledFunctionTable" else int(table.removeprefix("g_ov"))
        address = base if index == 0 else copies[0][index][0]
        entries.sort()
        starts = [e for i, e in enumerate(entries) if i == 0 or e[1] != entries[i - 1][1]]
        end = max(c[index][0] + len(c[index][1]) for c in copies)
        # A module's code ends where its header says; the program's, after its last function.
        if index:
            end = max(address + struct.unpack_from("<I", copies[0][index][1], 12)[0], address + 4 * (entries[-1][0] + 1))
        else:
            end = min(end, 0x1C8600)
        lines = []
        for i, (slot, function) in enumerate(starts):
            first = address + 4 * slot
            last = address + 4 * starts[i + 1][0] if i + 1 < len(starts) else max(end, first + 4)
            prints = []
            for copy in copies:
                where, data = copy[index]
                prints.append(print_of(struct.unpack_from(f"<{(last - first) // 4}I", data, first - where)))
            lines.append(f"    {{{first:#x}u, {(last - first) // 4}u, {{{', '.join(hex(p) + 'u' for p in prints)}}}, {'true' if function in system else 'false'}}},")
        out += [f"const Ps2CodeFunction k{index}[] = {{", *lines, "};"]
        rows.append((index, address, end, len(starts)))
        print(f"module {index}: {address:#x}-{end:#x}, {len(starts)} functions, {sum(f in system for _, f in starts)} of the system")
    out += ["const Ps2CodeModule kModules[] = {", *[f"    {{{i}u, {a:#x}u, {e:#x}u, k{i}, {n}u}}," for i, a, e, n in rows], "};", "}", "",
            "Ps2Code ps2GameCode() { return {kModules, sizeof kModules / sizeof kModules[0], ps2CodeEntry}; }", "#endif", ""]
    files["code_prints.cpp"] = "\n".join(out)

    text = text.rstrip("\n") + "\n"
    cases = "".join(f"        case {i}u: return slot < sizeof g_ov{i} / sizeof g_ov{i}[0] ? g_ov{i}[slot] : nullptr;\n" for i, *_ in rows if i)
    bases = "".join(f"        case {i}u: base = {a:#x}u; break;\n" for i, a, *_ in rows if i)
    text += f"""
// The function a module (0: the program) has at an address.
PS2Runtime::RecompiledFunction ps2CodeEntry(uint32_t module, uint32_t address) {{
    uint32_t base = g_ps2RecompiledFunctionTableBase;
    switch (module) {{
{bases}        default: break; }}
    if (address < base) return nullptr;
    const uint32_t slot = (address - base) >> 2;
    switch (module) {{
{cases}        default: return slot < g_ps2RecompiledFunctionTableSlotCount ? g_ps2RecompiledFunctionTable[slot] : nullptr; }}
}}
"""
    files["register_functions.cpp"] = text
