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
    symbols = re.sub(r'^mh_damage_online_return\s*=.*$', 'mh_damage_online_return = 0', symbols, flags=re.M)
    symbols = re.sub(r'^mh_damage_poison_tick\s*=.*$', 'mh_damage_poison_tick = 0', symbols, flags=re.M)
    return re.sub(r'^mh_damage_ready\s*=.*$', 'mh_damage_ready = 0', symbols, flags=re.M)


def mem(op, base_reg, reg, offset):
    return op << 26 | base_reg << 21 | reg << 16 | (offset & 65535)


def online(symbols, root, limit):
    """Locate the hunter's scaled result and the return that precedes the remote exit."""
    task_base, task = overlay(root, 'game_task.ovl', limit)
    base, sub = overlay(root, 'game_sub.ovl', limit)
    call = (parse(symbols, 'mh_damage_return_pc') - base - 8) // 4
    if not 810 <= call < len(sub):
        raise ValueError("missing combat call")
    apply = (jal(sub[call]) - task_base) // 4
    if not 0 <= apply < len(task) - 20:
        raise ValueError("missing part damage routine")
    # Both the part counter and the earlier hunter record call the same scaling function.
    scale = jal(task[apply+10])
    if not task_base <= scale < task_base + 4*len(task):
        raise ValueError("missing damage scale")

    def moved(word, dst, src):
        return word >> 26 == 0 and word & 63 in (33, 37) and (word >> 11 & 31) == dst and \
            {word >> 21 & 31, word >> 16 & 31} == {0, src}

    # The owner's index is signed, the local player's is unsigned. Reject a
    # different owner test rather than reusing the offsets on another layout.
    def owner_test(i):
        j = (jal(sub[i]) - base) // 4
        if not 0 <= j < len(sub)-16 or sub[j] != mem(35, 4, 3, 0x64):
            return False
        return (mem(32, 4, 4, 0x39e) in sub[j:j+16] and mem(36, 3, 2, 0x26) in sub[j:j+16]
                and sub[i+2] == mem(43, 29, 0, 4))

    owners = [i for i in range(call-810,call-2) if jal(sub[i]) >= 0 and owner_test(i)]
    if len(owners) != 1:
        raise ValueError("missing or ambiguous monster owner test")

    def hunter_result(i):
        # First argument is the target, second selects the hunter path, third is the player slot.
        if (sub[i-6] != mem(36, 4, 6, 0x60) or not moved(sub[i-5], 5, 0)
                or not moved(sub[i-4], 4, 19) or sub[i+1] or delay(sub[i+2])):
            return None
        # The early return skips the part routine and restores the collision frame.
        if (sub[i+4] != mem(35, 29, 2, 4) or sub[i+5] >> 16 != mem(5, 2, 0, 0) >> 16
                or sub[i+6] != 0):
            return None
        branch = sub[i+5]
        out = i + 6 + (branch & 32767) - (branch & 32768)
        if not call-810 < out < i or sub[out] != mem(35, 29, 31, 0x54):
            return None
        j = (jal(sub[i]) - task_base) // 4
        if not 0 <= j < len(task)-16 or task[j] != mem(9, 29, 29, -32):
            return None
        entry = task[j:j+14]
        if (mem(43, 29, 31, 24) not in entry or mem(12, 5, 16, 255) not in entry
                or mem(12, 6, 19, 255) not in entry or not any(moved(w, 18, 4) for w in entry)
                or jal(task[j+14]) != scale or task[j+15] or not moved(task[j+16], 20, 2)):
            return None
        return task_base + 4*(j+16), base + 4*(i+2)

    pairs = [pair for i in range(max(owners[0]+1,call-804), call-6) if jal(sub[i]) >= 0
             and (pair := hunter_result(i)) is not None]
    if len(pairs) != 1:
        raise ValueError(f"expected one hunter result before the remote exit, found {len(pairs)}")
    result, ret = pairs[0]
    busy = {int(v, 0) for v in re.findall(r'"game_(?:sub|task)\.ovl\s+(0[xX][\da-fA-F]+)\s', symbols)}
    if result in busy or ret in busy or parse(symbols, 'mh_damage_online_return') != 0:
        raise ValueError("online observation conflicts with an existing patch")
    symbols = re.sub(r'^mh_damage_online_return\s*=.*$', f'mh_damage_online_return = 0x{ret:08X}',
                     symbols, flags=re.M)
    return (symbols + f'mh_p3_online_value = "game_task.ovl 0x{result:08X} call"\n'
                    + f'mh_p3_online_exit = "game_sub.ovl 0x{ret:08X} call"\n')


def poison(symbols, root, limit):
    """Observe the game's poison amount after its store and before the age advances."""
    if not parse(symbols, 'mh_damage_online_return'):
        raise ValueError("online hunter observations required")
    base, task = overlay(root, 'game_task.ovl', limit)

    def seh(dst, src):
        return (31 << 26) | (src << 16) | (dst << 11) | (24 << 6) | 32

    def tick(i):
        # s0 is the monster, s1 the poison record. Verify the amount reset
        # and the signed test age % interval == 1, including the delay slot.
        if (task[i-12] != mem(41,16,0,0xc4e) or task[i-11] != mem(9,0,5,2)
                or task[i-10] != mem(35,3,17,0x40) or task[i+1] != mem(33,17,4,14)
                or task[i+2] != mem(9,0,3,1) or task[i+3] != seh(2,6)
                or task[i+4] != (2 << 21 | 4 << 16 | 26) or task[i+5] != (5 << 11 | 16)
                or task[i+6] >> 16 != mem(4,5,3,0) >> 16 or task[i+7]):
            return None
        # Follow the actual branch, independent of the edition's code address.
        branch = task[i+6]
        j = i + 7 + (branch & 32767) - (branch & 32768)
        if (not i+7 < j <= len(task)-6 or task[j] != mem(37,17,2,12)
                or task[j+1] != mem(41,16,2,0xc4e) or task[j+2] != mem(9,6,2,1)
                or task[j+3] != seh(2,2) or task[j+4] != mem(41,16,2,0x256)
                or task[j+5] != mem(33,17,3,6)):
            return None
        return base + 4*(j+2)

    load_age = mem(37,16,6,0x256)
    candidates = [site for i in range(12,len(task)-7) if task[i] == load_age
                  and (site := tick(i)) is not None]
    if len(candidates) != 1:
        raise ValueError(f"expected one poison calculation, found {len(candidates)}")
    site = candidates[0]
    busy = {int(v, 0) for v in re.findall(r'"game_task\.ovl\s+(0[xX][\da-fA-F]+|\d+)\s', symbols)}
    if site in busy or parse(symbols, 'mh_damage_poison_tick') or re.search(r'^mh_p3_poison_tick\s*=', symbols, re.M):
        raise ValueError("poison observation conflicts with an existing patch")
    symbols = re.sub(r'^mh_damage_poison_tick\s*=.*$', f'mh_damage_poison_tick = 0x{site:08X}',
                     symbols, flags=re.M)
    return symbols + f'mh_p3_poison_tick = "game_task.ovl 0x{site:08X} call"\n'
