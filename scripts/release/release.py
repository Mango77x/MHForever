#!/usr/bin/env python3
"""Make a MHForever release on the maintainer's Windows PC (with WSL for Linux), step by step.

  release.py prepare <version>   branch release/<version> from origin/main, the version bumped everywhere it is written,
                                 the merged pull requests since the last release listed (PRS.md) and the notes'
                                 templates, committed as "Bump version to <version>"
  release.py build               every Windows and Linux build folder, the test suite, both archives
  release.py smoke               both archives: every program starts, the CLI's version, 4 Ultimate boots hidden, and the
                                 update from the latest published release to this one (through a file:// release)
  release.py pr                  push the branch and open "Bump version to <version>"
  release.py merge               once CI passed on that pull request: merge it (a merge commit)
  release.py publish             once it is merged: tag v<version> on main, the release with its notes and both
                                 archives, GitHub's checksums compared, and the real update from the previous one
  release.py announce            post the Discord text through the webhook in release.toml (--dry-run: print it)
  release.py status              what is done

Why on this PC and not in GitHub Actions: the game programs are built from code generated from the maintainer's own
copies of the games (user_data/generated), which never goes into the repository (scripts/check_repo_content.py).

The machine's paths are in user_data/release/release.toml (scripts/release/release.example.toml). Everything a release
makes goes into user_data/release/<version>/: logs, the archives and their .sha256 files, RELEASE_NOTES.md,
RELEASE_TITLE_AND_DISCORD.md (written by hand from PRS.md), build-info.json (the commit the archives were built from).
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
import tempfile
import tomllib
import urllib.error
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
        capture: bool = False, timeout: int | None = None) -> subprocess.CompletedProcess:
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
                       capture_output=capture, timeout=timeout)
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
- **Updating from {prev}**: the launcher offers it ("Update now"), checks the download and restarts.
- If something looks wrong, please send your `game.log` on Discord, https://discord.gg/6xrxY2buDf

## Download

Windows: `MHForever-{v}-windows-x64.zip`. Unzip it anywhere you can write to and run `MHForever.exe`. The programs are not
digitally signed, so Windows SmartScreen may show "Windows protected your PC": choose "More info" and then "Run anyway".

Linux: `MHForever-{v}-linux-x64.tar.gz`. Extract it and run `./MHForever` (if your file manager removed the execute
permission, the README inside has the `chmod` line).

You need your own copy of the game; the archives contain no game data, no texture pack, no FUComplete and no Freedom DX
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
    for name, template in (("RELEASE_NOTES.md", NOTES_TEMPLATE), ("RELEASE_TITLE_AND_DISCORD.md", TITLE_TEMPLATE)):
        if not (out / name).exists():
            (out / name).write_text(template.format(v=version, prev=prev, repo=REPO), encoding="utf-8")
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


def build_folders(programs: dict, depth: int) -> list[str]:
    """The build folders the programs come from, in order: the first `depth` parts of each path."""
    seen: list[str] = []
    for path in programs.values():
        folder = "/".join(Path(path).as_posix().split("/")[:depth])
        if folder not in seen:
            seen.append(folder)
    return seen


def windows_package_args(cfg: dict, version: str, out: Path) -> list[str]:
    w = cfg["windows"]
    launcher = ROOT / w["launcher"]
    args = [sys.executable, str(ROOT / "scripts/package_release.py"), "--platform", "windows", "--version", version,
            "--launcher", str(launcher / "MHForever.exe"), "--launcher-cli", str(launcher / "MHForever-cli.exe"),
            "--fonts", str(launcher / "fonts"), "--ffmpeg-dlls", str(launcher), "--out", str(out)]
    for option, path in w["programs"].items():
        if option == "--runtime-3ds" and not w.get("code_3ds"):
            continue
        args += [option, str(ROOT / path)]
    if w.get("code_3ds"):
        args += ["--code-3ds", str(ROOT / w["code_3ds"])]
    return args


def build_windows(cfg: dict, version: str, out: Path) -> None:
    env = msvc_env(cfg)
    logs = out / "logs"
    folders = build_folders(cfg["windows"]["programs"], 2)
    for folder in folders + [cfg["windows"]["tests"]]:
        say(f"== Windows {folder}")
        run(["cmake", "-S", ".", "-B", folder], env=env, log=logs / f"win_{Path(folder).name}.cfg.log")
        run(["cmake", "--build", folder], env=env, log=logs / f"win_{Path(folder).name}.log")
        guard_disk(cfg)
    say("== Windows tests")
    r = run(["ctest", "--test-dir", cfg["windows"]["tests"]], env=env, log=logs / "win_ctest.log", check=False)
    summary = [l for l in (logs / "win_ctest.log").read_text(errors="replace").splitlines() if "tests passed" in l]
    say(summary[0] if summary else "ctest gave no summary")
    if r.returncode != 0:
        fail(f"tests failed; log: {logs / 'win_ctest.log'}")
    cli = ROOT / cfg["windows"]["launcher"] / "MHForever-cli.exe"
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
    package = []
    for option, path in l["programs"].items():
        if option == "--runtime-3ds" and not l.get("code_3ds"):
            continue
        package += [option, f"{tree}/{path}"]
    if l.get("code_3ds"):
        package += ["--code-3ds", l["code_3ds"]]
    values = {
        "V": version,
        "TREE": tree,
        "WT": wsl_path(ROOT),
        "OUT": wsl_path(out),
        "LAUNCHER": f"{tree}/{l['launcher']}",
        "CMAKE_OPTIONS": l.get("cmake_options", ""),
        "MIN_FREE_MB": str(int(float(cfg.get("smoke", {}).get("min_free_gb", 2)) * 1000)),
        **extra,
    }
    lines = ["# Written by scripts/release/release.py for this release; sourced by scripts/release/*_linux.sh."]
    lines += [f"{k}={shlex_quote(v)}" for k, v in values.items()]
    lines.append("BUILDS=(" + " ".join(shlex_quote(b) for b in build_folders(l["programs"], 1)) + ")")
    lines.append("GENERATED=(" + " ".join(shlex_quote(f"{k}:{v}") for k, v in l.get("generated", {}).items()) + ")")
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
    if not args.linux_only:
        build_windows(cfg, version, out)
    if not args.windows_only:
        say("== Linux (WSL)")
        src = out / "src.tar"
        run(["git", "archive", "--format=tar", "-o", str(src), "HEAD"])
        env_file = write_linux_env(cfg, version, out, {"SRC_TAR": wsl_path(src)})
        wsl("build_linux.sh", env_file, out / "logs" / "linux_build.log")
        say("\n".join((out / "logs" / "linux_build.log").read_text(errors="replace").splitlines()[-6:]))
        src.unlink()
    write_info(version, commit=head, tree=tree, built=datetime.datetime.now().isoformat(timespec="seconds"))
    say(f"Built {version} from {head[:10]}. Next: `release.py smoke`.")


# ---------------------------------------------------------------- smoke

def archives(version: str) -> tuple[Path, Path]:
    out = out_dir(version)
    z, t = out / f"MHForever-{version}-windows-x64.zip", out / f"MHForever-{version}-linux-x64.tar.gz"
    for a in (z, t):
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


def programs_folder(release: Path) -> Path:
    return release / "app" if (release / "app").is_dir() else release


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
    x = unzip(zip_path, work / "fresh")
    env = scratch_env(work / "fresh")
    apps = programs_folder(x)
    cli = apps / "MHForever-cli.exe" if (apps / "MHForever-cli.exe").is_file() else x / "MHForever-cli.exe"
    reported = run([str(cli), "--version"], env=env, capture=True).stdout.strip()
    if reported != f"MHForever {version}":
        fail(f"the archive's CLI says {reported!r}")
    say(f"{reported}; beside the launcher: {' '.join(sorted(os.listdir(x)))}")
    # The game programs and the 3DS runtime (lowercase: Windows matches names without case, and MHForever.exe is the
    # launcher's window, which would stay open).
    games = sorted(p for p in apps.glob("*.exe") if p.name.startswith(("mhfu", "mhf1", "mhf_")))
    for exe in games:
        r = run([str(exe)], env=env, check=False, capture=True, timeout=30)
        said = (r.stdout + r.stderr).strip().splitlines()
        # A missing DLL ends a Windows program before main with 0xC0000135 and says nothing.
        if r.returncode not in (0, 1, 2) or not said:
            fail(f"{exe.name} did not start (exit {r.returncode:#x})")
    say(f"{len(games)} programs start")
    image = cfg.get("smoke", {}).get("mh4u_image", "")
    if image and (apps / "mhf_3ds_play.exe").is_file():
        code = next((apps / "code").glob("*.dll"))
        shot = work / "menu-windows.ppm"
        env3 = dict(env, MHF_MENU_SHOT=f"300,{shot},n")
        run([str(apps / "mhf_3ds_play.exe"), image, "--code", str(code), "--data", str(work / "run3ds"), "--hidden",
             "--frames", "400"], env=env3, log=work / "run3ds.log", timeout=600)
        if not shot.is_file() or shot.stat().st_size < 100000:
            fail("4 Ultimate did not reach its menu (no menu dump)")
        say("4 Ultimate boots hidden and its in-game menu draws (menu-windows.ppm)")
        keep = out_dir(version) / "smoke-menu-windows.ppm"
        shutil.copy(shot, keep)


def update_windows(version: str, zip_path: Path, work: Path) -> None:
    prev, old_zip = previous_archive(version, "windows-x64.zip")
    say(f"== Windows update {prev} -> {version}")
    x = unzip(old_zip, work / "update")
    env = scratch_env(work / "update")
    (x / "memstick" / "PSP" / "SAVEDATA").mkdir(parents=True)
    (x / "memstick" / "PSP" / "SAVEDATA" / "test.bin").write_text("save")
    env["MHF_UPDATE_URL"] = "file:///" + release_json(work / "latest.json", version, zip_path).resolve().as_posix().lstrip("/")
    r = run([str(x / "MHForever-cli.exe"), "--update"], env=env, capture=True, check=False, timeout=1800)
    if r.returncode != 0 or f"{version} is installed" not in r.stdout:
        fail(f"the {prev} updater did not install {version}: {r.stdout.strip()} {r.stderr.strip()[-300:]}")
    apps = programs_folder(x)
    cli = apps / "MHForever-cli.exe" if (apps / "MHForever-cli.exe").is_file() else x / "MHForever-cli.exe"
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
    zip_path, tar_path = archives(version)
    out = out_dir(version)
    work = Path(tempfile.mkdtemp(prefix="mhf-smoke-", dir=out))
    try:
        if not args.linux_only:
            smoke_windows(cfg, version, zip_path, work)
            update_windows(version, zip_path, work)
        if not args.windows_only:
            say("== Linux archive and update (WSL)")
            prev, old_tar = previous_archive(version, "linux-x64.tar.gz")
            image = cfg.get("smoke", {}).get("mh4u_image", "")
            env_file = write_linux_env(cfg, version, out, {
                "ARCHIVE": wsl_path(tar_path), "PREV": prev, "PREV_ARCHIVE": wsl_path(old_tar),
                "MH4U_IMAGE": wsl_path(Path(image)) if image else "", "REAL_UPDATE": "0"})
            wsl("smoke_linux.sh", env_file, out / "logs" / "linux_smoke.log", timeout=3600)
            say("\n".join(l for l in (out / "logs" / "linux_smoke.log").read_text(errors="replace").splitlines() if l.strip()))
        write_info(version, smoke=datetime.datetime.now().isoformat(timespec="seconds"))
        say(f"Smoke tests passed. Next: `release.py pr`.")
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
    files = [zip_path, Path(f"{zip_path}.sha256"), tar_path, Path(f"{tar_path}.sha256")]
    run(["gh", "release", "create", f"v{version}", "--repo", REPO, "--target", target, "--title", title, "--notes-file",
         str(notes), *map(str, files)])
    published = json.loads(gh("release", "view", f"v{version}", "--repo", REPO, "--json", "assets,url,isLatest"))
    digests = {a["name"]: a.get("digest", "").removeprefix("sha256:") for a in published["assets"]}
    for a in (zip_path, tar_path):
        if digests.get(a.name) != sha256(a):
            fail(f"GitHub's checksum of {a.name} differs from the local archive")
    say(f"Published {published['url']} (checksums match).")
    # The real update, as players get it: the previous release's own updater against GitHub.
    work = Path(tempfile.mkdtemp(prefix="mhf-published-", dir=out))
    try:
        prev, old_zip = previous_archive_before(version, "windows-x64.zip")
        x = unzip(old_zip, work / "update")
        env = scratch_env(work / "update")
        r = run([str(x / "MHForever-cli.exe"), "--update"], env=env, capture=True, check=False, timeout=1800)
        say(f"{prev} -> GitHub: {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()}")
        if f"{version} is installed" not in r.stdout:
            fail("the published release did not install through the previous updater")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    write_info(version, published=datetime.datetime.now().isoformat(timespec="seconds"), url=published["url"])
    say("Done. Next: `release.py announce` (the Discord text in RELEASE_TITLE_AND_DISCORD.md).")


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


def cmd_merge(args) -> None:
    """Merges the version pull request (a merge commit, as every pull request here) once all its checks passed."""
    version = project_version()
    info = read_info(version)
    branch = f"release/{version}"
    pr = json.loads(gh("pr", "view", branch, "--repo", REPO, "--json",
                       "number,state,headRefOid,mergeable,statusCheckRollup,title,url"))
    if pr["state"] == "MERGED":
        say(f"{pr['url']} is already merged.")
        return
    if pr["state"] != "OPEN" or pr["title"] != f"Bump version to {version}":
        fail(f"{pr['url']} is {pr['state'].lower()} and titled {pr['title']!r}")
    if pr["headRefOid"] != info.get("commit"):
        fail("the pull request's branch is not the commit the archives were built from: build and smoke-test it again")
    checks = pr["statusCheckRollup"] or []
    waiting = [c.get("name") or c.get("context") for c in checks
               if (c.get("status") or "COMPLETED") != "COMPLETED" or c.get("state") == "PENDING"]
    failed = [c.get("name") or c.get("context") for c in checks
              if c.get("conclusion") not in (None, "SUCCESS", "SKIPPED", "NEUTRAL") or c.get("state") in ("FAILURE", "ERROR")]
    if not checks:
        fail("the pull request has no checks yet: wait for CI")
    if waiting:
        fail(f"CI is still running: {', '.join(waiting)}")
    if failed:
        fail(f"CI failed: {', '.join(failed)}")
    if pr["mergeable"] != "MERGEABLE":
        fail(f"GitHub says the pull request is {pr['mergeable'].lower()}")
    run(["gh", "pr", "merge", str(pr["number"]), "--repo", REPO, "--merge", "--match-head-commit", pr["headRefOid"]])
    write_info(version, merged=datetime.datetime.now().isoformat(timespec="seconds"))
    say(f"Merged {pr['url']}. Next: `release.py publish`.")


# Discord turns :shortcodes: into emoji only when a person types them; a webhook posts them as text.
EMOJI = {
    "tada": "\U0001F389", "arrow_down": "⬇️", "warning": "⚠️", "floppy_disk": "\U0001F4BE",
    "globe_with_meridians": "\U0001F310", "speech_balloon": "\U0001F4AC", "raised_hands": "\U0001F64C",
    "dragon": "\U0001F409", "dragon_face": "\U0001F432", "wrench": "\U0001F527", "hammer_and_wrench": "\U0001F6E0️",
    "bug": "\U0001F41B", "sparkles": "✨", "rocket": "\U0001F680", "video_game": "\U0001F3AE",
    "joystick": "\U0001F579️", "computer": "\U0001F4BB", "desktop": "\U0001F5A5️", "penguin": "\U0001F427",
    "art": "\U0001F3A8", "frame_photo": "\U0001F5BC️", "camera": "\U0001F4F7", "mouse_three_button": "\U0001F5B1️",
    "keyboard": "⌨️", "mag": "\U0001F50D", "gear": "⚙️", "zap": "⚡", "fire": "\U0001F525",
    "star": "⭐", "star2": "\U0001F31F", "heart": "❤️", "white_check_mark": "✅",
    "heavy_check_mark": "✔️", "x": "❌", "lock": "\U0001F512", "shield": "\U0001F6E1️",
    "loud_sound": "\U0001F50A", "sound": "\U0001F509", "musical_note": "\U0001F3B5", "notes": "\U0001F3B6",
    "trumpet": "\U0001F3BA", "crossed_swords": "⚔️", "dagger": "\U0001F5E1️", "bow_and_arrow": "\U0001F3F9",
    "earth_africa": "\U0001F30D", "earth_americas": "\U0001F30E", "earth_asia": "\U0001F30F", "flag_jp": "\U0001F1EF\U0001F1F5",
    "flag_us": "\U0001F1FA\U0001F1F8", "flag_eu": "\U0001F1EA\U0001F1FA", "package": "\U0001F4E6", "books": "\U0001F4DA",
    "book": "\U0001F4D6", "memo": "\U0001F4DD", "pencil": "\U0001F4DD", "clipboard": "\U0001F4CB", "pushpin": "\U0001F4CC",
    "link": "\U0001F517", "busts_in_silhouette": "\U0001F465", "handshake": "\U0001F91D", "pray": "\U0001F64F",
    "clap": "\U0001F44F", "eyes": "\U0001F440", "point_right": "\U0001F449", "construction": "\U0001F6A7",
    "test_tube": "\U0001F9EA", "new": "\U0001F195", "up": "\U0001F199", "chart_with_upwards_trend": "\U0001F4C8",
    "hourglass": "⌛", "stopwatch": "⏱️", "brain": "\U0001F9E0", "mobile_phone": "\U0001F4F1",
    "satellite": "\U0001F4E1", "signal_strength": "\U0001F4F6", "door": "\U0001F6AA", "house": "\U0001F3E0",
    "trophy": "\U0001F3C6", "medal": "\U0001F3C5", "gift": "\U0001F381", "partying_face": "\U0001F973",
    "smile": "\U0001F604", "wave": "\U0001F44B", "information_source": "ℹ️", "bulb": "\U0001F4A1",
    "scroll": "\U0001F4DC", "map": "\U0001F5FA️", "mountain": "⛰️", "snowflake": "❄️",
    "sunny": "☀️", "cloud": "☁️", "droplet": "\U0001F4A7", "meat_on_bone": "\U0001F356",
    "fish": "\U0001F41F", "cat": "\U0001F431", "paw_prints": "\U0001F43E", "egg": "\U0001F95A", "dvd": "\U0001F4C0",
    "cd": "\U0001F4BF", "file_folder": "\U0001F4C1", "open_file_folder": "\U0001F4C2", "broom": "\U0001F9F9",
    "recycle": "♻️", "arrows_counterclockwise": "\U0001F504", "repeat": "\U0001F501",
}


def discord_message(version: str, cfg: dict) -> tuple[str, dict]:
    """The announcement from RELEASE_TITLE_AND_DISCORD.md, as a webhook sends it: unicode emoji and real mentions."""
    text = (out_dir(version) / "RELEASE_TITLE_AND_DISCORD.md").read_text(encoding="utf-8")
    m = re.search(r"^# Discord announcement[ \t]*\r?\n(.*)\Z", text, re.MULTILINE | re.DOTALL)
    if m is None:
        fail("RELEASE_TITLE_AND_DISCORD.md has no '# Discord announcement' section")
    body = m.group(1).strip().replace("\r\n", "\n")
    if f"is out!" not in body or f"/releases/tag/v{version}" not in body:
        fail(f"the Discord text does not look like {version}'s announcement (its heading or download link)")
    unknown = sorted({c for c in re.findall(r":([a-z0-9_+-]+):", body) if c not in EMOJI})
    if unknown:
        fail(f"emoji release.py does not know (add them to EMOJI): {', '.join(unknown)}")
    body = re.sub(r":([a-z0-9_+-]+):", lambda e: EMOJI[e.group(1)], body)
    d = cfg.get("discord", {})
    roles, users = d.get("roles", {}), d.get("users", {})
    allowed = {"parse": [], "roles": [], "users": []}

    def mention(e: re.Match) -> str:
        name = e.group(1)
        if name in roles:
            allowed["roles"].append(str(roles[name]))
            return f"<@&{roles[name]}>"
        if name in users:
            allowed["users"].append(str(users[name]))
            return f"<@{users[name]}>"
        return e.group(0)

    body = re.sub(r"(?<![\w/])@([A-Za-z0-9_.]+)", mention, body)
    unmatched = re.findall(r"(?<![\w/<&])@([A-Za-z0-9_.]+)", body)
    if unmatched:
        fail(f"no Discord id for @{', @'.join(unmatched)} in release.toml's [discord.roles] or [discord.users]")
    if len(body) > 2000:
        fail(f"the Discord text is {len(body)} characters; Discord takes 2000")
    return body, allowed


def cmd_announce(args) -> None:
    """Posts the announcement through the Discord webhook in release.toml, once the release is published."""
    import urllib.request
    version = project_version()
    cfg = config()
    info = read_info(version)
    body, allowed = discord_message(version, cfg)
    if args.dry_run:
        say(body)
        say(f"\n(mentions allowed: {allowed}; nothing was sent)")
        return
    if "announced" in info:
        fail(f"{version} was already announced ({info['announced']})")
    if "published" not in info:
        fail("publish the release first (`release.py publish`)")
    url = cfg.get("discord", {}).get("webhook", "")
    if not url.startswith("https://discord.com/api/webhooks/"):
        fail("release.toml has no [discord] webhook (Server Settings > Integrations > Webhooks > Copy Webhook URL)")
    data = json.dumps({"content": body, "allowed_mentions": allowed}).encode("utf-8")
    request = urllib.request.Request(url + "?wait=true", data=data, method="POST",
                                     headers={"Content-Type": "application/json", "User-Agent": "MHForever-release"})
    try:
        with urllib.request.urlopen(request, timeout=30) as r:
            posted = json.loads(r.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        fail(f"Discord refused the message (HTTP {e.code}): {e.read().decode('utf-8', 'replace')[:300]}")
    write_info(version, announced=datetime.datetime.now().isoformat(timespec="seconds"), discord_message=posted.get("id"))
    say(f"Announced on Discord (message {posted.get('id')}).")


def cmd_status(args) -> None:
    version = project_version()
    out = out_dir(version)
    info = read_info(version)
    say(f"version {version} on {git('branch', '--show-current')} ({git('rev-parse', '--short', 'HEAD')})")
    for name in (f"MHForever-{version}-windows-x64.zip", f"MHForever-{version}-linux-x64.tar.gz", "RELEASE_NOTES.md",
                 "RELEASE_TITLE_AND_DISCORD.md", "PRS.md"):
        say(f"  {'ok' if (out / name).is_file() else '--'} {name}")
    for key in ("built", "smoke", "merged", "published", "announced"):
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
    sub.add_parser("pr")
    sub.add_parser("merge")
    sub.add_parser("publish")
    p = sub.add_parser("announce")
    p.add_argument("--dry-run", action="store_true", help="print the message, send nothing")
    sub.add_parser("status")
    args = ap.parse_args()
    {"prepare": cmd_prepare, "build": cmd_build, "smoke": cmd_smoke, "pr": cmd_pr, "merge": cmd_merge,
     "publish": cmd_publish, "announce": cmd_announce, "status": cmd_status}[args.command](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
