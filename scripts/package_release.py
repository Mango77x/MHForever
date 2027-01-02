#!/usr/bin/env python3
"""Assemble a release archive from binaries built elsewhere.

  package_release.py --launcher <MHForever[.exe]> --game <mhfu[.exe]> --fonts <fonts dir>
                     [--ffmpeg-dlls <dir>] [--platform windows|linux] [--version <version>] [--out <dir>]
                     [--launcher-window <MHForever-window> --webkit-bundle <dir>]   (Linux)
                     [--runtime-3ds <mhf_3ds_play[.exe]> --code-3ds <title id>.dll|.so ...]
                     [--runtime-wiiu <mhf_wiiu_play[.exe]> --code-wiiu <title id>.dll|.so ...]

The version defaults to the one in `project(MHForever VERSION ...)` (CMakeLists.txt), so archives, the launcher and the
core program never drift apart; pass --version only to override it.

The archive contains our programs, the free fonts, the project and third-party licenses and a player README. On Windows
it also carries FFmpeg's DLLs (--ffmpeg-dlls, the folder CMake copies them to), because the game loads them from its own
folder and a clean PC has none. On Linux, MHForever is a small program that starts the window, MHForever-window
(--launcher-window), and the archive carries WebKitGTK for systems without it (--webkit-bundle, the folder
scripts/bundle_webkit_linux.py wrote: lib/webkit and its licences). The 3DS games come as the 3DS runtime
(--runtime-3ds) and each title's recompiled code (--code-3ds, into code/, where the launcher looks for it), named by its
title id as 3dsrecomp builds it and checked against the catalog (games/*/regions/*/region.toml); the Wii U games the same
way (--runtime-wiiu, --code-wiiu). It never contains game data: the script refuses disc images, executables other than our programs, those DLLs and WebKit's helpers, and anything
it does not know.

The release folder holds only the launcher (MHForever.exe, MHForever) and the README, plus MHForever-cli on Linux
(Steam shortcuts start it there); everything else goes into its app/ folder (APP_DIR), where the launcher looks for the
games. The file list (.mhforever-release-files) is in app/ too and names the files from the release folder, so the
launcher can tidy what an older release left beside it (launcher/native/legacy_update_cleanup.hpp).

Windows produces MHForever-<version>-windows-x64.zip; Linux produces MHForever-<version>-linux-x64.tar.gz.
"""
from __future__ import annotations

import argparse
import filecmp
import hashlib
import io
import os
import pathlib
import re
import struct
import subprocess
import sys
import tarfile
import time
import zipfile
import zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent
LICENSES = {
    "LICENSE": ROOT / "LICENSE",
    "THIRD_PARTY.md": ROOT / "THIRD_PARTY.md",
    "licenses/psprecomp-LICENSE.txt": ROOT / "third_party/psprecomp/LICENSE",
    "licenses/ppsspp_prx-NOTICE.md": ROOT / "third_party/ppsspp_prx/NOTICE.md",
    "licenses/pokke_save_crypto-LICENSE.txt": ROOT / "third_party/pokke_save_crypto/LICENSE",
    # The launcher's fonts, inside the launcher and the games.
    "licenses/Manrope-LICENSE.txt": ROOT / "third_party/fonts/manrope/LICENSE",
    "licenses/Sora-LICENSE.txt": ROOT / "third_party/fonts/sora/LICENSE",
    "licenses/ps2recomp-LICENSE.txt": ROOT / "third_party/ps2recomp/LICENSE",
    "licenses/ps2recomp-NOTICE.md": ROOT / "third_party/ps2recomp/README.md",
    # The online client (GPL-3.0, the same licence as the programs) and ENet, which it includes (MIT, below).
    "licenses/aemu_postoffice-NOTICE.md": ROOT / "third_party/aemu_postoffice/NOTICE.md",
    # FFmpeg's own licence and source note. On Windows the library travels as DLLs (below, with their LGPL-3 text); on
    # Linux it is linked into the programs.
    "licenses/FFmpeg-SOURCE.txt": ROOT / "third_party/ffmpeg/FFmpeg-SOURCE.txt",
    "licenses/FFmpeg-LICENSE.txt": ROOT / "third_party/ffmpeg/FFmpeg-LICENSE.txt",
}

