#!/usr/bin/env python3
"""Developer-only: prepares Freedom Unite for a local build (docs/02-architecture.md §4).

1. Extracts the code overlays from the developer's own ISO (mhfu_extract_overlays).
2. Recompiles the decrypted executable together with its overlays (mhf_recomp).

Everything is written under user_data/ (git-ignored). Then configure CMake with -DMHF_MHFU_GENERATED=<printed folder>.

usage: games/mhfu/tools/prepare.py --iso <image.iso> --exe <decrypted executable> --tools <build dir> [--region ULES01213]

--region is a folder of games/mhfu/regions: ULES01213, ULUS10391, ULJM05500, or ULJM05500-FUC for a Japanese image the
developer patched with FUComplete (its executable is already plain: pass the image's own PSP_GAME/SYSDIR/EBOOT.BIN). Each
region is its own program: configure with -DMHF_MHFU_PROGRAM_NAME=mhfu (EU), mhfu-us, mhfu-jp or mhfu-fuc.
"""
import argparse
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def tool(build, name):
    for sub in ("games/mhfu", "platforms/psp", ""):
        for suffix in ("", ".exe"):
            path = os.path.join(build, sub, name + suffix)
            if os.path.exists(path):
                return path
    sys.exit(f"error: {name} not found under {build}; build the tools first")


def compile_game(command, region, overlays):
    tools = Path(__file__).parent
    poison = runpy.run_path(str(tools / "poison_map.py"))["resolve"]
    online = runpy.run_path(str(tools / "online_damage_map.py"))["resolve"]
    # Optional observations: what they are for, their patches' names, and how the map gets them.
    wanted = [("poison numbers", "mh_poison_", lambda _: poison(region, overlays)),
              ("damage numbers on another player's monster", "mh_damage_online_", lambda text: online(text, region, overlays))]
    original = (region / "symbols.toml").read_text(encoding="utf-8")
    while True:
        text, placed = original, []
        for item in wanted:
            name, _, resolve = item
            try:
                text = resolve(text)
            except (ValueError, OSError) as error:
                print(f"warning: {name} disabled ({error})", file=sys.stderr)
            else:
                placed.append(item)
        if not placed:
            break
        # mhf_recomp reads sibling maps to declare symbols optional across
        # releases. Preserve them when adding the local observations.
        with tempfile.TemporaryDirectory(prefix="mhf-fu-") as tmp:
            for source in region.parent.glob("*/symbols.toml"):
                dest = Path(tmp) / source.parent.name / "symbols.toml"
                dest.parent.mkdir()
                shutil.copyfile(source, dest)
            active = Path(tmp) / region.name / "symbols.toml"
            active.write_text(text, encoding="utf-8")
            result = subprocess.run([*command, "--symbols", str(active)], stderr=subprocess.PIPE)
        sys.stderr.buffer.write(result.stderr)
        if not result.returncode:
            for name, _, _ in placed:
                print(f"Verified for {region.name}: {name}.")
            return
        unreachable = [item for item in placed if b"patch " + item[1].encode() in result.stderr]
        if not unreachable:
            result.check_returncode()
        for name, _, _ in unreachable:
            print(f"warning: {name} disabled (unreachable observation)", file=sys.stderr)
        wanted = [item for item in placed if item not in unreachable]
    subprocess.run([*command, "--symbols", str(region / "symbols.toml")], check=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--iso", required=True)
    p.add_argument("--exe", required=True)
    p.add_argument("--tools", required=True, help="CMake build folder that contains mhf_recomp and mhfu_extract_overlays")
    p.add_argument("--region", default="ULES01213")
    p.add_argument("--parts", default="32")
    a = p.parse_args()

    user_data = os.path.join(ROOT, "user_data")
    overlays = os.path.join(user_data, "overlays", a.region)
    generated = os.path.join(user_data, "generated", a.region)
    region_dir = os.path.join(ROOT, "games", "mhfu", "regions", a.region)

    subprocess.run([tool(a.tools, "mhfu_extract_overlays"), "--iso", a.iso, "--exe", a.exe, "--out", overlays], check=True)
    compile_game([tool(a.tools, "mhf_recomp"), "--elf", a.exe, "--out", generated, "--name", "mhfu", "--parts", a.parts,
                    "--overlays", os.path.join(overlays, "overlays.toml"),
                    "--hook", "mh_overlay_prepare",
                    "--hook", "mh_supply_box_update", "--hook", "mh_smithy_create_list_update",
                    "--hook", "mh_smithy_improve_list_update", "--hook", "mh_smithy_panel_draw",
                    "--hook", "mh_smithy_model_update", "--hook", "mh_draw_wait",
                    "--hook", "mh_intro_title_screen"], Path(region_dir), overlays)
    print(f"\nGenerated code: {generated}\nConfigure with: cmake --preset <preset> -DMHF_MHFU_GENERATED={generated}")


if __name__ == "__main__":
    main()
