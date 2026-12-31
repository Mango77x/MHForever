#!/usr/bin/env python3
"""Make a MHForever release on the maintainer's Windows PC (with WSL for Linux), step by step.

  release.py prepare <version>   branch release/<version> from origin/main, the version bumped everywhere it is written,
                                 the merged pull requests since the last release listed (PRS.md) and the notes'
                                 templates, committed as "Bump version to <version>"
  release.py build               every program for Windows, Linux and Android, the test suite, both archives and the APK;
                                 the macOS application, linked and tested on GitHub (docs/33-macos-release.md)
  release.py smoke               the downloads: no path of this PC inside, every program starts, the CLI's version,
                                 4 Ultimate boots hidden, and the update from the latest published release to this one
                                 (through a file:// release); the APK: its version, its games and the key it is signed with
  release.py pr                  push the branch and open "Bump version to <version>"
  release.py publish             once that pull request is merged: tag v<version> on main, the release with its notes and
                                 both archives and the APK, GitHub's checksums compared, and the real update from the
                                 previous one
  release.py status              what is done

Why on this PC and not in GitHub Actions: the game programs are built from code generated from the maintainer's own
copies of the games (user_data/generated), which never goes into the repository (scripts/check_repo_content.py).

The machine's paths are in user_data/release/release.toml (scripts/release/release.example.toml). Everything a release
makes goes into user_data/release/<version>/: logs, the archives and their .sha256 files (local checks only, never
uploaded), RELEASE_NOTES.md, RELEASE_TITLE_AND_DISCORD.md (written by hand from PRS.md), build-info.json (the commit
the archives were built from).
The steps after `prepare` read the version from CMakeLists.txt, so they run on the release branch.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import tomllib
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONFIG = ROOT / "user_data/release/release.toml"
REPO = "Mango77x/MHForever"
RELEASES = ROOT / "user_data/release"


# ---------------------------------------------------------------- helpers

def say(text: str) -> None:
    print(text, flush=True)


def fail(text: str) -> None:
    raise SystemExit(f"error: {text}")


def run(args: list[str], *, cwd: Path = ROOT, env: dict | None = None, log: Path | None = None, check: bool = True,
        capture: bool = False, timeout: int | None = None, stdin: str | None = None) -> subprocess.CompletedProcess:
    """Runs a program; with `log`, its output goes there (and the end of it to the screen when it fails)."""
    if env is not None and os.name == "nt":
        # Windows looks the program up in this process's PATH, not in the one given to it.
        found = shutil.which(str(args[0]), path=env.get("PATH"))
        if found:
            args = [found, *args[1:]]
    if log is not None:
        log.parent.mkdir(parents=True, exist_ok=True)
        with log.open("w", encoding="utf-8", errors="replace") as out:
            r = subprocess.run(args, cwd=cwd, env=env, stdout=out, stderr=subprocess.STDOUT, timeout=timeout)
        if check and r.returncode != 0:
            lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
            errors = [l for l in lines if re.search(r"\berror\b|FAILED", l)] or lines[-15:]
            say("\n".join(errors[:20]))
            fail(f"{' '.join(map(str, args[:3]))} failed (exit {r.returncode}); log: {log}")
        return r
    r = subprocess.run(args, cwd=cwd, env=env, text=True, encoding="utf-8", errors="replace",
                       capture_output=capture, timeout=timeout, input=stdin)
    if check and r.returncode != 0:
        fail(f"{' '.join(map(str, args[:4]))} failed (exit {r.returncode})" + (f": {r.stderr.strip()}" if capture else ""))
    return r


def git(*args: str) -> str:
    return run(["git", *args], capture=True).stdout.strip()


def gh(*args: str) -> str:
    return run(["gh", *args], capture=True).stdout.strip()


def config() -> dict:
    if not CONFIG.is_file():
        fail(f"{CONFIG} is missing: copy scripts/release/release.example.toml there and adjust it")
    with CONFIG.open("rb") as f:
        return tomllib.load(f)


def project_version() -> str:
    m = re.search(r"^project\(\s*MHForever\s+VERSION\s+([0-9][0-9.]*)\b", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"),
                  re.MULTILINE)
    if m is None:
        fail("cannot read project(MHForever VERSION ...) from CMakeLists.txt")
    return m.group(1)


def out_dir(version: str) -> Path:
    d = RELEASES / version
    d.mkdir(parents=True, exist_ok=True)
    return d


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def free_gb(path: str = "C:/") -> float:
    return shutil.disk_usage(path).free / 1e9


def guard_disk(cfg: dict) -> None:
    need = float(cfg.get("smoke", {}).get("min_free_gb", 2))
    if free_gb() < need:
        fail(f"only {free_gb():.1f} GB free on C: (the WSL disk grows there too); free some space and run the step again")


def wsl_path(path: Path) -> str:
    p = path.resolve().as_posix()
    if len(p) > 1 and p[1] == ":":
        return f"/mnt/{p[0].lower()}{p[2:]}"
    return p


def hook_env() -> dict:
    """The repository's commit hook runs `python3`, which Windows does not have: a shim for it, first in PATH."""
    shim = Path(tempfile.gettempdir()) / "mhforever-release-shim"
    shim.mkdir(exist_ok=True)
    (shim / "python3").write_text(f'#!/bin/sh\nexec "{Path(sys.executable).as_posix()}" "$@"\n', encoding="utf-8", newline="\n")
    env = dict(os.environ)
    env["PATH"] = str(shim) + os.pathsep + env.get("PATH", "")
    return env


def latest_release() -> dict:
    return json.loads(gh("release", "view", "--repo", REPO, "--json", "tagName,publishedAt,assets"))


def scratch_env(base: Path) -> dict:
    """Never the maintainer's own settings and saves: every CLI run gets folders of its own."""
    (base / "data").mkdir(parents=True, exist_ok=True)
    (base / "saves").mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env["MHF_DATA_DIR"] = str(base / "data")
    env["MHF_SAVES_DIR"] = str(base / "saves")
    env.pop("MHF_UPDATE_URL", None)
    return env


def write_info(version: str, **values) -> None:
    path = out_dir(version) / "build-info.json"
    info = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}
    info.update(values)
    info = {k: v for k, v in info.items() if v is not None}  # None removes a value
    path.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")