# Platform -> (launcher name, game name, player README, archive suffix).
PLATFORMS = {
    "windows": ("MHForever.exe", "mhfu.exe", "dist/PLAYER_README.txt", "windows-x64"),
    "linux": ("MHForever", "mhfu", "dist/PLAYER_README_LINUX.txt", "linux-x64"),
}


# The folder the programs, the libraries, the fonts and the licences go into; only these stay beside it, per platform.
APP_DIR = "app"
RELEASE_ROOT = {
    "windows": {"MHForever.exe", "README.txt"},
    "linux": {"MHForever", "MHForever-cli", "README.txt"},
}
ENET_LICENSE = "licenses/enet-LICENSE.txt"
MANIFEST = ".mhforever-release-files"


def in_release(name: str, platform: str) -> str:
    """Where a file of the archive goes in the release folder: beside the launcher (RELEASE_ROOT) or in app/."""
    return name if name in RELEASE_ROOT[platform] else f"{APP_DIR}/{name}"


# ENet keeps its MIT notice inside the vendored header only: the archive carries that comment as a text file.
ENET_HEADER = ROOT / "third_party/aemu_postoffice/ext/enet/enet.h"


def enet_license() -> bytes:
    """ENet's licence, from the comment at the top of `enet.h` (from "The MIT License" to the end of the comment)."""
    lines = ENET_HEADER.read_text(encoding="utf-8").splitlines()
    start = next((i for i, line in enumerate(lines) if "The MIT License" in line), None)
    end = next((i for i, line in enumerate(lines) if line.strip() == "*/"), None)
    if start is None or end is None or end <= start:
        raise SystemExit(f"error: cannot find ENet's licence in {ENET_HEADER}")
    text = "\n".join(line.strip().removeprefix("*").removeprefix(" ").rstrip() for line in lines[start:end]).strip()
    return ("ENet (zpl-c/enet v2.7.0), included in the online client\n\n" + text + "\n").encode("utf-8")


def ffmpeg_dll_names() -> list[str]:
    """The DLLs the Windows build of FFmpeg is made of, read from `set(MHF_FFMPEG_WINDOWS_DLLS ...)` in cmake/ffmpeg.cmake
    (the one place that names them, so the pin and the archive never drift apart)."""
    text = (ROOT / "cmake/ffmpeg.cmake").read_text(encoding="utf-8")
    match = re.search(r"^set\(\s*MHF_FFMPEG_WINDOWS_DLLS\s+([^)]+)\)", text, re.MULTILINE)
    if match is None:
        raise SystemExit("error: cannot read MHF_FFMPEG_WINDOWS_DLLS from cmake/ffmpeg.cmake")
    return [f"{name}.dll" for name in match.group(1).split()]


def project_version() -> str:
    """The single source of truth for the version: `project(MHForever VERSION x.y.z)` in CMakeLists.txt."""
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"^project\(\s*MHForever\s+VERSION\s+([0-9][0-9.]*)\b", text, re.MULTILINE)
    if match is None:
        raise SystemExit("error: cannot read project(MHForever VERSION ...) from CMakeLists.txt")
    return match.group(1)


GAME_TITLE, UPDATE_TITLE = "00040000", "0004000E"  # how the title id of a 3DS game starts, and its update's
WIIU_TITLE = "00050000"  # and a Wii U game's


