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
    p.add_argument("--award-call-site", nargs=2, metavar=("MODULE", "ADDRESS"),
                   help="EU research only: observe a locally identified direct call to the award writer")
    a = p.parse_args()

    user_data = os.path.join(ROOT, "user_data")
    overlays = os.path.join(user_data, "overlays", a.region)
    generated = os.path.join(user_data, "generated", a.region)
    region_dir = os.path.join(ROOT, "games", "mhfu", "regions", a.region)

    symbols = os.path.join(region_dir, "symbols.toml")
    if a.award_call_site:
        if a.region != "ULES01213":
            p.error("--award-call-site is limited to the EU research candidate")
        # Python 3.11+ for this optional research path; the regular prepare path is unchanged.
        import hashlib
        import tomllib
        with open(os.path.join(region_dir, "region.toml"), "rb") as stream:
            expected = tomllib.load(stream)["dev_executable"]
        with open(a.exe, "rb") as stream:
            actual = stream.read()
        if len(actual) != expected["size"] or hashlib.sha1(actual).hexdigest() != expected["sha1"]:
            p.error("research requires the exact prepared EU executable")
        del actual

    subprocess.run([tool(a.tools, "mhfu_extract_overlays"), "--iso", a.iso, "--exe", a.exe, "--out", overlays], check=True)

    if a.award_call_site:
        import shutil
        module, address = a.award_call_site
        try:
            pc = int(address, 16)
        except ValueError:
            p.error("invalid hexadecimal call-site address")
        if not 0 < pc <= 0xffffffff or pc % 4:
            p.error("call site must be an aligned 32-bit guest address")
        if module != "executable":
            with open(os.path.join(region_dir, "overlays.toml"), "rb") as stream:
                matches = [o for o in tomllib.load(stream)["overlay"] if o["name"] == module]
            if len(matches) != 1:
                p.error("unknown regional overlay")
            with open(os.path.join(overlays, module), "rb") as stream:
                actual = stream.read()
            if len(actual) != matches[0]["size"] or hashlib.sha256(actual).hexdigest() != matches[0]["sha256"]:
                p.error("research requires the exact regional overlay")
        # Preserve the sibling maps for region_data_entries. Never edit tracked
        # symbols or overwrite an ordinary generated build with research code.
        local_regions = os.path.join(user_data, "progress_research", "regions")
        regions = os.path.dirname(region_dir)
        for name in os.listdir(regions):
            source = os.path.join(regions, name, "symbols.toml")
            if os.path.isfile(source):
                destination = os.path.join(local_regions, name, "symbols.toml")
                os.makedirs(os.path.dirname(destination), exist_ok=True)
                shutil.copyfile(source, destination)
        symbols = os.path.join(local_regions, a.region, "symbols.toml")
        with open(symbols, encoding="utf-8") as stream:
            local_map = stream.read()
        if local_map.count("[patches]") != 1:
            p.error("expected a single regional patch table")
        # The recompiler checks that this address is a real emitted JAL to
        # the externally documented EU candidate, not an arbitrary instruction.
        patch = f'mh_progress_award_return = "{module} 0x{pc:08X} after-call 0x088551F0"'
        with open(symbols, "w", encoding="utf-8") as stream:
            stream.write(local_map.replace("[patches]", "[patches]\n" + patch, 1))
        generated = os.path.join(user_data, "generated", a.region + "-progress-research")
    subprocess.run([tool(a.tools, "mhf_recomp"), "--elf", a.exe, "--out", generated, "--name", "mhfu", "--parts", a.parts,
                    "--overlays", os.path.join(overlays, "overlays.toml"),
                    "--symbols", symbols, "--hook", "mh_overlay_prepare",
                    "--hook", "mh_supply_box_update", "--hook", "mh_smithy_create_list_update",
                    "--hook", "mh_smithy_improve_list_update", "--hook", "mh_smithy_panel_draw",
                    "--hook", "mh_smithy_model_update", "--hook", "mh_draw_wait",
                    "--hook", "mh_intro_title_screen"], check=True)
    print(f"\nGenerated code: {generated}\nConfigure with: cmake --preset <preset> -DMHF_MHFU_GENERATED={generated}")


if __name__ == "__main__":
    main()
