#!/usr/bin/env python3
"""Developer-only: prepares Dos for a local build (docs/22-mhdos.md, section 5).

1. Takes the program and the code modules out of the developer's own image, the one with the English patch.
2. Recompiles each with PS2Recomp's recompiler, which is built from its own repository.
3. Puts them together as one program that serves both copies, with the vector unit's programs.

Everything is written under user_data/ (git-ignored). Then configure CMake with -DMHF_MHDOS_GENERATED=<printed folder>.

usage: games/mhdos/tools/prepare.py --english <image.iso> --japanese <image.iso> --recompiler <ps2_recomp>

The code is made from the English copy (version 1.03 of the patch), and is the same whether or not the Japanese one is
given. Without it, the program takes the few functions in which the copies differ for a mod's when the Japanese copy is
played, and runs them slower: give it for a build that others will use.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tomllib

import both_copies
import code_prints
import dos_disc
import merge
import vu1_programs

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parents[2]
REGIONS = TOOLS.parent / "regions"
ENGLISH, JAPANESE = "SLPM-66280-EN", "SLPM-66280"


def open_copy(path, region):
    """The image, if it is the copy that `region` describes."""
    try:
        disc = dos_disc.Disc(path)
    except (OSError, KeyError, ValueError) as error:
        sys.exit(f"error: {path}: {error}")
    expected = tomllib.loads((REGIONS / region / "region.toml").read_text(encoding="utf8"))
    if hashlib.sha1(disc.program).hexdigest() != expected["dev_executable"]["sha1"] or disc.code_sha1() != expected["code_overlays"]["sha1"]:
        sys.exit(f"error: {path} is not the copy of {region}: its code is another one")
    return disc


def ranges(text):
    """The "a b c-d" of modules.toml: [first, last) of each, up to the next one where it does not say."""
    places = [[int(x, 16) for x in place.split("-")] for place in text.split()]
    return [(p[0], p[1] if len(p) > 1 else places[i + 1][0]) for i, p in enumerate(places)]


def words(module, address, count):
    """Of a module's memory: the program's or a module's own."""
    where, data = module
    return [int.from_bytes(data[at:at + 4], "little") for at in range(address - where, address - where + 4 * count, 4)]


def write_config(folder, about, memory):
    """The recompiler's own files for one module; the path of its configuration."""
    n = about["number"]
    functions = ranges(about["functions"])
    rows = [f"sub_{first:08X},{first:#x},{last:#x},{last - first}" for first, last in functions]
    (folder / f"map{n}.csv").write_text("\n".join(["Name,Start,End,Size", *rows]) + "\n", encoding="utf8")

    def names(key):
        pairs = [pair.split("@") for pair in about.get(key, "").split()]
        return ["[", *[f'  "{name}@0x{int(at, 16):08X}",' for name, at in pairs], "]"]

    lines = ["[general]", f'input = "{(folder / f"module{n}.elf").as_posix()}"', f'ghidra_output = "{(folder / f"map{n}.csv").as_posix()}"',
             f'output = "{(folder / f"out{n}").as_posix()}/"', "single_file_output = false", "patch_syscalls = false", "patch_cop0 = true",
             "patch_cache = true", "stubs = " + "\n".join(names("stubs")), "entry_points = " + "\n".join(names("entry_points")), "skip = []"]
    if "device_access" in about:
        lines += ["[mmio]", *['"0x{}" = "0x{}"'.format(*pair.lower().split(":")) for pair in about["device_access"].split()]]
    if "jump_tables" in about:
        lines.append("[jump_tables]")
        for table in about["jump_tables"].split():
            at, count = int(table.split(":")[0], 16), int(table.split(":")[1])
            lines += ["[[jump_tables.table]]", f'address = "{at:#x}"', "entries = ["]
            lines += [f'  {{ index = {i}, target = "{target:#x}" }},' for i, target in enumerate(words(memory, at, count))] + ["]"]
    config = folder / f"module{n}.toml"
    config.write_text("\n".join(lines) + "\n", encoding="utf8")
    return config


def recompile(recompiler, config, out):
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir()
    log = config.with_suffix(".log")
    with open(log, "w", encoding="utf8") as f:
        done = subprocess.run([recompiler, str(config)], stdout=f, stderr=subprocess.STDOUT)
    if done.returncode or not (out / "register_functions.cpp").exists():
        sys.exit(f"error: the recompiler failed on {config.name}: see {log}")


def write_changed(folder, files):
    """Files with the same text keep their date, so that the next build does not make them again."""
    folder.mkdir(parents=True, exist_ok=True)
    written = 0
    for name, text in files.items():
        path = folder / name
        if not path.exists() or path.read_text(encoding="utf8") != text:
            path.write_text(text, encoding="utf8", newline="\n")
            written += 1
    for path in folder.glob("*.cpp"):
        if path.name not in files:
            path.unlink()
    return written


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--english", required=True, help="the image with version 1.03 of the English patch")
    p.add_argument("--japanese", help="the original image")
    p.add_argument("--recompiler", type=Path, help="PS2Recomp's ps2_recomp program")
    p.add_argument("--reuse", action="store_true", help="keep what the recompiler wrote the last time, and only put it together")
    a = p.parse_args()
    if not a.reuse and (not a.recompiler or not a.recompiler.exists()):
        p.error("--recompiler: give the path of ps2_recomp (docs/22-mhdos.md, section 5)")

    english = open_copy(a.english, ENGLISH)
    discs = [english] + ([open_copy(a.japanese, JAPANESE)] if a.japanese else [])
    user_data = Path(os.environ.get("MHF_USER_DATA", ROOT / "user_data"))
    work, generated = user_data / "mhdos-recompiler", user_data / "generated" / "mhdos" / "SLPM66280-EN"
    work.mkdir(parents=True, exist_ok=True)

    about = {m["number"]: m for m in tomllib.loads((TOOLS / "modules.toml").read_text(encoding="utf8"))["module"]}
    for n, module in about.items():
        if n:
            data = english.modules[n]
            (work / f"module{n}.elf").write_bytes(dos_disc.module_elf(english.program, data, ranges(module.get("code_in_data", ""))))
            memory = data.address, data.data
        else:
            (work / "module0.elf").write_bytes(english.program)
            memory = english.program_memory()
        config = write_config(work, module, memory)
        if not a.reuse:
            print(f"recompiling {module['name']}", flush=True)
            recompile(str(a.recompiler.resolve()), config, work / f"out{n}")

    files = merge.merge(work / "out0", {n: work / f"out{n}" for n in about if n}, english.modules)
    both_copies.serve_both(files)
    code_prints.add_prints(files, discs)
    files["vu1_compiled.cpp"] = vu1_programs.translate(english)
    files["vu1rt.h"] = (TOOLS / "vu1rt.h").read_text(encoding="utf8")
    written = write_changed(generated, files)
    print(f"\nGenerated code: {generated} ({written} of {len(files)} files changed)\n"
          f"Configure with: cmake --preset <preset> -DMHF_GAMES=mhdos -DMHF_MHDOS_GENERATED={generated} -DMHF_MHDOS_PROGRAM_NAME=mhdos-en")


if __name__ == "__main__":
    main()
