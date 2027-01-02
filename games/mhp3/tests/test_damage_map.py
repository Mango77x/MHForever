# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise both region maps using synthetic instructions, without a game image."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
import struct
import subprocess
import sys
import unittest

GAME = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(GAME / 'tools'))
from damage_map import disabled, online, parse, poison, resolve, sites
import prepare


def emit(root, name, base, words):
    with (root / 'overlays.toml').open('a', encoding='utf-8') as f:
        f.write(f'[[overlay]]\nname = "{name}"\nload_address = {base - 64}\ntext_size = {4*len(words)}\n')
    (root / name).write_bytes(b'MWo3' + bytes(60) + struct.pack(f'<{len(words)}I', *words))


def example(root, region, hunter_calls=(), poison_sites=()):
    doc = (GAME / 'regions' / region / 'symbols.toml').read_text(encoding='utf-8')
    notify = parse(doc, 'mh_damage_observe')
    apply = notify - 80
    ret = parse(doc, 'mh_damage_return_pc')
    task = [0]*(256 if poison_sites else 128)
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
    for i, j in poison_sites:
        # Synthetic age test and tick block with a variable branch displacement.
        task[i-12] = field(41,16,0,0xc4e)
        task[i-11] = field(9,0,5,2)
        task[i-10] = field(35,3,17,0x40)
        task[i] = field(37,16,6,0x256)
        task[i+1] = field(33,17,4,14)
        task[i+2] = field(9,0,3,1)
        task[i+3] = field(31,0,6,(2 << 11) | (24 << 6) | 32)
        task[i+4] = field(0,2,4,26)
        task[i+5] = field(0,0,0,(5 << 11) | 16)
        task[i+6] = field(4,5,3,j-i-7)
        task[j] = field(37,17,2,12)
        task[j+1] = field(41,16,2,0xc4e)
        task[j+2] = field(9,6,2,1)
        task[j+3] = field(31,0,2,(2 << 11) | (24 << 6) | 32)
        task[j+4] = field(41,16,2,0x256)
        task[j+5] = field(33,17,3,6)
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
    def test_poison(self):
        for region, end, j in [('ULJM05800', 0x0a000000, 148), ('NPJB40001', 0x0c000000, 207)]:
            with self.subTest(region=region), TemporaryDirectory() as tmp:
                root = Path(tmp)
                i = 120
                original = example(root, region, (800,), [(i,j)])
                basic = resolve(original, root, end)
                with self.assertRaisesRegex(ValueError, 'online hunter'):
                    poison(basic, root, end)
                hunters = online(basic, root, end)
                mapped = poison(hunters, root, end)
                pc = parse(original,'mh_damage_observe') - 128 + 4*(j+2)
                self.assertEqual(parse(mapped, 'mh_damage_poison_tick'), pc)
                self.assertIn(f'mh_p3_poison_tick = "game_task.ovl 0x{pc:08X} call"', mapped)
                self.assertEqual(parse(disabled(mapped), 'mh_damage_poison_tick'), 0)
                self.assertNotIn('mh_p3_', disabled(mapped))
                for conflict in (mapped, hunters + f'other = "game_task.ovl 0x{pc:08X} call"\n'):
                    with self.assertRaisesRegex(ValueError, 'conflicts'):
                        poison(conflict, root, end)
                path = root / 'game_task.ovl'
                data = path.read_bytes()
                for offset in [i-12,i-11,i-10,*range(i,i+8),*range(j,j+6)]:
                    damaged = bytearray(data)
                    damaged[64+4*offset] ^= 1
                    path.write_bytes(damaged)
                    with self.assertRaises(ValueError):
                        poison(hunters, root, end)
                    self.assertEqual(online(basic, root, end), hunters)
                for distance in (-200,300):
                    damaged = bytearray(data)
                    struct.pack_into('<h', damaged, 64+4*(i+6), distance)
                    path.write_bytes(damaged)
                    with self.assertRaises(ValueError):
                        poison(hunters, root, end)

    def test_missing_or_ambiguous_poison(self):
        for pairs in [(), ((110,135),(180,203))]:
            with self.subTest(pairs=pairs), TemporaryDirectory() as tmp:
                root = Path(tmp)
                doc = example(root, 'ULJM05800', (800,), pairs)
                hunters = online(resolve(doc, root, 0x0a000000), root, 0x0a000000)
                with self.assertRaisesRegex(ValueError, 'expected one poison'):
                    poison(hunters, root, 0x0a000000)
                self.assertEqual(parse(hunters, 'mh_damage_poison_tick'), 0)
                self.assertIn('mh_p3_online_exit', hunters)

    def test_prepare_retries(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            region = 'ULJM05800'
            overlays = root / 'user_data' / 'overlays' / 'mhp3' / region
            overlays.mkdir(parents=True)
            doc = example(overlays, region, (800,), [(125,152)])
            folder = root / 'games' / 'mhp3' / 'regions' / region
            folder.mkdir(parents=True)
            (folder / 'symbols.toml').write_text(doc, encoding='utf-8')
            argv = ['prepare.py','--iso','unused','--exe','unused','--tools','unused']
            end = 0x0a000000
            basic = resolve(doc, overlays, end)
            hunters = online(basic, overlays, end)
            all_sites = poison(hunters, overlays, end)
            cases = [
                ([], [all_sites]),
                (['poison_tick'], [all_sites, hunters]),
                (['online_exit'], [all_sites, basic]),
                (['poison_tick','online_value','read_0'], [all_sites, hunters, basic, disabled(doc)]),
            ]
            for failures, expected in cases:
                attempts = [subprocess.CompletedProcess([],1,stderr=f'patch mh_p3_{name}: no recompiled instruction')
                            for name in failures]
                attempts.append(subprocess.CompletedProcess([],0,stderr=''))
                out = StringIO()
                with self.subTest(failures=failures), patch.object(prepare, 'ROOT', tmp), \
                        patch.object(sys, 'argv', argv), patch.object(prepare, 'tool', return_value='unused'), \
                        patch.object(subprocess, 'run'), redirect_stdout(out), redirect_stderr(StringIO()), \
                        patch.object(prepare, 'compile_psp', side_effect=attempts) as compiler:
                    prepare.main()
                    self.assertEqual([call.args[2] for call in compiler.call_args_list], expected)
                    self.assertEqual('Verified online damage observations' in out.getvalue(),
                                     expected[-1] in (all_sites, hunters))
                    self.assertEqual('Verified poison observation' in out.getvalue(), expected[-1] == all_sites)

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
