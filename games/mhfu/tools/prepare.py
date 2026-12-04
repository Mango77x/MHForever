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
import hashlib
from pathlib import Path
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def tool(build, name):
    for sub in ("games/mhfu", "platforms/psp", ""):
        for suffix in ("", ".exe"):
            path = os.path.join(build, sub, name + suffix)
            if os.path.exists(path):
                return path
    sys.exit(f"error: {name} not found under {build}; build the tools first")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--iso", required=True)
    p.add_argument("--exe", required=True)
    p.add_argument("--tools", required=True, help="CMake build folder that contains mhf_recomp and mhfu_extract_overlays")
    p.add_argument("--region", default="ULES01213")
    p.add_argument("--parts", default="32")
    p.add_argument("--offline-cheats", action="store_true", help="prepare the isolated FUComplete developer host")
    a = p.parse_args()

    user_data = os.path.join(ROOT, "user_data")
    overlays = os.path.join(user_data, "overlays", a.region)
    generated = os.path.join(user_data, "generated", a.region)
    region_dir = os.path.join(ROOT, "games", "mhfu", "regions", a.region)
    extra_hooks = []
    if a.offline_cheats:
        import tomllib
        if a.region != "ULJM05500-FUC":
            p.error("offline cheats require the verified FUComplete region")
        identity = tomllib.loads((Path(region_dir) / "region.toml").read_text())["dev_executable"]
        image = Path(a.exe).read_bytes()
        if len(image) != identity["size"] or hashlib.sha1(image).hexdigest() != identity["sha1"]:
            p.error("executable does not match the FUComplete region")
        generated += "-offline-cheats"
        overlays += "-offline-cheats"
        extra_hooks = ["--hook", "mh_player_health_delta"]

    subprocess.run([tool(a.tools, "mhfu_extract_overlays"), "--iso", a.iso, "--exe", a.exe, "--out", overlays], check=True)
    if a.offline_cheats:
        def overlay_ids(folder):
            entries = tomllib.loads((Path(folder) / "overlays.toml").read_text())["overlay"]
            return {(e["file_id"], e["load_address"], e["sha256"]) for e in entries}
        if overlay_ids(overlays) != overlay_ids(region_dir):
            p.error("overlay identities differ from the FUComplete region")
    subprocess.run([tool(a.tools, "mhf_recomp"), "--elf", a.exe, "--out", generated, "--name", "mhfu", "--parts", a.parts,
                    "--overlays", os.path.join(overlays, "overlays.toml"),
                    "--symbols", os.path.join(region_dir, "symbols.toml"), "--hook", "mh_overlay_prepare",
                    "--hook", "mh_supply_box_update", "--hook", "mh_smithy_create_list_update",
                    "--hook", "mh_smithy_improve_list_update", "--hook", "mh_smithy_panel_draw",
                    "--hook", "mh_smithy_model_update", "--hook", "mh_draw_wait",
                    "--hook", "mh_intro_title_screen", *extra_hooks], check=True)
    if a.offline_cheats:
        (Path(generated) / "offline_cheats_build.hpp").write_text(
            '#define MHF_DEBUG_EXE_SHA256 "' + hashlib.sha256(image).hexdigest() + '"\n')
    print(f"\nGenerated code: {generated}\nConfigure with: cmake --preset <preset> -DMHF_MHFU_GENERATED={generated}")


if __name__ == "__main__":
    main()
