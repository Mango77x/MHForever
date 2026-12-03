import os
from pathlib import Path
import subprocess
import shutil
import sys
import tempfile
import unittest


class ColdProfileTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        checkout = Path(work.name)
        source = Path(__file__).resolve().parents[1] / "tools" / "offline_profile.py"
        self.tool = checkout / "games" / "mhfu" / "tools" / source.name
        self.tool.parent.mkdir(parents=True)
        shutil.copyfile(source, self.tool)
        self.profile = self.command("create")
        self.profiles = checkout / "user_data" / "offline-debug" / "profiles"
        self.stick = self.profiles / self.profile / "memstick"
        self.snapshots = self.stick.parent / "snapshots"

    def command(self, *args, success=True):
        result = subprocess.run([sys.executable, self.tool, *args], capture_output=True, text=True)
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