def code_patch(tool: pathlib.Path, base: pathlib.Path, code: pathlib.Path, patch: pathlib.Path) -> bool:
    """Writes `patch`, which turns the library `base` into `code` (platforms/3ds/tools/code_patch.hpp has the format):
    the tool finds the differences, each part is compressed here, and the tool rebuilds the library from it to compare."""
    raw, rebuilt = patch.with_suffix(".raw"), patch.with_suffix(".rebuilt")
    try:
        if subprocess.run([str(tool), "make", str(base), str(code), str(raw)]).returncode != 0:
            return False
        data = raw.read_bytes()
        raw.unlink()
        header, parts = 32, 5  # bytes before the table; parts in a block
        blocks = struct.unpack_from("<I", data, 28)[0]
        entry = 8 + 8 * parts
        at, whole = header + blocks * entry, []
        for i in range(blocks):
            for k in range(parts):
                size = struct.unpack_from("<I", data, header + i * entry + 8 + 8 * k)[0]
                whole.append(data[at : at + size])
                at += size
        with ThreadPoolExecutor() as pool:  # zlib works outside the interpreter's lock
            packed = [p if len(p) < len(w) else w for p, w in zip(pool.map(lambda w: zlib.compress(w, 9), whole), whole)]
        with patch.open("wb") as out:
            out.write(data[:header])
            for i in range(blocks):
                out.write(data[header + i * entry : header + i * entry + 8])
                for k in range(i * parts, (i + 1) * parts):
                    out.write(struct.pack("<II", len(packed[k]), len(whole[k])))
            out.writelines(packed)
        if subprocess.run([str(tool), "apply", str(base), str(patch), str(rebuilt)]).returncode != 0:
            return False
        if not filecmp.cmp(rebuilt, code, shallow=False):
            print(f"error: {patch.name} does not rebuild {code.name}", file=sys.stderr)
            return False
        print(f"{patch.name}: {patch.stat().st_size / 1e6:.1f} MB for {code.stat().st_size / 1e6:.1f} MB")
        return True
    finally:
        for left in (raw, rebuilt):
            left.unlink(missing_ok=True)


def catalog_program_ids() -> dict[str, str]:
    """The 3DS and Wii U titles the launcher knows and can play: program id -> region folder (games/*/regions/*/region.toml),
    without the "planned" ones, which the launcher refuses to start. A game's update ([update]) is a title too: the
    updated game is other code."""
    ids: dict[str, str] = {}
    for region in sorted(ROOT.glob("games/*/regions/*/region.toml")):
        text = region.read_text(encoding="utf-8")
        program = re.search(r'^program_id\s*=\s*"([0-9A-Fa-f]{16})"', text, re.MULTILINE)
        status = re.search(r'^status\s*=\s*"([^"]*)"', text, re.MULTILINE)
        if program is not None and (status is None or status.group(1) != "planned"):
            ids[program.group(1).upper()] = region.parent.relative_to(ROOT).as_posix()
            update = re.search(r'^title_id\s*=\s*"([0-9A-Fa-f]{16})"', text, re.MULTILINE)
            if update is not None:
                ids[update.group(1).upper()] = region.parent.relative_to(ROOT).as_posix()
    return ids


def check_inputs(args, launcher_name: str, game_name: str) -> dict[str, pathlib.Path] | None:
    files: dict[str, pathlib.Path] = {launcher_name: args.launcher, game_name: args.game}
    if not args.fonts.is_dir():
        print(f"error: {args.fonts} is not a folder", file=sys.stderr)
        return None
    for font in sorted(args.fonts.iterdir()):
        if font.is_dir() and font.name == "hd-text":  # the HD text, a texture pack drawn with the game's font
            for image in sorted(font.iterdir()):
                if image.suffix.lower() in {".png", ".ini"}:
                    files[f"fonts/hd-text/{image.name}"] = image
        elif font.suffix.lower() in {".ttf", ".otf"} or font.name == "LICENSE" or font.name.startswith("LICENSE-"):
            files[f"fonts/{font.name}"] = font
        else:
            print(f"error: unexpected file in the fonts folder: {font.name}", file=sys.stderr)
            return None
    if args.platform == "windows":
        if args.ffmpeg_dlls is None:
            print("error: the Windows archive needs FFmpeg's DLLs: pass --ffmpeg-dlls <folder CMake copied them to>",
                  file=sys.stderr)
            return None
        for dll in ffmpeg_dll_names():
            files[dll] = args.ffmpeg_dlls / dll
        # The DLLs are an LGPL-3.0-or-later build (--enable-version3), unlike the LGPL-2.1 text every archive carries.
        files["licenses/FFmpeg-LICENSE-LGPLv3.txt"] = ROOT / "third_party/ffmpeg/FFmpeg-LICENSE-LGPLv3.txt"
    elif args.ffmpeg_dlls is not None:
        print("error: --ffmpeg-dlls is for the Windows archive; Linux links FFmpeg statically", file=sys.stderr)
        return None
    files.update(LICENSES)
    for name, path in files.items():
        if not path.is_file():
            print(f"error: missing {name}: {path}", file=sys.stderr)
            return None
        if path.suffix.lower() in {".iso", ".cso", ".zso", ".bin", ".elf", ".prx", ".pbp"}:
            print(f"error: refusing to package {path.name}", file=sys.stderr)
            return None
    return files


