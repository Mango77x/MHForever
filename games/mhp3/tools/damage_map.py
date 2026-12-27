# SPDX-License-Identifier: GPL-3.0-or-later
"""Check both quest overlays before installing read-only damage observations."""
from pathlib import Path
import re
import struct


def parse(source, name):
    result = re.search(r"^" + re.escape(name) + r"\s*=\s*(0x[\dA-Fa-f]+|\d+)\b", source, re.M)
    if not result:
        raise ValueError("Missing numeric field " + name)
    return int(result[1], 0)


def overlay(root, name, limit):
    text = (root / 'overlays.toml').read_text(encoding='utf-8')
    rows = [r for r in text.split('[[overlay]]') if re.search(r'^name\s*=\s*"'+re.escape(name)+'"',r,re.M)]
    if len(rows) != 1:
        raise ValueError('Expected one entry for ' + name)
    start, size = parse(rows[0], 'load_address'), parse(rows[0], 'text_size')
    image = (root / name).read_bytes()
    if image[:4] != b'MWo3' or len(image) < 64+size or size % 4 or \
            not 0x08800000 <= start <= limit - size - 64 or start % 4:
        raise ValueError('Invalid PSP overlay header or size for ' + name)
    return start+64, list(struct.unpack_from('<%dI' % (size//4), image, 64))


def jal(w):
    return (w & 0x03ffffff) << 2 if w >> 26 == 3 else -1


def delay(w):
    op = w >> 26
    return (op in (1,2,3,4,5,6,7,20,21,22,23) or (op == 0 and w & 63 in (8,9)) or
            (op in (16,17,18) and (w >> 21) & 31 == 8))


def source_context(code, i):
    window = code[max(0,i-10):i+2]
    # The collision's box supplies the part index. The saved target becomes a0.
    part = any(w >> 26 == 36 and w >> 21 & 31 == 21 and w >> 16 & 31 == 5
               and (w & 65535) == 8 for w in window)
    target = any(w >> 26 == 0 and w >> 11 & 31 == 4 and w & 63 in (33,37)
                 and {w >> 21 & 31, w >> 16 & 31} == {0,19} for w in window)
    return part and target



def sites():
    text = (Path(__file__).resolve().parents[1] / "host/damage_sites.inc").read_text(encoding="utf-8")
    return [tuple(map(int, row)) for row in re.findall(r"\{(\d+),(\d+),(\d+),(\d+)\}", text)]


def matches(code, pos, kind, a, b):
    if pos < 1 or pos >= len(code) or delay(code[pos-1]) or delay(code[pos]):
        return False
    w = code[pos]
    op, rs, rt, fs, fn = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w & 63
    if kind == 0:
        return w >> 16 == 0x27bd and 65536 - (w & 65535) == b
    if kind == 7:
        prev = code[pos-1]
        return prev >> 26 in (32, 36) and prev >> 16 & 31 == a and prev & 65535 == b
    if op != 17 or fs != a:
        return False
    if kind == 3:
        return rs == 20 and fn == 32
    return rs == 16 and ((kind == 1 and fn == 2 and rt == b) or
                         (kind == 2 and fn >= 48 and rt == b) or
                         (kind == 4 and fn in (12, 13, 14, 15, 36)))


def resolve(symbols, root, limit):
    start, task = overlay(root, 'game_task.ovl', limit)
    base, sub = overlay(root, 'game_sub.ovl', limit)
    pc = parse(symbols, 'mh_damage_observe')
    i = (pc - start) // 4
    # The original notification must immediately follow the halfword counter store.
    if not (24 <= i < len(task) and jal(task[i]) == parse(symbols, 'mh_damage_notify')
            and task[i-1] >> 26 == 41 and task[i-1] & 0xffff == 0x1ec):
        raise ValueError("unexpected damage notification")
    entry = re.search(r'^mh_p3_begin\s*=\s*"game_task\.ovl (0x[0-9a-fA-F]+) call"', symbols, re.M)
    if not entry or not start <= int(entry[1], 0) < pc:
        raise ValueError("invalid damage entry")
    dst = int(entry[1], 0)
    j = (dst-start)//4
    if not any(v >> 16 == 0x27bd and v & 0x8000 for v in task[j:j+4]):
        raise ValueError("unexpected damage frame")
    expected = parse(symbols, 'mh_damage_return_pc')
    callers = [n for n, w in enumerate(sub) if jal(w) == dst and
               abs(base + n*4 + 8 - expected) < 0x3000 and source_context(sub, n)]
    if len(callers) != 1:
        raise ValueError("expected one damage caller")
    call = callers[0]
    layout = sites()
    if len(layout) != 14 or layout[0][0] != 0:
        raise ValueError("invalid damage site list")
    for slot, (kind, a, b, before) in enumerate(layout):
        if not matches(sub, call-before, kind, a, b):
            raise ValueError(f"unexpected operand at damage site {slot}")
    # Verify the direct caller independently. Use this edition's displacement.
    frame = base + 4*(call-layout[0][3])
    parents = [n for n, w in enumerate(sub) if jal(w) == frame]
    if len(parents) != 1 or parents[0] <= call:
        raise ValueError("unexpected collision caller")
    values = {'mh_damage_return_pc': base + call*4 + 8, 'mh_damage_parent_words': parents[0]-call}
    for name, value in values.items():
        symbols = re.sub('^'+name+r'\s*=.*$', f'{name} = 0x{value:08X}', symbols, flags=re.M)
    for slot, (_, _, _, before) in enumerate(layout):
        symbols += f'mh_p3_read_{slot} = "game_sub.ovl 0x{base + 4*(call-before):08X} call"\n'
    return symbols


def disabled(symbols):
    symbols = re.sub(r'^mh_p3_.*\n', '', symbols, flags=re.M)
    return re.sub(r'^mh_damage_ready\s*=.*$', 'mh_damage_ready = 0', symbols, flags=re.M)
