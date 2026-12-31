# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic instructions and local metadata only. No game files."""
import hashlib
from pathlib import Path
import runpy
import struct
import tempfile
import unittest

root = Path(__file__).resolve().parents[1]
mapper = runpy.run_path(str(root / "tools/online_damage_map.py"))
find_hit = mapper["find_hit"]
resolve = mapper["resolve"]
memory = mapper["memory"]

BASE, OWNER, TEST, FIRST, LEAVE, END, EXIT = 0x09C00000, 0x20, 0x300, 0x310, 0x340, 0x400, 0x410
RETURN = BASE + 4 * END


def kept(op, rs, rt, rd):
    # An instruction by its operation and registers, as the finder tells them apart.
    return op << 26 | rs << 21 | rt << 16 | rd << 11


def sample(base=BASE):
    code = [0] * 0x500
    code[OWNER] = memory(36, 4, 2, 0x1e9)
    code[OWNER + 4] = memory(36, 4, 2, 0x6db)
    code[TEST - 2] = 3 << 26 | (base + 4 * OWNER) >> 2
    code[TEST] = kept(12, 2, 4, 0)
    code[TEST + 2] = memory(5, 4, 3, FIRST - TEST - 3)
    code[TEST + 4] = memory(43, 19, 21, 0x2f0)
    code[LEAVE - 3] = kept(12, 30, 3, 0)
    code[LEAVE - 1] = kept(0, 17, 4, 4)
    code[LEAVE] = memory(5, 3, 0, EXIT - LEAVE - 1)
    code[LEAVE + 1] = kept(31, 0, 4, 17)
    code[END - 2] = 3 << 26 | 0x09B00000 >> 2
    code[EXIT:EXIT + 2] = [memory(35, 29, 31, 0x60), memory(35, 29, 30, 0x5c)]
    return code


class OnlineDamageMap(unittest.TestCase):
    def test_unique(self):
        self.assertEqual(find_hit(sample(), BASE, RETURN), (TEST, LEAVE))

    def test_wrong_context(self):
        for i in (OWNER, OWNER + 4, TEST - 2, TEST, TEST + 2, TEST + 4, LEAVE - 3, LEAVE - 1, LEAVE, LEAVE + 1, END - 2, EXIT, EXIT + 1):
            code = sample()
            code[i] = 0
            with self.subTest(missing=i), self.assertRaises(ValueError):
                find_hit(code, BASE, RETURN)
        code = sample()
        code[0x280 - 2:0x280 + 5] = code[TEST - 2:TEST + 5]
        with self.assertRaises(ValueError):
            find_hit(code, BASE, RETURN)
        code = sample()
        code[LEAVE + 8 - 3:LEAVE + 8 + 2] = code[LEAVE - 3:LEAVE + 2]
        with self.assertRaises(ValueError):
            find_hit(code, BASE, RETURN)
        # Nothing may be written or called between the test and the way out: stores, calls and a system call.
        for word in (memory(40, 19, 2, 0), memory(41, 19, 2, 0), memory(43, 19, 2, 0), memory(57, 19, 2, 0), 3 << 26, 9, 12):
            code = sample()
            code[FIRST + 3] = word
            with self.subTest(word=hex(word)), self.assertRaisesRegex(ValueError, "on its own"):
                find_hit(code, BASE, RETURN)
        for wrong in (0, BASE, BASE + 4 * 0x500):
            with self.assertRaises(ValueError):
                find_hit(sample(), BASE, wrong)

    def test_local_map(self):
        for disc in ("ULES01213", "ULUS10391", "ULJM05500", "ULJM05500-FUC"):
            symbols = (root / "regions" / disc / "symbols.toml").read_text(encoding="utf-8")
            hit_return = int(mapper["re"].search(r"^mh_damage_hit_return\s*=\s*(\w+)", symbols, 8)[1], 0)
            base = hit_return - 4 * END
            code = sample(base)
            data = b"MWo3" + bytes(60) + struct.pack(f"<{len(code)}I", *code)
            with self.subTest(disc=disc), tempfile.TemporaryDirectory() as tmp:
                folder = Path(tmp)
                sub = folder / "game_sub.ovl"
                sub.write_bytes(data)
                (folder / "overlays.toml").write_text(
                    f'[[overlay]]\nname = "game_sub.ovl"\nload_address = 0x{base - 64:08X}\ntext_size = {4 * len(code)}\n'
                    f'size = {len(data)}\nsha256 = "{hashlib.sha256(data).hexdigest()}"\n', encoding="utf-8")
                mapped = resolve(symbols, folder, folder)
                opened = f'"game_sub.ovl 0x{base + 4 * TEST:08X} call"'
                self.assertIn("mh_damage_online_open = " + opened, mapped)
                self.assertIn(f'mh_damage_online_take = "game_sub.ovl 0x{base + 4 * LEAVE:08X} call"', mapped)
                self.assertIn("mh_damage_write", mapped)
                with self.assertRaisesRegex(ValueError, "conflicts"):
                    resolve(symbols + f"\nother = {opened}\n", folder, folder)
                sub.write_bytes(data[:-1] + b"\x01")
                with self.assertRaisesRegex(ValueError, "does not match"):
                    resolve(symbols, folder, folder)


if __name__ == "__main__":
    unittest.main()