def release_file_manifest(files: dict[str, pathlib.Path], platform: str) -> bytes:
    """List the shipped files, from the release folder, so the launcher can migrate legacy update backups once and
    remove what an older release left where this one no longer has it. `files` are already placed (in_release)."""
    names = sorted(set(files) | {"README.txt", in_release(ENET_LICENSE, platform)})
    return ("MHForever release files v1\n" + "\n".join(names) + "\n").encode("utf-8")


BLOCK = 1 << 20  # of a file, compressed on its own: the blocks of one file on every core, not one after the other


def deflate_blocks(pool: ThreadPoolExecutor, data: bytes, last: bool = True, before: bytes = b"") -> list:
    """`data` as one deflate stream, a future for each block. A block knows the 32 KB before it, as if they were compressed
    in one go, so the size is the same; `before` is what came before `data`, and `last` ends the stream."""
    def one(at: int) -> bytes:
        history = data[max(0, at - 32768) : at] if at else before[-32768:]
        packer = zlib.compressobj(9, zlib.DEFLATED, -15, 8, zlib.Z_DEFAULT_STRATEGY, history) if history else \
            zlib.compressobj(9, zlib.DEFLATED, -15)
        end = last and at + BLOCK >= len(data)
        return packer.compress(data[at : at + BLOCK]) + packer.flush(zlib.Z_FINISH if end else zlib.Z_SYNC_FLUSH)
    return [pool.submit(one, at) for at in range(0, max(len(data), 1), BLOCK)]


class ParallelGzip:
    """A file to write to that leaves a .gz, compressed on every core."""

    def __init__(self, out, pool: ThreadPoolExecutor) -> None:
        self.out, self.pool = out, pool
        self.pending, self.before, self.crc, self.size, self.jobs = bytearray(), b"", 0, 0, []
        out.write(b"\x1f\x8b\x08\x00" + struct.pack("<I", int(time.time())) + b"\x02\xff")

    def write(self, data: bytes) -> int:
        self.crc, self.size = zlib.crc32(data, self.crc), self.size + len(data)
        self.pending += data
        if len(self.pending) >= 16 * BLOCK:
            self.send(last=False)
        return len(data)

    def send(self, last: bool) -> None:
        data, self.pending = bytes(self.pending), bytearray()
        self.jobs += deflate_blocks(self.pool, data, last, self.before)
        self.before = data
        while self.jobs and (last or len(self.jobs) > 32):  # in order, with few of them in memory
            self.out.write(self.jobs.pop(0).result())

    def close(self) -> None:
        self.send(last=True)
        self.out.write(struct.pack("<II", self.crc, self.size & 0xFFFFFFFF))


def add_to_zip(z: zipfile.ZipFile, pool: ThreadPoolExecutor, source: pathlib.Path, name: str) -> None:
    """What z.write(source, name) does, compressing on every core."""
    data = source.read_bytes()
    packed = [job.result() for job in deflate_blocks(pool, data)]
    info = zipfile.ZipInfo.from_file(source, name)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.CRC, info.file_size, info.compress_size = zlib.crc32(data), len(data), sum(map(len, packed))
    info.header_offset = z.start_dir
    z.fp.seek(z.start_dir)
    z.fp.write(info.FileHeader(False))
    z.fp.writelines(packed)
    z.start_dir = z.fp.tell()
    z.filelist.append(info)
    z.NameToInfo[info.filename] = info
    z._didModify = True


