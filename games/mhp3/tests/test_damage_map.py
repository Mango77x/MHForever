# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise both region maps using synthetic instructions, without a game image."""
from pathlib import Path
from tempfile import TemporaryDirectory
import struct
import sys
import unittest

GAME = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(GAME / 'tools'))
from damage_map import disabled, online, parse, resolve, sites


def emit(root, name, base, words):
    with (root / 'overlays.toml').open('a', encoding='utf-8') as f:
        f.write(f'[[overlay]]\nname = "{name}"\nload_address = {base - 64}\ntext_size = {4*len(words)}\n')
    (root / name).write_bytes(b'MWo3' + bytes(60) + struct.pack(f'<{len(words)}I', *words))


def example(root, region, hunter_calls=()):
    doc = (GAME / 'regions' / region / 'symbols.toml').read_text(encoding='utf-8')
    notify = parse(doc, 'mh_damage_observe')
    apply = notify - 80
    ret = parse(doc, 'mh_damage_return_pc')
    task = [0]*128
    task[12] = 0x27bdfff0
    task[31] = (41 << 26) | 0x1ec
    task[32] = (3 << 26) | (parse(doc, 'mh_damage_notify') >> 2)
    def jump(addr):
        return (3 << 26) | (addr >> 2)

    def field(op, base, reg, offset):
        return (op << 26) | (base << 21) | (reg << 16) | (offset & 65535)

    def move(dst, src):
        return (src << 21) | (dst << 11) | 37

    if hunter_calls:
        task[22] = task[74] = jump(notify+256)
        task[60] = field(9,29,29,-32)
        task[61] = field(12,5,16,255)
        task[63] = field(12,6,19,255)
        task[66] = move(18,4)
        task[69] = field(43,29,31,24)
        task[76] = move(20,2)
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
    if hunter_calls:
        sub[10] = field(35,4,3,0x64)
        sub[16] = field(32,4,4,0x39e)
        sub[17] = field(36,3,2,0x26)
        sub[212] = jump(base+40)
        sub[214] = field(43,29,0,4)
        sub[312] = field(35,29,31,0x54)
        for i in hunter_calls:
            sub[i-6] = field(36,4,6,0x60)
            sub[i-5] = move(5,0)
            sub[i-4] = move(4,19)
            sub[i] = jump(notify-128+60*4)
            sub[i+4] = field(35,29,2,4)
            sub[i+5] = field(5,2,0,312-i-6)
    emit(root, "game_sub.ovl", base, sub)
    return doc


class DamageMap(unittest.TestCase):
    def test_online(self):
        for region, end in [('ULJM05800', 0x0a000000), ('NPJB40001', 0x0c000000)]:
            with self.subTest(region=region), TemporaryDirectory() as tmp:
                root = Path(tmp)
                # Deliberately move the hunter call relative to the normal call.
                original = example(root, region, (800,))
                basic = resolve(original, root, end)
                mapped = online(basic, root, end)
                ret = parse(basic, 'mh_damage_return_pc') - 400
                self.assertEqual(parse(mapped, 'mh_damage_online_return'), ret)
                self.assertIn(f'mh_p3_online_exit = "game_sub.ovl 0x{ret:08X} call"', mapped)
                self.assertIn('mh_p3_online_value = "game_task.ovl ', mapped)
                self.assertEqual(parse(disabled(mapped), 'mh_damage_online_return'), 0)
                self.assertNotIn('mh_p3_', disabled(mapped))
                with self.assertRaisesRegex(ValueError, 'conflicts'):
                    online(mapped, root, end)
                for module, offsets in [('sub', [16,17,214,312,794,796,804,805]),
                                        ('task', [22,60,61,63,66,69,74,76])]:
                    path = root / f'game_{module}.ovl'
                    data = path.read_bytes()
                    for offset in offsets:
                        at = 64+offset*4
                        path.write_bytes(data[:at]+bytes(4)+data[at+4:])
                        with self.assertRaises(ValueError):
                            online(basic, root, end)
                        self.assertEqual(resolve(original, root, end), basic)
                    path.write_bytes(data)

    def test_ambiguous_or_missing(self):
        for calls in [(),(800,830)]:
            with self.subTest(calls=calls), TemporaryDirectory() as tmp:
                root = Path(tmp)
                basic = resolve(example(root,'NPJB40001',calls), root, 0x0c000000)
                with self.assertRaises(ValueError):
                    online(basic, root, 0x0c000000)
                self.assertEqual(parse(basic,'mh_damage_online_return'),0)
                self.assertEqual(basic.count('mh_p3_read_'),14)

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
