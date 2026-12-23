#!/usr/bin/env python3
"""Gathers what the Android app is made of into one folder for Gradle (platforms/android/app/build.gradle).

    python3 platforms/android/stage.py --build build/android-arm64 --build build/android-x86_64 --out <stage>

Each --build is a CMake build with an android-* preset (one per ABI, or several, each with other games). Taken from it:
the launcher (libmhforever.so; one of an ABI's builds has it), every game program that was built (games/*/lib*.so, built
only where the game's generated code is configured), their fonts and SDL's Java sources. The launcher's UI comes from launcher/ui/dist (npm run build). --tests adds the GL check
(libtest_gl_shaders_gl.so). Libraries are stripped with the NDK's llvm-strip.
"""

import argparse
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from package_release import ENET_LICENSE, LICENSES, enet_license  # noqa: E402  (the notices every archive carries)


def cache(build: pathlib.Path) -> dict:
    values = {}
    for line in (build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.match(r"^([A-Za-z0-9_.-]+):[A-Z]+=(.*)$", line)
        if m:
            values[m.group(1)] = m.group(2)
    return values


def copy_library(source: pathlib.Path, target: pathlib.Path, strip: str) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    if strip:
        subprocess.run([strip, "--strip-unneeded", "-o", str(target), str(source)], check=True)
    else:
        shutil.copy2(source, target)
    print(f"  {target.parent.name}/{target.name}  {target.stat().st_size // 1024} KiB")


def copy_licenses(folder: pathlib.Path) -> None:
    """The licences and notices the PC archives carry, inside the app too."""
    (folder / "licenses").mkdir(parents=True)
    for name, source in LICENSES.items():
        shutil.copy2(source, folder / name)
    shutil.copy2(ROOT / "third_party/sse2neon/LICENSE", folder / "licenses/sse2neon-LICENSE.txt") # on ARM only
    (folder / ENET_LICENSE).write_bytes(enet_license())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", action="append", required=True, type=pathlib.Path, help="an android-* CMake build")
    parser.add_argument("--out", required=True, type=pathlib.Path, help="the stage folder (replaced)")
    parser.add_argument("--ui", type=pathlib.Path, default=ROOT / "launcher/ui/dist/index.html")
    parser.add_argument("--tests", action="store_true", help="add the GL check library")
    args = parser.parse_args()

    if not args.ui.is_file():
        print(f"error: no launcher UI at {args.ui} (cd launcher/ui && npm ci && npm run build)", file=sys.stderr)
        return 1
    out = args.out
    if out.exists():
        shutil.rmtree(out)
    (out / "assets/ui").mkdir(parents=True)
    shutil.copy2(args.ui, out / "assets/ui/index.html")
    copy_licenses(out / "assets/legal")

    sdl_java = None
    games = set()
    abis = set()
    for build in args.build:
        values = cache(build)
        abi = values.get("ANDROID_ABI")
        if not abi:
            print(f"error: {build} is not an Android build", file=sys.stderr)
            return 1
        strip = values.get("CMAKE_STRIP", "")
        print(f"{abi} from {build}")
        launcher = build / "launcher/libmhforever.so"
        libraries = out / "jniLibs" / abi
        abis.add(abi)
        if launcher.is_file():
            copy_library(launcher, libraries / launcher.name, strip)
        for game_dir in sorted((build / "games").glob("*")):
            for library in sorted(game_dir.glob("lib*.so")):
                if (libraries / library.name).exists():
                    print(f"error: {library} has the name of another game's program: each region needs its own "
                          "MHF_<game>_PROGRAM_NAME", file=sys.stderr)
                    return 1
                copy_library(library, libraries / library.name, strip)
                games.add(library.name)
            fonts = game_dir / "fonts"
            if fonts.is_dir():
                shutil.copytree(fonts, out / "assets/app/fonts", dirs_exist_ok=True)
        if args.tests:
            check = build / "platforms/psp/libtest_gl_shaders_gl.so"
            if check.is_file():
                copy_library(check, libraries / check.name, strip)
        deps = pathlib.Path(values.get("FETCHCONTENT_BASE_DIR") or build / "_deps")
        candidate = deps / "sdl3-src/android-project/app/src/main/java"
        if sdl_java is None and candidate.is_dir():
            sdl_java = candidate
    for abi in sorted(abis):
        if not (out / "jniLibs" / abi / "libmhforever.so").is_file():
            print(f"error: no {abi} build has libmhforever.so (build the mhforever target)", file=sys.stderr)
            return 1
    if sdl_java is None:
        print("error: SDL's Java sources were not found in the builds' _deps", file=sys.stderr)
        return 1
    shutil.copytree(sdl_java, out / "sdl-java")

    # The app's icon, from the project's artwork.
    for density, size in (("mdpi", 64), ("xhdpi", 128), ("xxxhdpi", 256)):
        folder = out / "res" / f"mipmap-{density}"
        folder.mkdir(parents=True)
        shutil.copy2(ROOT / f"assets/branding/icon-{size}.png", folder / "ic_launcher.png")

    print(f"games: {', '.join(sorted(games)) or 'none (no generated code configured)'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
