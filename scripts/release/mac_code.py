#!/usr/bin/env python3
"""Compiles the games' recompiled code for Apple silicon on this PC (docs/33-macos-release.md).

  mac_code.py --zig <zig.exe> --out <folder> [--generated <folder>] [--code-3ds <title id>=<folder of C>]... [--jobs N]

The generated code never goes into the repository, and a program for macOS can only be linked on a Mac. So its compiled
form is made here with Zig's C and C++ compiler, and a runner links it with the rest (.github/workflows/macos.yml):

  <out>/generated/<copy>/    code.a and the headers a game program reads, as a folder of MHF_GENERATED_DIR
  <out>/code/<title id>.dylib   a 3DS title's code, a whole library already

What has not changed since the last time is not compiled again.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
TARGET = ["-target", "aarch64-macos.13.0"]
LOW = 0x40 if os.name == "nt" else 0  # IDLE_PRIORITY_CLASS: the PC stays usable
PS2 = ROOT / "third_party/ps2recomp"
# As mhf_add_psp_code (cmake/game_editions.cmake) and games/mhdos/CMakeLists.txt compile them.
PSP_INCLUDES = [ROOT / "platforms/psp/runtime/include", ROOT / "third_party/psprecomp/include"]
PSP_FLAGS = ["-std=c++20", "-w", "-O1", "-g0", "-ffp-contract=off", "-include", "mhf/psp/generated.hpp", "-include", "mhf/psp/resume.hpp"]
PS2_INCLUDES = [PS2 / "runtime/include", PS2 / "runtime/src/Kernel", PS2 / "iop/include", ROOT / "third_party/sse2neon"]
PS2_FLAGS = ["-std=c++20", "-w", "-O2", "-g0", "-ffast-math", "-fno-finite-math-only", "-fno-strict-aliasing", "-DUSE_SSE2NEON",
             "-DSSE2NEON_PRECISE_MINMAX=1", "-DPS2_RUNTIME_LOGS=1", "-DPS2X_ENABLE_IOP_RPC_TRACE=0", "-DPS2X_HAS_FFMPEG=0", "-DNDEBUG"]
for _header in ("ps2_runtime_macros.h", "ps2_runtime.h", "ps2_syscalls.h", "ps2_stubs.h"):
    PS2_FLAGS += ["-include", _header]
# 3dsrecomp's own (scripts/build_3ds_code_linux.sh).
CTR_FLAGS = ["-O2", "-ffp-contract=off", "-fno-math-errno", "-w", "-g0", "-fPIC", "-fvisibility=hidden"]


def headers_hash(folders: list[pathlib.Path]) -> str:
    digest = hashlib.sha256()
    for folder in folders:
        for header in sorted(p for p in folder.rglob("*") if p.suffix in (".h", ".hpp", ".inl", ".inc")):
            digest.update(header.relative_to(folder).as_posix().encode() + b"\0" + header.read_bytes())
    return digest.hexdigest()


def zig(args, *command: str) -> None:
    done = subprocess.run([str(args.zig), *command], capture_output=True, text=True, errors="replace", creationflags=LOW)
    if done.returncode != 0:
        raise RuntimeError((done.stderr or done.stdout)[-1500:])


def compile_all(args, name: str, folder: pathlib.Path, pattern: str, driver: str, flags: list[str], includes: list[pathlib.Path]) -> tuple[list[pathlib.Path], bool]:
    """The folder's sources as objects, the largest first, and whether any is new."""
    work = args.out / "objects" / name
    work.mkdir(parents=True, exist_ok=True)
    stamp = "\n".join([*TARGET, *flags, headers_hash([folder, *includes])])
    if not (work / "stamp.txt").is_file() or (work / "stamp.txt").read_text(encoding="utf-8") != stamp:
        for old in work.glob("*.o"):
            old.unlink()
        (work / "stamp.txt").write_text(stamp, encoding="utf-8")
    sources = sorted(folder.glob(pattern), key=lambda p: -p.stat().st_size)
    wanted = {p.stem + ".o" for p in sources}
    for old in work.glob("*.o"):
        if old.name not in wanted:
            old.unlink()

    def one(source: pathlib.Path) -> bool:
        to = work / (source.stem + ".o")
        if to.is_file() and to.stat().st_mtime > source.stat().st_mtime:
            return False
        part = to.with_suffix(".part.o")
        zig(args, driver, *TARGET, *flags, f"-ffile-prefix-map={ROOT.as_posix()}=.", *(f"-I{d}" for d in [folder, *includes]),
            "-c", str(source), "-o", str(part))
        part.replace(to)
        return True

    start = time.time()
    with ThreadPoolExecutor(args.jobs) as pool:
        made = sum(pool.map(one, sources))
    print(f"{name}: {len(sources)} files, {made} compiled in {time.time() - start:.0f} s", flush=True)
    return [work / (p.stem + ".o") for p in sorted(sources)], made > 0


