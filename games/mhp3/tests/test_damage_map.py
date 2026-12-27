# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise both region maps using synthetic instructions, without a game image."""
from pathlib import Path
from tempfile import TemporaryDirectory
import struct
import sys
import unittest

GAME = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(GAME / 'tools'))
from damage_map import disabled, parse, resolve, sites


def emit(root, name, base, words):
    with (root / 'overlays.toml').open('a', encoding='utf-8') as f:
        f.write(f'[[overlay]]\nname = "{name}"\nload_address = {base - 64}\ntext_size = {4*len(words)}\n')
    (root / name).write_bytes(b'MWo3' + bytes(60) + struct.pack(f'<{len(words)}I', *words))


def example(root, region):
    doc = (GAME / 'regions' / region / 'symbols.toml').read_text(encoding='utf-8')
    notify = parse(doc, 'mh_damage_observe')
    apply = notify - 80
    ret = parse(doc, 'mh_damage_return_pc')
    task = [0]*64
    task[12] = 0x27bdfff0
    task[31] = (41 << 26) | 0x1ec
    task[32] = (3 << 26) | (parse(doc, 'mh_damage_notify') >> 2)
    emit(root, "game_task.ovl", notify-128, task)
    call = 900
    base = ret - 8 - 4*call
    sub = [0]*1200
    sub[call] = (3 << 26) | (apply >> 2)
    sub[call+1] = (19 << 21) | (4 << 11) | 33
    for kind, a, b, distance in sites():
        n = call - distance
        if kind == 0:
            sub[n] = (0x27bd << 16) | (65536-b)
            sub[1100] = (3 << 26) | ((base+4*n) >> 2)
        elif kind == 7:
            sub[n-1] = (36 << 26) | (21 << 21) | (a << 16) | b
        else:
            tag = 20 if kind == 3 else 16
            sub[n] = (17 << 26) | (tag << 21) | (b << 16) | (a << 11) | {1:2, 2:50, 3:32, 4:13}[kind]
    emit(root, "game_sub.ovl", base, sub)
    return doc


class DamageMap(unittest.TestCase):
    def test_programs(self):
        for region, end in [('ULJM05800', 0x0a000000), ('NPJB40001', 0x0c000000)]:
            with self.subTest(region=region), TemporaryDirectory() as tmp:
                path = Path(tmp)
                doc = example(path, region)
                checked = resolve(doc, path, end)
                self.assertEqual(checked.count('mh_p3_read_'), 14)
                self.assertEqual(parse(checked, 'mh_damage_parent_words'), 200)
                self.assertEqual(parse(checked, 'mh_damage_ready'), 1)
                self.assertNotIn('mh_p3_', disabled(checked))
                self.assertEqual(parse(disabled(checked), 'mh_damage_ready'), 0)
                if region == 'NPJB40001':
                    with self.assertRaises(ValueError):
                        resolve(doc, path, 0x0a000000)
                with (path / 'game_sub.ovl').open('r+b') as f:
                    f.seek(64 + (900-131)*4)
                    f.write(bytes(4))
                with self.assertRaisesRegex(ValueError, 'operand'):
                    resolve(doc, path, end)
                with (path / 'game_task.ovl').open('r+b') as f:
                    f.seek(64+32*4)
                    f.write(bytes(4))
                with self.assertRaisesRegex(ValueError, 'notification'):
                    resolve(doc, path, end)


if __name__ == '__main__':
    unittest.main()