def read_info(version: str) -> dict:
    path = out_dir(version) / "build-info.json"
    return json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}


# ---------------------------------------------------------------- prepare

def bump(version: str, today: str) -> None:
    """Every place the version is written (as the bump commits of 0.13.x and 0.14.0 changed them)."""
    def edit(rel: str, pattern: str, replacement: str, count: int = 1) -> None:
        path = ROOT / rel
        text = path.read_bytes().decode("utf-8")
        new, n = re.subn(pattern, replacement, text, count=count, flags=re.MULTILINE)
        if n != count:
            fail(f"{rel}: expected {count} match(es) of {pattern!r}, found {n}")
        path.write_bytes(new.encode("utf-8"))

    edit("CMakeLists.txt", r"^(project\(\s*MHForever\s+VERSION\s+)[0-9.]+", rf"\g<1>{version}")
    edit("launcher/ui/package.json", r'^(  "version": ")[^"]+(")', rf"\g<1>{version}\g<2>")
    edit("launcher/ui/package-lock.json", r'^(  "version": ")[^"]+(")', rf"\g<1>{version}\g<2>")
    edit("launcher/ui/package-lock.json", r'^(      "version": ")[^"]+(",\r?\n      "license")', rf"\g<1>{version}\g<2>")
    edit("launcher/ui/src/bridge.ts", r"(version: ')[0-9.]+(-dev')", rf"\g<1>{version}\g<2>")
    edit("docs/00-overview.md", r"\(as of [0-9.]+, \d{4}-\d{2}-\d{2}\)", f"(as of {version}, {today})")
    edit("docs/10-roadmap.md", r"\(v[0-9.]+ on \d{4}-\d{2}-\d{2}\)", f"(v{version} on {today})")


def merged_since_last_release() -> str:
    last = latest_release()
    since = last["publishedAt"]
    prs = json.loads(gh("pr", "list", "--repo", REPO, "--state", "merged", "--base", "main", "--limit", "200",
                        "--search", f"merged:>={since[:10]}", "--json", "number,title,author,mergedAt,url,body"))
    prs = [p for p in prs if p["mergedAt"] >= since and not p["title"].startswith("Bump version")]
    lines = [f"# Merged since {last['tagName']} ({since})", ""]
    for p in sorted(prs, key=lambda p: p["mergedAt"]):
        first = next((l.strip() for l in (p["body"] or "").splitlines() if l.strip()), "")
        lines.append(f"- #{p['number']} {p['title']} (@{p['author']['login']}, {p['mergedAt'][:10]})")
        if first:
            lines.append(f"  {first[:300]}")
    return "\n".join(lines) + "\n"


NOTES_TEMPLATE = """## New

-

## Fixed

-

## Notes

- **Windows**: `MHForever-{v}-windows-x64.zip`. Your settings and saves live outside the program folder, so unzipping a
  new version never touches them.
- **Linux**: `MHForever-{v}-linux-x64.tar.gz`. Built on Ubuntu 24.04 (glibc 2.38 or newer).
{android}{macos}- **Updating from {prev}**: the launcher offers it ("Update now"), checks the download and restarts.
- If something looks wrong, please send your `game.log` on Discord, https://discord.gg/6xrxY2buDf

## Download

Windows: `MHForever-{v}-windows-x64.zip`. Unzip it anywhere you can write to and run `MHForever.exe`. The programs are not
digitally signed, so Windows SmartScreen may show "Windows protected your PC": choose "More info" and then "Run anyway".

Linux: `MHForever-{v}-linux-x64.tar.gz`. Extract it and run `./MHForever` (if your file manager removed the execute
permission, the README inside has the `chmod` line).

{android_install}You need your own copy of the game; the archives contain no game data, no texture pack, no FUComplete and no Freedom DX
files. The code is on GitHub under GPL-3.0-or-later.
"""

TITLE_TEMPLATE = """# GitHub release

**Title:** `MHForever {v}: `
**Description:** RELEASE_NOTES.md in this folder.

# Discord announcement

@Announcements
# MHForever {v} is out!:tada:

:arrow_down: Update from inside the launcher ("Update now") or download it here: https://github.com/{repo}/releases/tag/v{v}
"""


# Only in the notes of a release with an APK ([android] in release.toml).
ANDROID_DOWNLOAD = """- **Android**: `MHForever-{v}-android-arm64.apk`. Android 8 or newer.
"""
MACOS_DOWNLOAD = """- **macOS**: `MHForever-{v}-macos-arm64.zip`. Apple silicon (M1 or newer), macOS 13 or newer. Unzip it, move MHForever
  to Applications and open it. The first time macOS stops it, because the application is not registered with Apple: open
  System Settings > Privacy & Security and press **Open Anyway**.
"""
ANDROID_INSTALL = """Android: `MHForever-{v}-android-arm64.apk`. Open it on your phone and allow your browser to install apps when Android
asks. A new version installs over the one you have and keeps your games and saves.

"""


def cmd_prepare(args) -> None:
    version = args.version
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        fail("the version looks like 0.15.0")
    if git("status", "--porcelain", "--untracked-files=no"):
        fail("the working tree has changes: commit or set them aside first")
    run(["git", "fetch", "-q", "origin"])
    if run(["git", "rev-parse", "-q", "--verify", f"refs/tags/v{version}"], check=False, capture=True).returncode == 0:
        fail(f"v{version} is already tagged")
    branch = f"release/{version}"
    run(["git", "switch", "-c", branch, args.base])
    today = datetime.date.today().isoformat()
    bump(version, today)
    out = out_dir(version)
    prev = latest_release()["tagName"].lstrip("v")
    (out / "PRS.md").write_text(merged_since_last_release(), encoding="utf-8")
    apk = bool(config().get("android"))
    android = {"android": ANDROID_DOWNLOAD.format(v=version) if apk else "",
               "android_install": ANDROID_INSTALL.format(v=version) if apk else "",
               "macos": MACOS_DOWNLOAD.format(v=version) if config().get("macos") else ""}
    for name, template in (("RELEASE_NOTES.md", NOTES_TEMPLATE), ("RELEASE_TITLE_AND_DISCORD.md", TITLE_TEMPLATE)):
        if not (out / name).exists():
            (out / name).write_text(template.format(v=version, prev=prev, repo=REPO, **android), encoding="utf-8")
    run(["git", "add", "-u"])
    run(["git", "commit", "-q", "-m", f"Bump version to {version}"], env=hook_env())
    say(f"{branch}: version {version} committed ({git('rev-parse', '--short', 'HEAD')}).")
    say(f"Next: write {out / 'RELEASE_NOTES.md'} and RELEASE_TITLE_AND_DISCORD.md from PRS.md, add the README and roadmap")
    say("lines the release changes (commit them on this branch), then `release.py build`.")


