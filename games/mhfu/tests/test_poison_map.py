# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic instructions and local metadata only. No game files."""
import hashlib
from pathlib import Path
import runpy
import struct
import tempfile
import unittest

root = Path(__file__).resolve().parents[1]
mapper = runpy.run_path(str(root / "tools/poison_map.py"))
find_write = mapper["find_write"]
resolve = mapper["resolve"]


def sample(reg=19):
    def ref(op, offset):
        return (op << 26) | (reg << 21) | (2 << 16) | offset
    return [ref(37, 0x454), ref(33, 0x452), ref(41, 0x452),
            ref(33, 0x2e4), 35, ref(41, 0x2e4), 0]


class PoisonMap(unittest.TestCase):
    def test_unique(self):
        for reg in (2, 18, 25, 30):
            self.assertEqual(find_write(sample(reg)), (5, reg))
        for code in ([], sample(0), sample(29), sample()[:-1], sample() * 2):
            with self.assertRaises(ValueError):
                find_write(code)

    def test_wrong_context(self):
        for i in range(5):
            code = sample()
            code[i] = 0
            with self.assertRaises(ValueError):
                find_write(code)
        for word in (sample(18)[1], 4 << 26, 8 | (31 << 21)):
            code = sample()
            code.insert(5, word)
            if word == sample(18)[1]:
                code[1] = 0
            with self.assertRaises(ValueError):
                find_write(code)

    def test_local_map(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            code = sample()
            data = b"MWo3" + bytes(60) + struct.pack("<7I", *code)
            task = folder / "game_task.ovl"
            task.write_bytes(data)
            (folder / "overlays.toml").write_text(
                '[[overlay]]\nname = "game_task.ovl"\nload_address = 0x08900000\ntext_size = 28\n'
                f'size = {len(data)}\nsha256 = "{hashlib.sha256(data).hexdigest()}"\n', encoding="utf-8")
            path = folder / "symbols.toml"
            for disc in ("ULES01213", "ULUS10391", "ULJM05500", "ULJM05500-FUC"):
                symbols = (root / "regions" / disc / "symbols.toml").read_text(encoding="utf-8")
                path.write_text(symbols, encoding="utf-8")
                mapped = resolve(folder, folder)
                self.assertIn('mh_poison_before = "game_task.ovl 0x08900054 call"', mapped)
                self.assertIn('mh_poison_after = "game_task.ovl 0x08900058 call"', mapped)
                self.assertIn("mh_damage_poison_reg = 19", mapped)
                self.assertEqual(path.read_text(encoding="utf-8"), symbols)
                self.assertIn("mh_damage_write", mapped)
            path.write_text(symbols + '\nother = "game_task.ovl 0x08900058 call"\n', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "conflicts"):
                resolve(folder, folder)
            path.write_text(symbols, encoding="utf-8")
            task.write_bytes(data[:-1] + b"\x01")
            with self.assertRaisesRegex(ValueError, "does not match"):
                resolve(folder, folder)


if __name__ == "__main__":
    unittest.main()
