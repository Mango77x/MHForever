#!/usr/bin/env python3
"""Finishes MHForever.app and packs it, on a Mac (docs/33-macos-release.md).

  package_macos.py --app <MHForever.app> --code <folder of <title id>.dylib> --patch-tool <mhf_code_patch> --out <folder>

`cmake --install` made the application with every program. This adds the 3DS games' code (Contents/Frameworks), the code
of their updates as its difference from the game's (Contents/Resources/code) and the licenses, signs it all ad hoc (no
Apple account: the first start needs the player's word in System Settings), checks the signature as the launcher's
updater does, and packs it with ditto, which keeps it.
"""
from __future__ import annotations

import argparse
import pathlib
import plistlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import package_release  # noqa: E402


def run(*command: str | pathlib.Path) -> None:
    subprocess.run([str(c) for c in command], check=True)


def sign(path: pathlib.Path) -> None:
    run("codesign", "--force", "--sign", "-", "--timestamp=none", path)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--app", type=pathlib.Path, required=True)
    ap.add_argument("--code", type=pathlib.Path)
    ap.add_argument("--patch-tool", type=pathlib.Path)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    args = ap.parse_args()
    contents = args.app / "Contents"
    programs, frameworks, resources = contents / "MacOS", contents / "Frameworks", contents / "Resources"
    version = plistlib.loads((contents / "Info.plist").read_bytes())["CFBundleShortVersionString"]
    if version != package_release.project_version():
        sys.exit(f"error: the application says {version}, the project {package_release.project_version()}")
    args.out.mkdir(parents=True, exist_ok=True)

    for name, source in package_release.LICENSES.items():
        to = resources / "licenses" / pathlib.PurePosixPath(name).name
        to.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, to)

    libraries = sorted(args.code.glob("*.dylib")) if args.code else []
    games = [p for p in libraries if not p.stem.upper().startswith("0004000E")]
    updates = [p for p in libraries if p not in games]
    frameworks.mkdir(exist_ok=True)
    for library in games:
        shutil.copyfile(library, frameworks / library.name)
        sign(frameworks / library.name)
    for library in updates:  # against the game's as it is signed; the library it makes carries its own signature
        base = frameworks / re.sub("^0004000E", "00040000", library.name, flags=re.IGNORECASE)
        signed = args.out / library.name
        shutil.copyfile(library, signed)
        sign(signed)
        (resources / "code").mkdir(exist_ok=True)
        if not package_release.code_patch(args.patch_tool, base, signed, resources / "code" / f"{library.stem}.patch"):
            sys.exit(1)
        signed.unlink()

    for program in sorted(programs.iterdir()):
        if program.name != "MHForever":  # the application's own, signed with it
            sign(program)
    sign(args.app)
    run("codesign", "--verify", "--deep", "--strict", args.app)

    # Nothing outside the system and the application, and no folder of the machine that built it.
    for program in [*sorted(programs.iterdir()), *sorted(frameworks.iterdir())]:
        needs = subprocess.run(["otool", "-L", str(program)], check=True, capture_output=True, text=True).stdout.splitlines()[1:]
        foreign = [n.split()[0] for n in needs if not n.strip().startswith(("/usr/lib/", "/System/", "@rpath/" + program.name))]
        if foreign:
            sys.exit(f"error: {program.name} needs {foreign}")
        if b"/Users/runner" in program.read_bytes():
            sys.exit(f"error: {program.name} has a path of the machine that built it")

    archive = args.out / f"MHForever-{version}-macos-arm64.zip"
    archive.unlink(missing_ok=True)
    run("ditto", "-c", "-k", "--keepParent", args.app, archive)
    print(f"{archive.name}: {archive.stat().st_size / 1e6:.0f} MB, {len(list(programs.iterdir()))} programs, "
          f"{len(games)} 3DS games, {len(updates)} updates")
    return 0


if __name__ == "__main__":
    sys.exit(main())