# ---------------------------------------------------------------- build

def msvc_env(cfg: dict) -> dict:
    """The environment Visual Studio's vcvars64.bat sets, with its CMake and Ninja first in PATH."""
    w = cfg["windows"]
    with tempfile.NamedTemporaryFile("w", suffix=".cmd", delete=False) as f:
        f.write(f'@call "{w["vcvars"]}" >nul 2>&1\n@set\n')
        script = f.name
    try:
        out = subprocess.run(["cmd", "/d", "/c", script], capture_output=True, text=True, errors="replace").stdout
    finally:
        os.unlink(script)
    env = {}
    for line in out.splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            env["PATH" if key.upper() == "PATH" else key] = value  # cmd prints it as "Path"
    if "VCToolsInstallDir" not in env:
        fail(f"vcvars did not set up Visual Studio: {w['vcvars']}")
    env["PATH"] = os.pathsep.join([w["cmake_bin"], w["ninja_bin"], env.get("PATH", "")])
    return env


def listed(value) -> list[str]:
    """A setting that takes one path or a list of them (each 3DS title's code, each cartridge to smoke-test)."""
    if not value:
        return []
    return [value] if isinstance(value, str) else [v for v in value if v]


# package_release.py's option for each program -> where a build folder puts it. A release builds everything in one folder
# per system (cmake/game_editions.cmake), so what the programs share is compiled once.
PROGRAMS = {
    "--game": "games/mhfu/mhfu",
    "--game-us": "games/mhfu/mhfu-us",
    "--game-jp": "games/mhfu/mhfu-jp",
    "--game-fuc": "games/mhfu/mhfu-fuc",
    "--game-mhf1": "games/mhf1/mhf1",
    "--game-mhf1-us": "games/mhf1/mhf1-us",
    "--game-mhf1-jp": "games/mhf1/mhf1-jp",
    "--game-mhf1-fdx": "games/mhf1/mhf1-fdx",
    "--game-mhf1-fdx-us": "games/mhf1/mhf1-fdx-us",
    "--game-mhf1-fdx-jp": "games/mhf1/mhf1-fdx-jp",
    "--game-mhf1-fdx-en": "games/mhf1/mhf1-fdx-en",
    "--game-mhf2": "games/mhf2/mhf2",
    "--game-mhf2-us": "games/mhf2/mhf2-us",
    "--game-mhp3-jp": "games/mhp3/mhp3-jp",
    "--game-mhp3-hd": "games/mhp3/mhp3-hd",
    "--game-mhdos-en": "games/mhdos/mhdos-en",
    "--runtime-3ds": "platforms/3ds/mhf_3ds_play",
    "--patch-tool": "platforms/3ds/mhf_code_patch",
    "--runtime-wiiu": "platforms/wiiu/mhf_wiiu_play",
}
GAMES = sorted(p.rsplit("/", 1)[1] for p in PROGRAMS.values() if p.startswith("games/"))


def package_programs(build: str, suffix: str, codes_3ds: list[str], codes_wiiu: list[str]) -> list[str]:
    """The programs and the 3DS and Wii U games' code, as package_release.py's options."""
    args: list[str] = []
    for option, path in PROGRAMS.items():
        if {"--runtime-3ds": codes_3ds, "--runtime-wiiu": codes_wiiu}.get(option, True):
            args += [option, f"{build}/{path}{suffix}"]
    for option, codes in (("--code-3ds", codes_3ds), ("--code-wiiu", codes_wiiu)):
        for code in codes:
            args += [option, code]
    return args


def windows_build(cfg: dict) -> Path:
    return ROOT / cfg["windows"].get("build", "build/release")


def windows_package_args(cfg: dict, version: str, out: Path) -> list[str]:
    build = windows_build(cfg)
    launcher = build / "launcher"
    codes = [[str(ROOT / code) for code in listed(cfg["windows"].get(kind))] for kind in ("code_3ds", "code_wiiu")]
    return [sys.executable, str(ROOT / "scripts/package_release.py"), "--platform", "windows", "--version", version,
            "--launcher", str(launcher / "MHForever.exe"), "--launcher-cli", str(launcher / "MHForever-cli.exe"),
            "--fonts", str(launcher / "fonts"), "--ffmpeg-dlls", str(launcher), "--out", str(out),
            *package_programs(build.as_posix(), ".exe", *codes)]


def build_windows(cfg: dict, version: str, out: Path) -> None:
    env = msvc_env(cfg)
    logs = out / "logs"
    build = windows_build(cfg)
    say(f"== Windows {build}")
    run(["cmake", "-G", "Ninja", "-S", ".", "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
         f"-DMHF_GENERATED_DIR={(ROOT / 'user_data/generated').as_posix()}", *listed(cfg["windows"].get("cmake_options"))],
        env=env, log=logs / "win_configure.log")
    run(["cmake", "--build", str(build)], env=env, log=logs / "win_build.log")
    guard_disk(cfg)
    say("== Windows tests")
    r = run(["ctest", "--test-dir", str(build), "-j", "4"], env=env, log=logs / "win_ctest.log", check=False)
    summary = [l for l in (logs / "win_ctest.log").read_text(errors="replace").splitlines() if "tests passed" in l]
    say(summary[0] if summary else "ctest gave no summary")
    if r.returncode != 0:
        fail(f"tests failed; log: {logs / 'win_ctest.log'}")
    cli = windows_build(cfg) / "launcher/MHForever-cli.exe"
    reported = run([str(cli), "--version"], capture=True).stdout.strip()
    if reported != f"MHForever {version}":
        fail(f"the built CLI says {reported!r}, not MHForever {version}")
    say("== Windows archive")
    run(windows_package_args(cfg, version, out), log=logs / "win_package.log")
    say((logs / "win_package.log").read_text().strip())


