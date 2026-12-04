import os
from pathlib import Path
import subprocess
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import offline_profile


class ColdProfileTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        checkout = Path(work.name)
        self.temp = checkout / "temp"
        self.temp.mkdir()
        source = Path(__file__).resolve().parents[1] / "tools" / "offline_profile.py"
        self.tool = checkout / "games" / "mhfu" / "tools" / source.name
        self.tool.parent.mkdir(parents=True)
        shutil.copyfile(source, self.tool)
        self.profile = self.command("create")
        self.profiles = checkout / "user_data" / "offline-debug" / "profiles"
        self.stick = self.profiles / self.profile / "memstick"
        self.snapshots = self.stick.parent / "snapshots"

    def command(self, *args, success=True):
        env = dict(os.environ, TMPDIR=str(self.temp), TEMP=str(self.temp), TMP=str(self.temp))
        result = subprocess.run([sys.executable, self.tool, *args], env=env, capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, success, result.stderr)
        return result.stdout.strip()

    def test_round_trip(self):
        slot = self.stick / "SAVEDATA" / "slot"
        slot.mkdir(parents=True)
        (self.stick / "empty").mkdir()
        (slot / "data").write_bytes(b"first")
        (slot / "metadata").touch()
        snapshot = self.command("backup", self.profile)
        (slot / "data").write_bytes(b"second")
        self.command("backup", self.profile)
        self.command("restore", self.profile, snapshot, success=False)
        self.assertEqual(list(self.profiles.iterdir()), [self.stick.parent])
        recovered = self.command("restore", self.profile, snapshot, "--confirm")
        copy = self.profiles / recovered / "memstick"
        self.assertTrue((copy / "empty").is_dir())
        self.assertEqual((copy / "SAVEDATA/slot/data").read_bytes(), b"first")
        self.assertEqual((copy / "SAVEDATA/slot/metadata").read_bytes(), b"")
        self.assertEqual((slot / "data").read_bytes(), b"second")

    def test_corrupt_snapshot(self):
        snapshot = self.command("backup", self.profile)
        (self.snapshots / snapshot / "memstick" / "unexpected").touch()
        self.command("restore", self.profile, snapshot, "--confirm", success=False)
        self.command("backup", "../outside", success=False)
        self.assertEqual(list(self.profiles.iterdir()), [self.stick.parent])

    def test_import_stopped_session(self):
        session = self.temp / "mhfu-offline-123"
        slot = session / "PSP" / "SAVEDATA" / "slot"
        slot.mkdir(parents=True)
        (slot / "data").write_bytes(b"first")
        (session / "empty").mkdir()
        profile = self.command("import-session", session)
        snapshot = self.command("backup", profile)
        (slot / "data").write_bytes(b"later")
        restored = self.command("restore", profile, snapshot, "--confirm")
        recovered = self.profiles / restored / "memstick"
        self.assertEqual((recovered / "PSP/SAVEDATA/slot/data").read_bytes(), b"first")
        self.assertTrue((recovered / "empty").is_dir())
        self.assertEqual((slot / "data").read_bytes(), b"later")

    def test_invalid_import_publishes_no_profile(self):
        for path in (self.temp / "memstick", self.temp.parent / "mhfu-offline-123"):
            path.mkdir()
            self.command("import-session", path, success=False)
        session = self.temp / "mhfu-offline-456"
        session.touch()
        self.command("import-session", session, success=False)
        self.assertEqual(list(self.profiles.iterdir()), [self.stick.parent])

    def test_resume_uses_independent_copy(self):
        (self.stick / "slot").write_bytes(b"before")
        host = """
import sys, tempfile
from pathlib import Path
session = Path(tempfile.gettempdir()) / "mhfu-offline-42"
session.mkdir()
print(session.name, flush=True)
assert sys.stdin.readline() == "ready\\n"
assert (session / "slot").read_bytes() == b"before"
(session / "slot").write_bytes(b"after")
"""
        with patch.object(tempfile, "tempdir", str(self.temp)):
            offline_profile.resume(self.stick, [sys.executable, "-c", host])
        self.assertEqual((self.stick / "slot").read_bytes(), b"before")
        self.assertEqual((self.temp / "mhfu-offline-42/slot").read_bytes(), b"after")

    def test_resume_rejects_nonempty_destination(self):
        session = self.temp / "mhfu-offline-42"
        session.mkdir()
        (session / "existing").touch()
        with patch.object(tempfile, "tempdir", str(self.temp)), self.assertRaisesRegex(ValueError, "empty"):
            offline_profile.resume(self.stick, [sys.executable, "-c", "print('mhfu-offline-42')"])
        self.assertEqual(list(session.iterdir()), [session / "existing"])

    def test_failed_backup_retains_previous_generation(self):
        good = self.command("backup", self.profile)
        outside = self.profiles.parent / "unrelated"
        outside.write_bytes(b"outside")
        os.link(outside, self.stick / "linked")
        self.command("backup", self.profile, success=False)
        self.assertEqual(list(self.snapshots.iterdir()), [self.snapshots / good])
        self.assertEqual(outside.read_bytes(), b"outside")
        self.command("restore", self.profile, good, "--confirm")


if __name__ == "__main__":
    unittest.main()