def write_zip(path: pathlib.Path, folder: str, readme: str, files: dict[str, pathlib.Path]) -> None:
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr(f"{folder}/README.txt", readme.replace("\n", "\r\n"))
        z.writestr(f"{folder}/{in_release(ENET_LICENSE, 'windows')}", enet_license().replace(b"\n", b"\r\n"))
        z.writestr(f"{folder}/{APP_DIR}/{MANIFEST}", release_file_manifest(files, "windows"))
        with ThreadPoolExecutor(os.cpu_count()) as pool:  # zlib works outside the interpreter's lock
            for name, source in files.items():
                add_to_zip(z, pool, source, f"{folder}/{name}")
    with zipfile.ZipFile(path) as z:
        if (bad := z.testzip()) is not None:
            raise SystemExit(f"error: {bad} does not read back from {path}")


def write_tarball(path: pathlib.Path, folder: str, readme: str, files: dict[str, pathlib.Path],
                  executables: set[str]) -> None:
    # Store the selected files even when the build outputs are links on the packaging machine.
    with path.open("wb") as out, ThreadPoolExecutor(os.cpu_count()) as pool:
        packer = ParallelGzip(out, pool)
        with tarfile.open(fileobj=packer, mode="w|", dereference=True) as t:
            fill_tarball(t, folder, readme, files, executables)
        packer.close()


def fill_tarball(t: tarfile.TarFile, folder: str, readme: str, files: dict[str, pathlib.Path], executables: set[str]) -> None:
    readme_bytes = readme.encode("utf-8")
    info = tarfile.TarInfo(f"{folder}/README.txt")
    info.size = len(readme_bytes)
    info.mode = 0o644
    info.mtime = int(time.time())
    t.addfile(info, io.BytesIO(readme_bytes))
    enet = enet_license()
    info = tarfile.TarInfo(f"{folder}/{in_release(ENET_LICENSE, 'linux')}")
    info.size = len(enet)
    info.mode = 0o644
    info.mtime = int(time.time())
    t.addfile(info, io.BytesIO(enet))
    manifest = release_file_manifest(files, "linux")
    info = tarfile.TarInfo(f"{folder}/{APP_DIR}/{MANIFEST}")
    info.size = len(manifest)
    info.mode = 0o644
    info.mtime = int(time.time())
    t.addfile(info, io.BytesIO(manifest))
    for name, source in files.items():
        info = t.gettarinfo(str(source), arcname=f"{folder}/{name}")
        info.mode = 0o755 if name in executables else 0o644
        info.uid = info.gid = 0
        info.uname = info.gname = ""
        with source.open("rb") as handle:
            t.addfile(info, handle)


