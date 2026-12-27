# SPDX-License-Identifier: GPL-3.0-or-later
"""Resolve two read-only observations around the quest's poison HP write."""
import hashlib
from pathlib import Path
import re
import struct


def transfer(word):
    op = word >> 26
    return (op in (1, 2, 3, 4, 5, 6, 7, 20, 21, 22, 23) or
            (op == 0 and word & 63 in (8, 9)) or (op in (16, 17, 18) and word >> 21 & 31 == 8))


def boundary(word):
    # A return or a new stack frame ends the local search.
    return word == 0x03e00008 or (word >> 16 == 0x27bd and word & 0x8000)


def find_write(code):
    hp, timer, duration = 0x2e4, 0x452, 0x454
    matches = []
    for i, word in enumerate(code):
        if word >> 26 != 41 or word & 0xffff != hp or not 0 < i < len(code) - 1:
            continue
        actor = word >> 21 & 31
        if not (2 <= actor <= 25 or actor == 30) or transfer(code[i - 1]):
            continue
        # A normal hit writes the same HP field. Require the timer, countdown
        # and HP to be read through the same actor, with a timer store nearby.
        start, end = max(0, i - 180), min(len(code), i + 141)
        for j in range(i - 1, start - 1, -1):
            if boundary(code[j]):
                start = j + 1
                break
        for j in range(i + 1, end):
            if boundary(code[j]):
                end = j
                break
        def load(v):
            return v >> 26 in (33, 37) and v >> 21 & 31 == actor

        reads = {v & 0xffff for v in code[start:end] if load(v)}
        if not {timer, duration} <= reads:
            continue
        if not any(v >> 26 == 41 and v >> 21 & 31 == actor and v & 0xffff == timer for v in code[start:end]):
            continue
        if not any(load(v) and v & 0xffff == hp for v in code[max(start, i - 48):i]):
            continue
        if not any(v >> 26 == 0 and v & 63 in (34, 35) for v in code[max(start, i - 32):i]):
            continue
        matches.append((i, actor))
    if len(matches) != 1:
        raise ValueError(f"expected one poison write, found {len(matches)}")
    return matches[0]


def resolve(region, overlays):
    # Use the selected release's committed identification data, never a PC
    # from another edition. A new or modified quest overlay needs review.
    manifest = (region / "overlays.toml").read_text(encoding="utf-8")
    rows = [r for r in manifest.split("[[overlay]]") if re.search(r'^name\s*=\s*"game_task\.ovl"', r, re.M)]
    if len(rows) != 1:
        raise ValueError("missing or ambiguous quest overlay")
    fields = dict(re.findall(r'^(\w+)\s*=\s*"?([0-9a-fA-FxX]+)"?\s*$', rows[0], re.M))
    base = int(fields.get("load_address", "0"), 0) + 64
    size = int(fields.get("text_size", "0"), 0)
    path = Path(overlays) / "game_task.ovl"
    if (not 0x08800000 <= base <= 0x0a000000 - size or (base | size) & 3 or size < 12 or
            not size + 64 <= path.stat().st_size == int(fields.get("size", "0"), 0)):
        raise ValueError("unexpected quest overlay dimensions")
    data = path.read_bytes()
    if data[:4] != b"MWo3" or hashlib.sha256(data).hexdigest() != fields.get("sha256"):
        raise ValueError("quest overlay does not match this edition")
    index, actor = find_write(struct.unpack_from(f"<{size // 4}I", data, 64))
    pc = base + 4 * index
    original = (region / "symbols.toml").read_text(encoding="utf-8")
    busy = {int(v, 0) for v in re.findall(r'"game_task\.ovl\s+(0[xX][\da-fA-F]+|\d+)\s', original)}
    if pc in busy or pc + 4 in busy or original.count("[patches]") != 1:
        raise ValueError("poison observation conflicts with an existing patch")
    text, n = re.subn(r"^mh_damage_poison_reg\s*=\s*0\b", f"mh_damage_poison_reg = {actor}", original, flags=re.M)
    if n != 1:
        raise ValueError("missing poison register entry")
    return text.replace("[patches]", '[patches]\n'
                        f'mh_poison_before = "game_task.ovl 0x{pc:08X} call"\n'
                        f'mh_poison_after = "game_task.ovl 0x{pc + 4:08X} call"')