def make_archive(args, name: str, folder: pathlib.Path) -> None:
    ps2 = name.startswith("mhdos/")
    objects, new = compile_all(args, name, folder, "*.cpp", "c++", PS2_FLAGS if ps2 else PSP_FLAGS, PS2_INCLUDES if ps2 else PSP_INCLUDES)
    to = args.out / "generated" / name
    to.mkdir(parents=True, exist_ok=True)
    if new or not (to / "code.a").is_file():
        (to / "code.a").unlink(missing_ok=True)
        listed = args.out / "objects" / name / "objects.rsp"  # a command line would be too long
        listed.write_text("\n".join(f'"{p.as_posix()}"' for p in objects), encoding="utf-8")
        zig(args, "ar", "--format=darwin", "rcs", str(to / "code.a"), "@" + str(listed))
    for old in to.glob("*.hpp"):
        old.unlink()
    for header in folder.glob("*_region_data.hpp"):
        shutil.copyfile(header, to / header.name)


def make_library(args, title: str, folder: pathlib.Path) -> None:
    objects, new = compile_all(args, title, folder, "*.c", "cc", CTR_FLAGS, [])
    library = args.out / "code" / f"{title}.dylib"
    library.parent.mkdir(parents=True, exist_ok=True)
    if new or not library.is_file():
        listed = args.out / "objects" / title / "objects.rsp"
        listed.write_text("\n".join(f'"{p.as_posix()}"' for p in objects), encoding="utf-8")
        zig(args, "cc", *TARGET, "-shared", f"-Wl,-install_name,@rpath/{library.name}", "-o", str(library), "@" + str(listed))
    for left in library.parent.glob(f"{title}*"):
        if left != library:
            left.unlink()
    if b"_recomp_entries\0" not in library.read_bytes():
        raise RuntimeError(f"{library.name} exports no recomp_entries")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--zig", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    ap.add_argument("--generated", type=pathlib.Path, help="the recompiled code of the PSP and PS2 games (MHF_GENERATED_DIR)")
    ap.add_argument("--only", action="append", default=[], help="only these copies of --generated (mhf1/ULES00318)")
    ap.add_argument("--code-3ds", action="append", default=[], metavar="TITLE=FOLDER", help="a 3DS title's C, from 3dsrecomp")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 4) - 3))
    args = ap.parse_args()
    args.out = args.out.resolve()
    for name in ("ZIG_GLOBAL_CACHE_DIR", "ZIG_LOCAL_CACHE_DIR"):
        os.environ.setdefault(name, str(args.out / "zig-cache"))
    try:
        if args.generated:
            folders = [d for d in (*args.generated.glob("*"), *args.generated.glob("*/*")) if d.is_dir() and next(d.glob("*.cpp"), None)]
            for folder in sorted(folders):
                name = folder.relative_to(args.generated).as_posix()
                if not args.only or name in args.only:
                    make_archive(args, name, folder.resolve())
        for title in args.code_3ds:
            make_library(args, *((lambda t, f: (t, pathlib.Path(f).resolve()))(*title.split("=", 1))))
    except RuntimeError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