def archive_sha256(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as archive, memoryview(bytearray(256 * 1024)) as buffer:
        while size := archive.readinto(buffer):
            digest.update(buffer[:size])
    return digest.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", default=None,
                    help="release version (default: the version in CMakeLists.txt)")
    ap.add_argument("--launcher", required=True, type=pathlib.Path)
    ap.add_argument("--game", required=True, type=pathlib.Path)
    ap.add_argument("--game-us", type=pathlib.Path, default=None,
                    help="the North America program (mhfu-us[.exe]); the archive carries one program per region")
    ap.add_argument("--game-jp", type=pathlib.Path, default=None,
                    help="the Japanese program (mhfu-jp[.exe])")
    ap.add_argument("--game-fuc", type=pathlib.Path, default=None,
                    help="the program for Japanese images patched with FUComplete (mhfu-fuc[.exe]); only with its "
                         "authors' agreement (docs/06-mhfu-module.md section 2.1)")
    ap.add_argument("--game-mhf1", type=pathlib.Path, default=None,
                    help="the Freedom program (mhf1[.exe]): another game, one program per region as for Freedom Unite")
    ap.add_argument("--game-mhf1-us", type=pathlib.Path, default=None, help="Freedom's North America program (mhf1-us[.exe])")
    ap.add_argument("--game-mhf1-jp", type=pathlib.Path, default=None,
                    help="the Japanese program of Freedom (Monster Hunter Portable, mhf1-jp[.exe])")
    ap.add_argument("--game-mhf1-fdx", type=pathlib.Path, default=None,
                    help="the Freedom DX program (mhf1-fdx[.exe]): a European image patched with Freedom DX")
    ap.add_argument("--game-mhf1-fdx-us", type=pathlib.Path, default=None,
                    help="Freedom DX on the North American image (mhf1-fdx-us[.exe])")
    ap.add_argument("--game-mhf1-fdx-jp", type=pathlib.Path, default=None,
                    help="Freedom DX on the Japanese image, original Japanese (mhf1-fdx-jp[.exe])")
    ap.add_argument("--game-mhf1-fdx-en", type=pathlib.Path, default=None,
                    help="Freedom DX on the Japanese image, English translation (mhf1-fdx-en[.exe])")
    ap.add_argument("--game-mhf2", type=pathlib.Path, default=None,
                    help="the Freedom 2 program (mhf2[.exe]): another game, one program per region as for Freedom Unite")
    ap.add_argument("--game-mhf2-us", type=pathlib.Path, default=None,
                    help="Freedom 2's North America program (mhf2-us[.exe])")
    ap.add_argument("--game-mhp3-jp", type=pathlib.Path, default=None,
                    help="the Portable 3rd program (mhp3-jp[.exe]): the Japanese release and its translations")
    ap.add_argument("--game-mhp3-hd", type=pathlib.Path, default=None,
                    help="the program of Portable 3rd HD Ver. (mhp3-hd[.exe]) and its translations")
    ap.add_argument("--game-mhdos-en", type=pathlib.Path, default=None,
                    help="the Dos program (mhdos-en[.exe], PlayStation 2) for images with the English patch")
    ap.add_argument("--runtime-3ds", type=pathlib.Path, default=None,
                    help="the 3DS runtime (mhf_3ds_play[.exe]), which plays the 3DS games with their code (--code-3ds)")
    ap.add_argument("--code-3ds", type=pathlib.Path, action="append", default=[],
                    help="a 3DS title's recompiled code, as 3dsrecomp builds it (<title id>.dll, .so on Linux), for "
                         "code/; one per title, repeat the option")
    ap.add_argument("--runtime-wiiu", type=pathlib.Path, default=None,
                    help="the Wii U runtime (mhf_wiiu_play[.exe]), which plays the Wii U games with their code (--code-wiiu)")
    ap.add_argument("--code-wiiu", type=pathlib.Path, action="append", default=[],
                    help="a Wii U title's recompiled code (<title id>.dll, .so on Linux), for code/; one per title, repeat "
                         "the option")
    ap.add_argument("--patch-tool", type=pathlib.Path, default=None,
                    help="mhf_code_patch[.exe]: the code of a game's update (--code-3ds 0004000E...) goes into the archive "
                         "as its difference from the game's own, which the launcher rebuilds")
    ap.add_argument("--launcher-cli", type=pathlib.Path, default=None,
                    help="the launcher without a window (MHForever-cli[.exe]): installs and starts the game where the "
                         "launcher's window cannot start (no WebKitGTK, as on the Steam Deck's SteamOS)")
    ap.add_argument("--launcher-window", type=pathlib.Path, default=None,
                    help="Linux: the launcher's window (MHForever-window), which --launcher (MHForever) starts")
    ap.add_argument("--webkit-bundle", type=pathlib.Path, default=None,
                    help="Linux: the folder scripts/bundle_webkit_linux.py wrote (WebKitGTK for systems without it)")
    ap.add_argument("--vpn", type=pathlib.Path,
                    help="Linux: the folder with mhf-vpn and mhf-openvpn (build with -DMHF_BUNDLED_OPENVPN=ON)")
    ap.add_argument("--fonts", required=True, type=pathlib.Path)
    ap.add_argument("--ffmpeg-dlls", type=pathlib.Path, default=None,
                    help="Windows: the folder holding FFmpeg's DLLs (CMake copies them to <build>/bin)")
    ap.add_argument("--platform", choices=sorted(PLATFORMS), default="windows",
                    help="target platform of the programs (default: windows)")
    ap.add_argument("--out", type=pathlib.Path, default=pathlib.Path("."))
    args = ap.parse_args()
    if args.version is None:
        args.version = project_version()
    if not re.fullmatch(r"\d+\.\d+\.\d+(-[A-Za-z0-9.]+)?", args.version):
        print("error: --version must look like 0.1.0", file=sys.stderr)
        return 2

    launcher_name, game_name, readme_name, suffix = PLATFORMS[args.platform]
    files = check_inputs(args, launcher_name, game_name)
    if files is None:
        return 2
    patches: list[pathlib.Path] = []  # made here, and gone once they are in the archive
    programs = {game_name}
    for market, program in (("us", args.game_us), ("jp", args.game_jp), ("fuc", args.game_fuc)):
        if program is None:
            continue
        name = game_name.replace("mhfu", f"mhfu-{market}")
        files[name] = program
        programs.add(name)
        if not program.is_file():
            print(f"error: missing {name}: {program}", file=sys.stderr)
            return 2
    for variant, program in (("mhf1", args.game_mhf1), ("mhf1-us", args.game_mhf1_us), ("mhf1-jp", args.game_mhf1_jp),
                             ("mhf1-fdx", args.game_mhf1_fdx), ("mhf1-fdx-us", args.game_mhf1_fdx_us),
                             ("mhf1-fdx-jp", args.game_mhf1_fdx_jp), ("mhf1-fdx-en", args.game_mhf1_fdx_en),
                             ("mhf2", args.game_mhf2), ("mhf2-us", args.game_mhf2_us),
                             ("mhp3-jp", args.game_mhp3_jp), ("mhp3-hd", args.game_mhp3_hd),
                             ("mhdos-en", args.game_mhdos_en)):
        if program is None:
            continue
        name = game_name.replace("mhfu", variant)
        if not program.is_file():
            print(f"error: missing {name}: {program}", file=sys.stderr)
            return 2
        files[name] = program
        programs.add(name)

    if (args.runtime_3ds is None) != (not args.code_3ds):
        print("error: --runtime-3ds and --code-3ds go together: the runtime plays nothing without a title's code",
              file=sys.stderr)
        return 2
    if args.runtime_3ds is not None:
        name = game_name.replace("mhfu", "mhf_3ds_play")
        if not args.runtime_3ds.is_file():
            print(f"error: missing {name}: {args.runtime_3ds}", file=sys.stderr)
            return 2
        files[name] = args.runtime_3ds
        programs.add(name)
        known = catalog_program_ids()
        updates: list[pathlib.Path] = []
        suffix_3ds = ".dll" if args.platform == "windows" else ".so"
        for code in args.code_3ds:
            if not re.fullmatch(r"[0-9A-Fa-f]{16}", code.stem) or code.suffix.lower() != suffix_3ds:
                print(f"error: {code.name}: the code library is named by its title id, as 3dsrecomp builds it "
                      f"(0004000000126100{suffix_3ds})", file=sys.stderr)
                return 2
            if code.stem.upper() not in known or code.stem.startswith(WIIU_TITLE):
                print(f"error: {code.name}: no playable 3DS title has that id in games/*/regions", file=sys.stderr)
                return 2
            if not code.is_file():
                print(f"error: missing {code.name}: {code}", file=sys.stderr)
                return 2
            if code.stem.upper().startswith(UPDATE_TITLE):
                updates.append(code)
            else:
                files[f"code/{code.stem.upper()}{suffix_3ds}"] = code
        for code in updates:
            base = files.get(f"code/{GAME_TITLE}{code.stem.upper()[8:]}{suffix_3ds}")
            if base is None or args.patch_tool is None or not args.patch_tool.is_file():
                print(f"error: {code.name}: the code of an update needs the game's own in --code-3ds, and --patch-tool "
                      "<mhf_code_patch>", file=sys.stderr)
                return 2
            args.out.mkdir(parents=True, exist_ok=True)
            patch = args.out / f"{code.stem.upper()}.patch"
            patches.append(patch)
            if not code_patch(args.patch_tool, base, code, patch):
                return 2
            files[f"code/{patch.name}"] = patch
        files["licenses/3dsrecomp-NOTICE.md"] = ROOT / "third_party/3dsrecomp/NOTICE.md"

    if (args.runtime_wiiu is None) != (not args.code_wiiu):
        print("error: --runtime-wiiu and --code-wiiu go together: the runtime plays nothing without a title's code",
              file=sys.stderr)
        return 2
    if args.runtime_wiiu is not None:
        name = game_name.replace("mhfu", "mhf_wiiu_play")
        files[name] = args.runtime_wiiu
        programs.add(name)
        known = catalog_program_ids()
        suffix_wiiu = ".dll" if args.platform == "windows" else ".so"
        for code in args.code_wiiu:
            if code.suffix.lower() != suffix_wiiu or code.stem.upper() not in known or not code.stem.startswith(WIIU_TITLE):
                print(f"error: {code.name}: a Wii U title's code is named by the id of one in games/*/regions "
                      f"(0005000010117200{suffix_wiiu})", file=sys.stderr)
                return 2
            files[f"code/{code.stem.upper()}{suffix_wiiu}"] = code
        for name in (name, *(f"code/{code.stem.upper()}{suffix_wiiu}" for code in args.code_wiiu)):
            if not files[name].is_file():
                print(f"error: missing {name}: {files[name]}", file=sys.stderr)
                return 2

    if args.vpn is not None: # The games' own VPN: our helper, and OpenVPN with its licence (GPL: its source is named there)
        for name in ("mhf-vpn", "mhf-openvpn", "mhf-openvpn.LICENSE.txt"):
            if args.platform != "linux" or not (args.vpn / name).is_file():
                print(f"error: --vpn is for the Linux archive and needs {name} in {args.vpn}", file=sys.stderr)
                return 2
            files[name] = args.vpn / name
        programs.update({"mhf-vpn", "mhf-openvpn"})

    if args.launcher_cli is not None:
        name = launcher_name.replace("MHForever", "MHForever-cli", 1)
        if not args.launcher_cli.is_file():
            print(f"error: missing {name}: {args.launcher_cli}", file=sys.stderr)
            return 2
        files[name] = args.launcher_cli
        programs.add(name)

    if args.platform == "linux":
        if args.launcher_window is None:
            print("error: the Linux archive needs the launcher's window: pass --launcher-window <MHForever-window>",
                  file=sys.stderr)
            return 2
        if not args.launcher_window.is_file():
            print(f"error: missing MHForever-window: {args.launcher_window}", file=sys.stderr)
            return 2
        files["MHForever-window"] = args.launcher_window
        programs.add("MHForever-window")
        if args.webkit_bundle is not None:
            webkit = args.webkit_bundle / "lib/webkit"
            notices = args.webkit_bundle / "licenses/webkitgtk"
            if not (webkit / "libwebkit2gtk-4.1.so.0").is_file() or not (notices / "README.txt").is_file():
                print(f"error: {args.webkit_bundle} is not what scripts/bundle_webkit_linux.py writes", file=sys.stderr)
                return 2
            for folder in (webkit, notices):
                for path in sorted(folder.rglob("*")):
                    if path.is_file():
                        name = path.relative_to(args.webkit_bundle).as_posix()
                        files[name] = path
                        if path.stat().st_mode & 0o111 and not name.endswith(".so") and ".so." not in name:
                            programs.add(name)  # the helper programs WebKit starts
    elif args.launcher_window is not None or args.webkit_bundle is not None:
        print("error: --launcher-window and --webkit-bundle are for the Linux archive", file=sys.stderr)
        return 2

    # Everything but the launcher (and MHForever-cli on Linux) into app/.
    files = {in_release(name, args.platform): source for name, source in files.items()}
    programs = {in_release(name, args.platform) for name in programs}
    readme = (ROOT / readme_name).read_text(encoding="utf-8").replace("@VERSION@", args.version)
    folder = f"MHForever-{args.version}"
    args.out.mkdir(parents=True, exist_ok=True)
    if args.platform == "windows":
        path = args.out / f"{folder}-{suffix}.zip"
        write_zip(path, folder, readme, files)
    else:
        path = args.out / f"{folder}-{suffix}.tar.gz"
        write_tarball(path, folder, readme, files, {launcher_name} | programs)
    for patch in patches:
        patch.unlink()
    digest = archive_sha256(path)
    (args.out / f"{path.name}.sha256").write_text(f"{digest}  {path.name}\n", encoding="utf-8")
    print(f"{path} ({path.stat().st_size / 1e6:.1f} MB)\nsha256 {digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