def write_linux_env(cfg: dict, version: str, out: Path, extra: dict) -> Path:
    """The settings scripts/release/*_linux.sh read (a bash file they source)."""
    l = cfg["linux"]
    tree = l["tree"].rstrip("/")
    build = f"{tree}/{l.get('build', 'build_release')}"
    package = package_programs(build, "", listed(l.get("code_3ds")), listed(l.get("code_wiiu")))
    values = {
        "V": version,
        "TREE": tree,
        "WT": wsl_path(ROOT),
        "OUT": wsl_path(out),
        "BUILD": build,
        "CMAKE_OPTIONS": l.get("cmake_options", ""),
        "MIN_FREE_MB": str(int(float(cfg.get("smoke", {}).get("min_free_gb", 2)) * 1000)),
        **extra,
    }
    lines = ["# Written by scripts/release/release.py for this release; sourced by scripts/release/*_linux.sh."]
    lines += [f"{k}={shlex_quote(v)}" for k, v in values.items()]
    lines.append("PACKAGE=(" + " ".join(shlex_quote(a) for a in package) + ")")
    path = out / "linux.env"
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return path


def shlex_quote(value: str) -> str:
    return "'" + str(value).replace("'", "'\"'\"'") + "'"


def wsl(script: str, env_file: Path, log: Path, timeout: int | None = None) -> None:
    run(["wsl", "--", "bash", wsl_path(ROOT / "scripts/release" / script), wsl_path(env_file)], log=log, timeout=timeout)


def cmd_build(args) -> None:
    cfg = config()
    version = project_version()
    out = out_dir(version)
    if git("status", "--porcelain", "--untracked-files=no"):
        fail("the working tree has changes: the archives must come from a commit")
    head, tree = git("rev-parse", "HEAD"), git("rev-parse", "HEAD^{tree}")
    guard_disk(cfg)
    if cfg.get("android"):
        android_key(cfg)  # before the hours of building
    everything = not (args.windows_only or args.linux_only or args.android_only or args.macos_only)
    if everything or args.windows_only:
        build_windows(cfg, version, out)
    if everything or args.linux_only:
        say("== Linux (WSL)")
        src = out / "src-linux.tar" # Android has its own: both can be built at the same time
        run(["git", "archive", "--format=tar", "-o", str(src), "HEAD"])
        env_file = write_linux_env(cfg, version, out, {"SRC_TAR": wsl_path(src)})
        wsl("build_linux.sh", env_file, out / "logs" / "linux_build.log")
        say("\n".join((out / "logs" / "linux_build.log").read_text(errors="replace").splitlines()[-6:]))
        src.unlink()
    if everything or args.android_only:
        build_android(cfg, version, out)
    if cfg.get("macos") and (everything or args.macos_only):
        build_macos(cfg, version, out)
        write_info(version, macos_tree=tree)
        if args.macos_only:
            say(f"Built {macos_path(version).name} from {head[:10]}; GitHub tested it.")
            return  # the other systems' archives and their smoke tests stay as they are
    # New archives: earlier smoke runs no longer count.
    write_info(version, commit=head, tree=tree, built=datetime.datetime.now().isoformat(timespec="seconds"),
               smoke=None, smoke_windows=None, smoke_linux=None, smoke_android=None)
    say(f"Built {version} from {head[:10]}. Next: `release.py smoke`.")


# ---------------------------------------------------------------- macOS

def macos_path(version: str) -> Path:
    return out_dir(version) / f"MHForever-{version}-macos-arm64.zip"


