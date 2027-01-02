#!/usr/bin/env python3
"""Generates Portable 3rd's recompiled code from the developer's own disc image (developer-only; nothing it writes may be
committed, CONTRIBUTING.md).

usage: games/mhp3/tools/prepare.py --iso <image.iso> --exe <prepared executable> --tools <build dir> [--region ULJM05800]

The overlays are extracted with the build's mhfu_extract_overlays (Portable 3rd stores them in DATA.BIN as Freedom
Unite does, with the same cipher; --region NPJB40001 for the HD Ver.), then mhf_recomp writes the code to user_data/generated/mhp3/<region>/. Configure with
-DMHF_GAMES=mhp3 -DMHF_MHP3_GENERATED=<that folder>.
"""
import argparse
import os
import re
import runpy
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def tool(build_dir, name):
    for sub in ("games/mhfu", "platforms/psp", "."):
        for ext in (".exe", ""):
            path = os.path.join(build_dir, sub, name + ext)
            if os.path.isfile(path):
                return path
    sys.exit(f"error: {name} not found in {build_dir} (build the tools first)")


def compile_psp(command, region_dir, symbols):
    # mhf_recomp discovers optional [data] names in the active map's sibling
    # regions. The locally resolved damage map lives outside that tree. Stage
    # a private mirror on every attempt so retries include the current probes.
    with tempfile.TemporaryDirectory(prefix="mhf-p3-") as tmp:
        root = Path(tmp)
        for other in region_dir.parent.glob("*/symbols.toml"):
            if other.parent == region_dir:
                continue
            sibling = root / other.parent.name / "symbols.toml"
            sibling.parent.mkdir()
            shutil.copyfile(other, sibling)
        active = root / region_dir.name / "symbols.toml"
        active.parent.mkdir()
        active.write_text(symbols, encoding="utf-8")
        return subprocess.run([*command, "--symbols", str(active)],
                              stderr=subprocess.PIPE, text=True, errors="replace")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--iso", required=True)
    p.add_argument("--exe", required=True)
    p.add_argument("--tools", required=True, help="CMake build folder that contains mhf_recomp and mhfu_extract_overlays")
    p.add_argument("--region", default="ULJM05800", choices=("ULJM05800", "NPJB40001"))
    p.add_argument("--parts", default="16")
    a = p.parse_args()

    user_data = os.path.join(ROOT, "user_data")
    overlays = os.path.join(user_data, "overlays", "mhp3", a.region)
    generated = os.path.join(user_data, "generated", "mhp3", a.region)
    region_dir = Path(ROOT) / "games" / "mhp3" / "regions" / a.region

    subprocess.run([tool(a.tools, "mhfu_extract_overlays"), "--iso", a.iso, "--exe", a.exe, "--out", overlays], check=True)
    compile_command = [tool(a.tools, "mhf_recomp"), "--elf", a.exe, "--out", generated, "--name", "mhp3", "--parts", a.parts,
                    "--overlays", os.path.join(overlays, "overlays.toml"),
                    "--hook", "mh_overlay_prepare", "--hook", "mh_draw_wait",
                    "--hook", "mh_intro_title_screen", "--hook", "mh_supply_box_update"]
    mapper = runpy.run_path(str(Path(__file__).with_name("damage_map.py")))
    resolve, disabled = mapper["resolve"], mapper["disabled"]
    original = (region_dir / "symbols.toml").read_text(encoding="utf-8")
    limit = 0x0C000000 if a.region == "NPJB40001" else 0x0A000000
    try:
        checked = resolve(original, Path(overlays), limit)
    except ValueError as error:
        print(f"warning: damage numbers disabled ({error})", file=sys.stderr)
        checked = None
    online = None
    if checked:
        try:
            online = mapper["online"](checked, Path(overlays), limit)
        except ValueError as error:
            print(f"warning: online damage observations disabled ({error})", file=sys.stderr)
    poison = None
    if online:
        try:
            poison = mapper["poison"](online, Path(overlays), limit)
        except ValueError as error:
            print(f"warning: poison observation disabled ({error})", file=sys.stderr)
    run = compile_psp(compile_command, region_dir, poison or online or checked or disabled(original))
    if poison and run.returncode and re.search(r"\bpatch mh_p3_poison_tick\b", run.stderr):
        print(run.stderr, file=sys.stderr)
        print("warning: poison observation disabled (unreachable site)", file=sys.stderr)
        poison = None
        run = compile_psp(compile_command, region_dir, online)
    if online and run.returncode and re.search(r"\bpatch mh_p3_online_", run.stderr):
        print(run.stderr, file=sys.stderr)
        print("warning: online damage observations disabled (unreachable site)", file=sys.stderr)
        online = None
        run = compile_psp(compile_command, region_dir, checked)
    if checked and run.returncode and re.search(r"\bpatch mh_p3_", run.stderr):
        # Never let an unreachable optional observation prevent a normal build.
        print(run.stderr, file=sys.stderr)
        print("warning: damage numbers disabled (unreachable site)", file=sys.stderr)
        checked = None
        run = compile_psp(compile_command, region_dir, disabled(original))
    print(run.stderr, end="", file=sys.stderr)
    run.check_returncode()
    if checked:
        print(f"Verified damage observations for {a.region} (two calls and 14 calculation sites).")
        if online:
            print(f"Verified online damage observations for {a.region}.")
            if poison:
                print(f"Verified poison observation for {a.region}.")
    print(f"\nGenerated code: {generated}\nConfigure with: -DMHF_GAMES=mhp3 -DMHF_MHP3_GENERATED={generated}")


if __name__ == "__main__":
    main()
