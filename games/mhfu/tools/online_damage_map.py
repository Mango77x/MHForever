# SPDX-License-Identifier: GPL-3.0-or-later
"""Resolve the two places around the damage of a hit on a monster that another player's game runs."""
import hashlib
from pathlib import Path
import re
import struct

LW, LBU, SW = 35, 36, 43
V0, V1, A0, S1, S3, S5, SP, FP, RA = 2, 3, 4, 17, 19, 21, 29, 30, 31


def memory(op, base, reg, offset):
    return op << 26 | base << 21 | reg << 16 | offset


def called(word):
    return (word & 0x03ffffff) << 2 if word >> 26 == 3 else 0


def asks_owner(code, start, address):
    # The game's test of a target: a hunter, or the byte that says who runs the monster.
    i = (address - start) // 4
    if address < start or i + 8 > len(code) or code[i] != memory(LBU, 4, 2, 0x1e9):
        return False
    return memory(LBU, 4, 2, 0x6db) in code[i:i + 8]


def only_reads(word):
    # No store, call or system call. What the game does here may happen for a hit that will not count.
    op = word >> 26
    return op != 3 and not 40 <= op < 48 and op < 56 and not (op == 0 and word & 63 in (8, 9, 12))


def branch(code, i):
    return i + 1 + (code[i] & 0x7fff) - (code[i] & 0x8000)


def fields(word):
    # Operation and the three register fields.
    return word >> 26, word >> 21 & 31, word >> 16 & 31, word >> 11 & 31


def skips_if_unequal(word):
    return word >> 26 in (5, 21)


def answers(code, start, i):
    """Whether the owner test returns to i, and the branch on its answer. A dropped hit goes on there and notes the attack."""
    if not asks_owner(code, start, called(code[i - 2])) or fields(code[i])[1] != V0:
        return None
    for j in range(i + 1, i + 5):
        if skips_if_unequal(code[j]):
            return j if memory(SW, S3, S5, 0x2f0) in code[j + 1:j + 5] else None
    return None


def leaves_blocked(code, i):
    """Whether the game leaves at i for a blocked hit (fp, through v1), with the damage summed up in a0 and kept in s1."""
    before, after = [fields(word) for word in code[i - 4:i]], fields(code[i + 1])
    return (fields(code[i])[:3] == (5, V1, 0) and any(f[1:3] == (FP, V1) for f in before)
            and any(f[0] == 0 and f[3] == A0 for f in before) and after[2:] == (A0, S1))


def find_hit(code, start, hit_return):
    """Indexes of the instruction after the test and of the branch out once the damage is known. hit_return is where
    the contact call returns, further on in the same function."""
    end = (hit_return - start) // 4
    if not 0x200 <= end < len(code) - 0x40 or not called(code[end - 2]):
        raise ValueError("unexpected contact call")
    tests = [(i, j) for i in range(end - 0x200, end - 8) if (j := answers(code, start, i)) is not None]
    if len(tests) != 1:
        raise ValueError(f"expected one owner test before the damage, found {len(tests)}")
    test, skip = tests[0]
    leaves = [i for i in range(skip + 6, end - 8) if leaves_blocked(code, i)]
    if len(leaves) != 1:
        raise ValueError(f"expected one way out after the damage, found {len(leaves)}")
    first, leave = branch(code, skip), leaves[0]
    out = branch(code, leave)
    if not end < out < end + 0x40 or fields(code[out])[:3] != (LW, SP, RA) or fields(code[out + 1])[:3] != (LW, SP, FP):
        raise ValueError("unexpected end of the hit function")
    if not skip < first < leave or not all(only_reads(word) for word in code[first:leave]):
        raise ValueError("the damage is not worked out on its own")
    return test, leave


def resolve(symbols, region, overlays):
    manifest = (Path(region) / "overlays.toml").read_text(encoding="utf-8")
    rows = [r for r in manifest.split("[[overlay]]") if re.search(r'^name\s*=\s*"game_sub\.ovl"', r, re.M)]
    if len(rows) != 1:
        raise ValueError("missing or ambiguous combat overlay")
    row = dict(re.findall(r'^(\w+)\s*=\s*"?([0-9a-fA-FxX]+)"?\s*$', rows[0], re.M))
    start = int(row.get("load_address", "0"), 0) + 64
    size = int(row.get("text_size", "0"), 0)
    data = (Path(overlays) / "game_sub.ovl").read_bytes()
    if data[:4] != b"MWo3" or hashlib.sha256(data).hexdigest() != row.get("sha256") or size % 4 or len(data) < 64 + size:
        raise ValueError("combat overlay does not match this edition")
    hit_return = re.search(r"^mh_damage_hit_return\s*=\s*(0x[0-9a-fA-F]+)", symbols, re.M)
    if not hit_return or symbols.count("[patches]") != 1:
        raise ValueError("missing contact address")
    found = find_hit(struct.unpack_from(f"<{size // 4}I", data, 64), start, int(hit_return[1], 0))
    at = [start + 4 * i for i in found]
    busy = {int(v, 0) for v in re.findall(r'"game_sub\.ovl\s+(0[xX][\da-fA-F]+)\s', symbols)}
    if busy & set(at):
        raise ValueError("online damage conflicts with an existing patch")
    return symbols.replace("[patches]", "[patches]\n"
                           f'mh_damage_online_open = "game_sub.ovl 0x{at[0]:08X} call"\n'
                           f'mh_damage_online_take = "game_sub.ovl 0x{at[1]:08X} call"')