def build_macos(cfg: dict, version: str, out: Path) -> None:
    """The games' code is compiled here and left in a draft release, which only the maintainers see; the workflow
    macos.yml links the programs with it on a Mac, tests the application and puts it in the same draft."""
    m = cfg["macos"]
    say("== macOS")
    folder = Path(m["out"])
    codes = [x for c in listed(m.get("code_3ds")) for x in ("--code-3ds", c)]
    run([sys.executable, "scripts/release/mac_code.py", "--zig", m["zig"], "--out", str(folder), "--generated",
         "user_data/generated", *codes], log=out / "logs" / "mac_code.log")
    guard_disk(cfg)
    packed = folder / "macos-code.zip"
    packed.unlink(missing_ok=True)
    with zipfile.ZipFile(packed, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for part in ("generated", "code"):
            for file in sorted((folder / part).rglob("*")):
                if file.is_file():
                    z.write(file, file.relative_to(folder).as_posix())
    say(f"the games' code: {packed.stat().st_size / 1e6:.0f} MB")
    branch, head = git("branch", "--show-current"), git("rev-parse", "HEAD")
    run(["git", "push", "-u", "origin", branch])
    draft = json.loads(gh("api", "-X", "POST", f"repos/{REPO}/releases", "-F", "draft=true", "-f", f"tag_name=macos-build-{version}",
                          "-f", f"name=macOS build of {version} (not a release)"))
    try:
        # curl and not gh: the draft has no tag, and gh reads a whole file into memory.
        token = gh("auth", "token")
        url = f"https://uploads.github.com/repos/{REPO}/releases/{draft['id']}/assets?name={packed.name}"
        run(["curl", "-sSf", "-o", os.devnull, "-K", "-", "-X", "POST", "-H", "Content-Type: application/zip", "-T", str(packed), url],
            stdin=f'header = "Authorization: Bearer {token}"\n')
        packed.unlink()
        started = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(minutes=1)
        gh("workflow", "run", "macos.yml", "--repo", REPO, "--ref", branch, "-f", f"release_id={draft['id']}")
        found = None
        while found is None:
            time.sleep(10)
            runs = json.loads(gh("run", "list", "--repo", REPO, "--workflow", "macos.yml", "--branch", branch, "--json",
                                 "databaseId,createdAt,headSha,url"))
            found = next((r for r in runs if r["headSha"] == head
                          and datetime.datetime.fromisoformat(r["createdAt"].replace("Z", "+00:00")) > started), None)
            if datetime.datetime.now(datetime.timezone.utc) - started > datetime.timedelta(minutes=10) and found is None:
                fail("GitHub did not start macos.yml")
        say(found["url"])
        done = run(["gh", "run", "watch", str(found["databaseId"]), "--repo", REPO, "--exit-status", "--interval", "30"],
                   log=out / "logs" / "mac_run.log", check=False)
        if done.returncode != 0:
            fail(f"the macOS build failed: {found['url']}")
        assets = json.loads(gh("api", f"repos/{REPO}/releases/{draft['id']}"))["assets"]
        asset = next(a for a in assets if a["name"] == macos_path(version).name)
        with macos_path(version).open("wb") as file:
            subprocess.run(["gh", "api", "-H", "Accept: application/octet-stream", f"repos/{REPO}/releases/assets/{asset['id']}"],
                           stdout=file, check=True)
        if asset.get("digest", "").removeprefix("sha256:") != sha256(macos_path(version)):
            fail("the macOS application did not download whole")
    finally:
        gh("api", "-X", "DELETE", f"repos/{REPO}/releases/{draft['id']}")
    say(f"{macos_path(version).name}: {macos_path(version).stat().st_size / 1e6:.0f} MB, linked and tested on GitHub")


# ---------------------------------------------------------------- Android

def apk_path(version: str) -> Path:
    return out_dir(version) / f"MHForever-{version}-android-arm64.apk"


def android_key(cfg: dict) -> tuple[Path, dict]:
    """The release key and the environment Gradle reads its password from. Android only updates an app with the key it was
    installed with, so an APK signed with any other one (the debug key) must never be published."""
    a = cfg["android"]
    keystore, secret = ROOT / a["keystore"], ROOT / a["password_file"]
    for f in (keystore, secret):
        if not f.is_file():
            fail(f"{f} is missing: the Android release key (docs/19-android.md, section 3)")
    password = secret.read_text(encoding="utf-8").strip()
    env = dict(os.environ)
    env.update(MHF_KEYSTORE_PASSWORD=password, MHF_KEY_PASSWORD=password, JAVA_HOME=a["jdk"], ANDROID_HOME=a["sdk"])
    return keystore, env


def android_tool(cfg: dict, name: str) -> str:
    tools = sorted((Path(cfg["android"]["sdk"]) / "build-tools").glob("*"))
    found = next((str(p) for p in reversed([t / f"{name}{s}" for t in tools for s in (".exe", ".bat")]) if p.is_file()), None)
    if found is None:
        fail(f"{name} is not in the Android SDK's build-tools")
    return found


def build_android(cfg: dict, version: str, out: Path) -> None:
    if not cfg.get("android"):
        say("== Android: no [android] in release.toml, no APK in this release")
        return
    a = cfg["android"]
    say("== Android (WSL)")
    keystore, env = android_key(cfg)
    src = out / "src-android.tar"
    run(["git", "archive", "--format=tar", "-o", str(src), "HEAD"])
    tree = a["tree"].rstrip("/")
    values = {"TREE": tree, "WT": wsl_path(ROOT), "OUT": wsl_path(out), "SRC_TAR": wsl_path(src), "NDK": a["ndk"], "ABI": "arm64",
              "CODE_3DS": a.get("code_3ds", ""), "PATCH_TOOL": a.get("patch_tool", ""),
              "CODE_WIIU": a.get("code_wiiu", ""),
              "MIN_FREE_MB": str(int(float(cfg.get("smoke", {}).get("min_free_gb", 2)) * 1000))}
    lines = ["# Written by scripts/release/release.py for this release; sourced by scripts/release/build_android.sh."]
    lines += [f"{k}={shlex_quote(v)}" for k, v in values.items()]
    env_file = out / "android.env"
    env_file.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    wsl("build_android.sh", env_file, out / "logs" / "android_build.log")
    src.unlink()
    say("== Android app")
    stage = out / "android-stage"
    shutil.rmtree(stage, ignore_errors=True)
    archive = out / "android-stage.tar"
    with tarfile.open(archive) as t:
        t.extractall(stage, filter="data")
    archive.unlink()
    project = ROOT / "platforms/android"
    gradle = project / ("gradlew.bat" if os.name == "nt" else "gradlew")
    run([str(gradle), "assembleRelease", "--no-daemon", "--console=plain", f"-PmhfStage={stage.as_posix()}",
         f"-PmhfKeystore={keystore.as_posix()}"], cwd=project, env=env, log=out / "logs" / "android_gradle.log")
    shutil.rmtree(stage, ignore_errors=True)
    apk = apk_path(version)
    shutil.copy(project / "app/build/outputs/apk/release/app-release.apk", apk)
    Path(f"{apk}.sha256").write_text(f"{sha256(apk)}  {apk.name}\n", encoding="utf-8", newline="\n")
    say(f"{apk.name}: {apk.stat().st_size / 1e6:.0f} MB")


def smoke_android(cfg: dict, version: str) -> None:
    """What can be checked without a phone: the version, the games inside, and that it is signed with the release key."""
    say("== Android app")
    apk = apk_path(version)
    if not apk.is_file() or Path(f"{apk}.sha256").read_text().split()[0] != sha256(apk):
        fail(f"{apk.name} is missing or does not match its .sha256: run `release.py build --android-only`")
    check_no_home_paths(apk)
    _, env = android_key(cfg)
    badging = run([android_tool(cfg, "aapt2"), "dump", "badging", str(apk)], capture=True).stdout
    if f"versionName='{version}'" not in badging:
        fail(f"the APK is not version {version}")
    with zipfile.ZipFile(apk) as z:
        inside = "\n".join(z.namelist())
    games = sorted(re.findall(r"lib/arm64-v8a/lib(mh(?:fu|f1|f2|p3|dos)(?:-[a-z0-9]+)*)\.so", inside))
    wanted = GAMES
    if games != wanted:
        fail(f"the APK has {', '.join(games)}, not {', '.join(wanted)}")
    codes = re.findall(r"assets/code/arm64-v8a/([0-9A-F]{16}\.(?:so|patch))", inside)
    if cfg["android"].get("code_3ds") and (not codes or "libmhf_3ds_play.so" not in inside):
        fail("the APK lacks the 3DS games: their program or their code")
    if cfg["android"].get("code_wiiu") and (not any(c.startswith("00050000") for c in codes) or "libmhf_wiiu_play.so" not in inside):
        fail("the APK lacks the Wii U games: their program or their code")
    signer = run([android_tool(cfg, "apksigner"), "verify", "--print-certs", str(apk)], env=env, capture=True).stdout
    if "CN=Android Debug" in signer or "SHA-256" not in signer:
        fail("the APK is not signed with the release key")
    say(f"{version} with {', '.join(games + codes)}; signed with the release key")


# ---------------------------------------------------------------- smoke

def archives(version: str, windows: bool = True, linux: bool = True) -> tuple[Path, Path]:
    """Both archives' paths; the ones asked for must exist and match their .sha256."""
    out = out_dir(version)
    z, t = out / f"MHForever-{version}-windows-x64.zip", out / f"MHForever-{version}-linux-x64.tar.gz"
    for a in [a for a, wanted in ((z, windows), (t, linux)) if wanted]:
        if not a.is_file():
            fail(f"{a.name} is missing: run `release.py build`")
        recorded = (a.parent / f"{a.name}.sha256").read_text().split()[0]
        if recorded != sha256(a):
            fail(f"{a.name} does not match its .sha256")
    return z, t


def previous_archive(version: str, suffix: str) -> tuple[str, Path]:
    """The latest published release's archive for this system (the one players update from), downloaded once."""
    last = latest_release()
    prev = last["tagName"].lstrip("v")
    if prev == version:
        fail(f"{version} is already the latest release")
    asset = next((a for a in last["assets"] if a["name"].endswith(suffix)), None)
    if asset is None:
        fail(f"{last['tagName']} has no {suffix}")
    folder = out_dir(prev)
    path = folder / asset["name"]
    digest = asset.get("digest", "").removeprefix("sha256:")
    if not path.is_file() or sha256(path) != digest:
        say(f"downloading {asset['name']}")
        run(["gh", "release", "download", last["tagName"], "--repo", REPO, "--pattern", asset["name"], "--dir", str(folder),
             "--clobber"])
        if sha256(path) != digest:
            fail(f"{asset['name']} does not match GitHub's checksum")
    return prev, path


def release_json(path: Path, version: str, archive: Path) -> Path:
    """A release as GitHub's API describes it, for the updater's test address (MHF_UPDATE_URL)."""
    data = {"tag_name": f"v{version}", "html_url": f"https://github.com/{REPO}/releases/tag/v{version}",
            "assets": [{"name": archive.name, "size": archive.stat().st_size, "digest": f"sha256:{sha256(archive)}",
                        "browser_download_url": "file:///" + archive.resolve().as_posix().lstrip("/")}]}
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def check_no_home_paths(archive: Path) -> None:
    """No file of a download may name this PC's user: a path of the build left in a program (an assertion's, a .pdb's)."""
    name = re.escape(Path.home().name.encode())
    home = re.compile(rb"(?:[\\/]Users|/home)[\\/]+" + name + rb"[\\/][ -~]{0,120}", re.IGNORECASE)
    if archive.suffix == ".gz":
        with tarfile.open(archive) as t:
            found = {m.name: home.search(t.extractfile(m).read()) for m in t if m.isfile()}
    else:
        with zipfile.ZipFile(archive) as z:
            found = {n: home.search(z.read(n)) for n in z.namelist()}
    bad = [f"{n}: {hit.group().decode('ascii', 'replace')}" for n, hit in found.items() if hit]
    if bad:
        fail(f"{archive.name} has paths of this PC in {len(bad)} files:\n  " + "\n  ".join(bad[:5]))
    say(f"{archive.name}: no paths of this PC")


def programs_folder(release: Path) -> Path:
    return release / "app" if (release / "app").is_dir() else release


def windows_cli(release: Path) -> Path:
    """An unzipped Windows release's CLI: in app/ since 0.14.1, beside the launcher before."""
    apps = programs_folder(release)
    return apps / "MHForever-cli.exe" if (apps / "MHForever-cli.exe").is_file() else release / "MHForever-cli.exe"


def check_root(release: Path, allowed: set[str]) -> None:
    """With the app/ layout, only the launcher's files (and what the test put there itself) are beside app/."""
    if not (release / "app").is_dir():
        return
    extra = sorted(set(os.listdir(release)) - allowed)
    if extra:
        fail(f"left beside the launcher after the update: {', '.join(extra)}")


def unzip(archive: Path, into: Path) -> Path:
    with zipfile.ZipFile(archive) as z:
        z.extractall(into)
    return next(p for p in into.iterdir() if p.is_dir())


def smoke_windows(cfg: dict, version: str, zip_path: Path, work: Path) -> None:
    say("== Windows archive")
    check_no_home_paths(zip_path)
    x = unzip(zip_path, work / "fresh")
    env = scratch_env(work / "fresh")
    apps = programs_folder(x)
    cli = windows_cli(x)
    reported = run([str(cli), "--version"], env=env, capture=True).stdout.strip()
    if reported != f"MHForever {version}":
        fail(f"the archive's CLI says {reported!r}")
    say(f"{reported}; beside the launcher: {' '.join(sorted(os.listdir(x)))}")
    # The game programs and the 3DS runtime (lowercase: Windows matches names without case, and MHForever.exe is the
    # launcher's window, which would stay open).
    games = sorted(p for p in apps.glob("*.exe") if p.name.startswith(("mhfu", "mhf1", "mhf2", "mhp3", "mhdos", "mhf_")))
    for exe in games:
        r = run([str(exe)], env=env, check=False, capture=True, timeout=30)
        said = (r.stdout + r.stderr).strip().splitlines()
        # A missing DLL ends a Windows program before main with 0xC0000135 and says nothing.
        if r.returncode not in (0, 1, 2) or not said:
            fail(f"{exe.name} did not start (exit {r.returncode:#x})")
    say(f"{len(games)} programs start")
    images = listed(cfg.get("smoke", {}).get("mh4u_image"))
    if images and (apps / "mhf_3ds_play.exe").is_file():
        codes = sorted((apps / "code").glob("0004*.dll"))
        if len(codes) < len(images):
            fail(f"the archive has {len(codes)} 3DS code libraries for {len(images)} cartridges to test")
        # The cartridges in the order of the title ids in code/ (smoke.mh4u_image lists them the same way).
        for n, (image, code) in enumerate(zip(images, codes)):
            shot = work / f"menu-windows-{code.stem}.ppm"
            env3 = dict(env, MHF_MENU_SHOT=f"300,{shot},n")
            run([str(apps / "mhf_3ds_play.exe"), image, "--code", str(code), "--data", str(work / f"run3ds{n}"),
                 "--hidden", "--frames", "400"], env=env3, log=work / f"run3ds{n}.log", timeout=600)
            if not shot.is_file() or shot.stat().st_size < 100000:
                fail(f"4 Ultimate ({code.stem}) did not reach its menu (no menu dump)")
            say(f"4 Ultimate {code.stem} boots hidden and its in-game menu draws")
            shutil.copy(shot, out_dir(version) / f"smoke-menu-windows-{code.stem}.ppm")
    images = listed(cfg.get("smoke", {}).get("wiiu_image"))
    if images and (apps / "mhf_wiiu_play.exe").is_file():
        codes = sorted((apps / "code").glob("0005*.dll"))
        if len(codes) < len(images):
            fail(f"the archive has {len(codes)} Wii U code libraries for {len(images)} discs to test")
        for n, (image, code) in enumerate(zip(images, codes)):
            pictures = work / f"wiiu{n}"
            pictures.mkdir()
            # Its data folder's shaders and save start empty, as a player's.
            run([str(apps / "mhf_wiiu_play.exe"), image, "--code", str(code), "--data", str(work / f"runwiiu{n}"),
                 "--hidden", "--frames", "900", "--dump", str(pictures), "--every", "300"], env=env,
                log=work / f"runwiiu{n}.log", timeout=600)
            drawn = [p for p in pictures.iterdir() if len(set(p.read_bytes()[1024::997])) > 16]
            if not drawn:
                fail(f"3 Ultimate for Wii U ({code.stem}) draws nothing")
            say(f"3 Ultimate for Wii U {code.stem} boots hidden and draws")


def update_windows(version: str, zip_path: Path, work: Path) -> None:
    prev, old_zip = previous_archive(version, "windows-x64.zip")
    say(f"== Windows update {prev} -> {version}")
    x = unzip(old_zip, work / "update")
    env = scratch_env(work / "update")
    (x / "memstick" / "PSP" / "SAVEDATA").mkdir(parents=True)
    (x / "memstick" / "PSP" / "SAVEDATA" / "test.bin").write_text("save")
    env["MHF_UPDATE_URL"] = "file:///" + release_json(work / "latest.json", version, zip_path).resolve().as_posix().lstrip("/")
    r = run([str(windows_cli(x)), "--update"], env=env, capture=True, check=False, timeout=1800)
    if r.returncode != 0 or f"{version} is installed" not in r.stdout:
        fail(f"the {prev} updater did not install {version}: {r.stdout.strip()} {r.stderr.strip()[-300:]}")
    apps = programs_folder(x)
    cli = windows_cli(x)
    run([str(cli), "--list"], env=env, capture=True)  # its first start tidies what the update left
    reported = run([str(cli), "--version"], env=env, capture=True).stdout.strip()
    if reported != f"MHForever {version}":
        fail(f"after the update the CLI says {reported!r}")
    check_root(x, {"MHForever.exe", "README.txt", "app", "memstick"})
    if (x / "memstick" / "PSP" / "SAVEDATA" / "test.bin").read_text() != "save":
        fail("the update touched the player's files")
    say(f"{prev} updates to {version}; beside the launcher: {' '.join(sorted(os.listdir(x)))}")


def cmd_smoke(args) -> None:
    cfg = config()
    version = project_version()
    # One system's archive can be tested before the other is built.
    everything = not (args.windows_only or args.linux_only or args.android_only)
    systems = {"smoke_windows": everything or args.windows_only, "smoke_linux": everything or args.linux_only}
    if cfg.get("android"):
        systems["smoke_android"] = everything or args.android_only
    zip_path, tar_path = archives(version, windows=systems["smoke_windows"], linux=systems["smoke_linux"])
    out = out_dir(version)
    work = Path(tempfile.mkdtemp(prefix="mhf-smoke-", dir=out))
    try:
        if systems["smoke_windows"]:
            smoke_windows(cfg, version, zip_path, work)
            update_windows(version, zip_path, work)
        if systems["smoke_linux"]:
            say("== Linux archive and update (WSL)")
            check_no_home_paths(tar_path)
            prev, old_tar = previous_archive(version, "linux-x64.tar.gz")
            images = listed(cfg.get("smoke", {}).get("mh4u_image"))
            env_file = write_linux_env(cfg, version, out, {
                "ARCHIVE": wsl_path(tar_path), "PREV": prev, "PREV_ARCHIVE": wsl_path(old_tar),
                "MH4U_IMAGES": "|".join(wsl_path(Path(i)) for i in images), "REAL_UPDATE": "0",
                "WIIU_IMAGES": "|".join(wsl_path(Path(i)) for i in listed(cfg.get("smoke", {}).get("wiiu_image")))})
            wsl("smoke_linux.sh", env_file, out / "logs" / "linux_smoke.log", timeout=3600)
            say("\n".join(l for l in (out / "logs" / "linux_smoke.log").read_text(errors="replace").splitlines() if l.strip()))
        if systems.get("smoke_android"):
            smoke_android(cfg, version)
        # Each system's run is recorded; the release counts as smoke-tested once all have passed on this build.
        now = datetime.datetime.now().isoformat(timespec="seconds")
        write_info(version, **{k: now for k, ran in systems.items() if ran})
        info = read_info(version)
        if all(k in info for k in systems):
            write_info(version, smoke=now)
            say(f"Smoke tests passed. Next: `release.py pr`.")
        else:
            say("Smoke tests passed for this system; run the others before `release.py pr`.")
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ---------------------------------------------------------------- pr and publish

def cmd_pr(args) -> None:
    version = project_version()
    branch = git("branch", "--show-current")
    if branch != f"release/{version}":
        fail(f"on {branch}, not release/{version}")
    info = read_info(version)
    if info.get("commit") != git("rev-parse", "HEAD") or "smoke" not in info:
        fail("build and smoke-test this commit first (`release.py build`, `release.py smoke`)")
    prs = re.findall(r"^- #(\d+) (.+?) \(@", (out_dir(version) / "PRS.md").read_text(encoding="utf-8"), re.MULTILINE)
    body = f"Version bump for {version}" + (": " + ", ".join(f"{t} (#{n})" for n, t in prs) if prs else "") + ".\n\n" \
           "Both archives are built and smoke-tested from this commit (scripts/release/release.py): every program " \
           "starts, the CLI reports the version, 4 Ultimate boots hidden, and the update from the latest release works.\n"
    run(["git", "push", "-u", "origin", branch])
    url = gh("pr", "create", "--repo", REPO, "--base", "main", "--head", branch, "--title", f"Bump version to {version}",
             "--body", body)
    say(url)


def release_title(version: str) -> str:
    text = (out_dir(version) / "RELEASE_TITLE_AND_DISCORD.md").read_text(encoding="utf-8")
    m = re.search(r"\*\*Title:\*\* `([^`]+)`", text)
    if m is None or m.group(1).strip().endswith(":"):
        fail("write the release's title in RELEASE_TITLE_AND_DISCORD.md (**Title:** `MHForever x.y.z: ...`)")
    return m.group(1)


def cmd_publish(args) -> None:
    version = project_version()
    out = out_dir(version)
    zip_path, tar_path = archives(version)
    info = read_info(version)
    if "smoke" not in info:
        fail("smoke-test the archives first")
    run(["git", "fetch", "-q", "origin"])
    main_tree = git("rev-parse", "origin/main^{tree}")
    if main_tree != info.get("tree"):
        fail("origin/main is not what the archives were built from: merge the release pull request (and nothing else) "
             "first, or build again from main")
    if run(["gh", "release", "view", f"v{version}", "--repo", REPO], check=False, capture=True).returncode == 0:
        fail(f"v{version} is already released")
    notes = out / "RELEASE_NOTES.md"
    if "\n- \n" in notes.read_text(encoding="utf-8"):
        fail("RELEASE_NOTES.md still has empty items")
    title = release_title(version)
    target = git("rev-parse", "origin/main")
    built = [zip_path, tar_path]
    if config().get("android"):
        built.append(apk_path(version))
        if not built[-1].is_file():
            fail(f"{built[-1].name} is missing: run `release.py build --android-only` and `release.py smoke --android-only`")
    if config().get("macos"):
        built.append(macos_path(version))
        if not built[-1].is_file():
            fail(f"{built[-1].name} is missing: run `release.py build --macos-only`")
        if info.get("macos_tree") != info.get("tree"):
            fail(f"{built[-1].name} comes from another commit: run `release.py build --macos-only`")
    # Only the packages: GitHub shows each asset's SHA-256 itself, and the updater reads it from there.
    run(["gh", "release", "create", f"v{version}", "--repo", REPO, "--target", target, "--title", title, "--notes-file",
         str(notes), *map(str, built)])
    published = json.loads(gh("release", "view", f"v{version}", "--repo", REPO, "--json", "assets,url"))
    digests = {a["name"]: a.get("digest", "").removeprefix("sha256:") for a in published["assets"]}
    for a in built:
        if digests.get(a.name) != sha256(a):
            fail(f"GitHub's checksum of {a.name} differs from the local archive")
    say(f"Published {published['url']} (checksums match).")
    # The real update, as players get it: the previous release's own updater against GitHub.
    work = Path(tempfile.mkdtemp(prefix="mhf-published-", dir=out))
    try:
        prev, old_zip = previous_archive_before(version, "windows-x64.zip")
        x = unzip(old_zip, work / "update")
        env = scratch_env(work / "update")
        r = run([str(windows_cli(x)), "--update"], env=env, capture=True, check=False, timeout=1800)
        say(f"{prev} -> GitHub: {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()}")
        if f"{version} is installed" not in r.stdout:
            fail("the published release did not install through the previous updater")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    write_info(version, published=datetime.datetime.now().isoformat(timespec="seconds"), url=published["url"])
    say(f"Done. The Discord text is in {out / 'RELEASE_TITLE_AND_DISCORD.md'}.")


def previous_archive_before(version: str, suffix: str) -> tuple[str, Path]:
    """The release before `version` (now that `version` is the latest): its archive, kept by `smoke` or downloaded."""
    releases = json.loads(gh("release", "list", "--repo", REPO, "--limit", "5", "--json", "tagName"))
    tags = [r["tagName"] for r in releases if r["tagName"] != f"v{version}"]
    if not tags:
        fail("no earlier release")
    prev = tags[0].lstrip("v")
    path = next(out_dir(prev).glob(f"MHForever-{prev}-{suffix}"), None)
    if path is None:
        run(["gh", "release", "download", tags[0], "--repo", REPO, "--pattern", f"*{suffix}", "--dir", str(out_dir(prev))])
        path = next(out_dir(prev).glob(f"MHForever-{prev}-{suffix}"))
    return prev, path


def cmd_status(args) -> None:
    version = project_version()
    out = out_dir(version)
    info = read_info(version)
    say(f"version {version} on {git('branch', '--show-current')} ({git('rev-parse', '--short', 'HEAD')})")
    for name in (f"MHForever-{version}-windows-x64.zip", f"MHForever-{version}-linux-x64.tar.gz", apk_path(version).name,
                 macos_path(version).name, "RELEASE_NOTES.md", "RELEASE_TITLE_AND_DISCORD.md", "PRS.md"):
        say(f"  {'ok' if (out / name).is_file() else '--'} {name}")
    for key in ("built", "smoke", "published"):
        say(f"  {key}: {info.get(key, '-')}")
    if info.get("commit") and info["commit"] != git("rev-parse", "HEAD"):
        say("  the archives come from another commit: build again")
    say(f"  free on C: {free_gb():.1f} GB")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("version")
    p.add_argument("--base", default="origin/main", help="what the release branch starts from (default: origin/main)")
    for name in ("build", "smoke"):
        p = sub.add_parser(name)
        p.add_argument("--windows-only", action="store_true")
        p.add_argument("--linux-only", action="store_true")
        p.add_argument("--android-only", action="store_true")
        if name == "build":
            p.add_argument("--macos-only", action="store_true")
    sub.add_parser("pr")
    sub.add_parser("publish")
    sub.add_parser("status")
    args = ap.parse_args()
    {"prepare": cmd_prepare, "build": cmd_build, "smoke": cmd_smoke, "pr": cmd_pr, "publish": cmd_publish,
     "status": cmd_status}[args.command](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
