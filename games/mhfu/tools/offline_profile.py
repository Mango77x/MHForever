#!/usr/bin/env python3
"""Cold snapshots of developer memory sticks in the checkout's ignored user_data."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import sys
import tempfile
import uuid


ROOT = Path(__file__).resolve().parents[3] / "user_data" / "offline-debug"


def kind(path):
    info = path.lstat()
    if getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f"refusing reparse point: {path}")
    if stat.S_ISDIR(info.st_mode):
        return "dir"
    if stat.S_ISREG(info.st_mode) and info.st_nlink == 1:
        return "file"
    raise ValueError(f"unsupported file or link: {path}")


def directory(path):
    if kind(path) != "dir":
        raise ValueError(f"expected directory: {path}")
    return path


def container(parent, name):
    path = parent / name
    path.mkdir(exist_ok=True)
    return directory(path)


def identified(parent, identifier):
    if not re.fullmatch(r"[a-f0-9]{32}", identifier):
        raise ValueError("expected a profile or snapshot ID")
    return directory(parent / identifier)


def manifest(tree):
    """Include every relative path, including empty directories and empty files."""
    entries = {}

    def visit(folder):
        for path in folder.iterdir():
            relative = path.relative_to(tree).as_posix()
            if kind(path) == "dir":
                entries[relative] = None
                visit(path)
            else:
                digest = hashlib.sha256()
                with path.open("rb") as stream:
                    for block in iter(lambda: stream.read(1024 * 1024), b""):
                        digest.update(block)
                entries[relative] = digest.hexdigest()

    visit(directory(tree))
    return entries


def verified_copy(source, destination, expected):
    # Keep links as links during the copy so validation rejects them.
    shutil.copytree(source, destination, symlinks=True)
    if manifest(destination) != expected or manifest(source) != expected:
        raise ValueError("snapshot verification failed")


def publish(parent, populate):
    # Build on the same filesystem. Only complete generations acquire a usable ID.
    identifier = uuid.uuid4().hex
    with tempfile.TemporaryDirectory(dir=parent, prefix=".staging-") as work:
        stage = Path(work) / "generation"
        stage.mkdir()
        populate(stage)
        stage.rename(parent / identifier)
    return identifier


def run(args, root=ROOT):
    if args.action == "restore" and not args.confirm:
        raise ValueError("restore requires --confirm")
    root.parent.mkdir(exist_ok=True)
    directory(root.parent)
    container(root.parent, root.name)
    profiles = container(root, "profiles")
    if args.action == "create":
        return publish(profiles, lambda stage: (stage / "memstick").mkdir())

    if args.action == "import-session":
        source = args.session
        if (source.parent != Path(tempfile.gettempdir())
                or not re.fullmatch(r"mhfu-offline--?[0-9]+", source.name)):
            raise ValueError("expected the temporary memory stick path printed by the offline developer host")
        expected = manifest(source)
        return publish(profiles, lambda stage: verified_copy(source, stage / "memstick", expected))

    profile = identified(profiles, args.profile)
    snapshots = container(profile, "snapshots")
    if args.action == "backup":
        source = directory(profile / "memstick")
        expected = manifest(source)

        def capture(stage):
            verified_copy(source, stage / "memstick", expected)
            (stage / "manifest.json").write_text(json.dumps(expected, sort_keys=True), encoding="utf-8")

        return publish(snapshots, capture)

    snapshot = identified(snapshots, args.snapshot)
    index = snapshot / "manifest.json"
    if kind(index) != "file":
        raise ValueError("missing snapshot manifest")
    expected = json.loads(index.read_text(encoding="utf-8"))
    source = directory(snapshot / "memstick")
    if manifest(source) != expected:
        raise ValueError("snapshot verification failed")
    return publish(profiles, lambda stage: verified_copy(source, stage / "memstick", expected))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("create", help="create an empty isolated memory stick")
    session = actions.add_parser("import-session", help="copy a stopped offline session into a fresh profile")
    session.add_argument("session", type=Path, help="temporary memory stick path printed by the host")
    backup = actions.add_parser("backup", help="snapshot a stopped development profile")
    backup.add_argument("profile")
    restore = actions.add_parser("restore", help="restore a snapshot into a fresh development profile")
    restore.add_argument("profile")
    restore.add_argument("snapshot")
    restore.add_argument("--confirm", action="store_true")
    args = parser.parse_args()
    try:
        identifier = run(args)
    except (OSError, ValueError, shutil.Error) as error:
        parser.exit(1, f"error: {error}\n")
    print(identifier)
    if args.action != "backup":
        print(f"Memory stick: {ROOT / 'profiles' / identifier / 'memstick'}", file=sys.stderr)


if __name__ == "__main__":
    main()
