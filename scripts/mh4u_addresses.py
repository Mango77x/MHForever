#!/usr/bin/env python3
"""Finds what games/mh4u/addresses.hpp holds in a release of Monster Hunter 4 Ultimate or 4G, from its executable alone.

The engine registers every class with its name, its parent and its size, and each class's table of virtual functions has
one that returns that registration. So a class's name leads to its functions:

  name -> the registration that loads it -> the function that returns the registration -> the table that holds it

From there:
  - the screen filters' render is function 12 of each filter's table, and the cameras' getProjMatrix function 19;
  - a single object of the engine (sMhMain, sLtRender...) stores its own address in a global while it is constructed, in
    its constructor or in its parent's: the function that loads the class's table leads to the global;
  - the quest HUD and its panels are static data. The HUD is what the function that runs the touch screen's states
    (thirteen, in a byte) reads; the panels are what the function that draws each kind of panel (eighteen) reads.

Every answer must be the only one, or this stops.

usage: scripts/mh4u_addresses.py <executable> [--classes <text>]

<executable> is the decompressed code of your own copy: mhf_3ds_info <image> --code-out <file> writes it, from a
cartridge or from the game's update. --classes lists the registered classes whose name has that text, with their size.
"""
import argparse
import pathlib
import struct
import sys

BASE = 0x100000

FILTERS = [("bloom", "uBloomFilter"), ("dof", "uDOFFilter"), ("bokeh", "uBokehFilter"),
           ("multi_blur", "uMultiBlurFilter"), ("motion_blur", "uMotionBlurFilter"),
           ("radial_blur", "uRadialBlurFilter"), ("haze", "uHazeFilter")]
CAMERAS = ["uMhCamera", "uFreeCamera", "uMotionCamera"]
SINGLETONS = [("main", "sMhMain"), ("game_control", "sGameControl"), ("camera", "sMhCamera"), ("render", "sLtRender"),
              ("pad", "sMhPad"), ("player", "sPlayer"), ("save", "sUserData")]

GET_REGISTRATION = 5  # places in a table of virtual functions
FILTER_RENDER = 12
CAMERA_PROJECTION = 19

HUD_STATE = 0x2A8     # the HUD's state, a byte; thirteen states
HUD_STATES = 13
PANEL_KINDS = 0x7A    # the kind of the panel in each slot, 16 bits each; eighteen kinds
PANEL_KIND_COUNT = 18

THIS = "this"


class Executable:
    def __init__(self, data: bytes):
        self.data = data
        self.words = struct.unpack(f"<{len(data) // 4}I", data[: len(data) // 4 * 4])
        self.end = BASE + len(self.words) * 4
        self.loads: dict[int, list[int]] = {}   # value -> the instructions that load it (from a literal, or an address)
        self.holders: dict[int, list[int]] = {}  # value -> the words that hold it
        for i, word in enumerate(self.words):
            at = BASE + 4 * i
            value = self.loaded(at)
            if value is not None:
                self.loads.setdefault(value, []).append(at)
            if BASE <= word < self.end:
                self.holders.setdefault(word, []).append(at)

    def word(self, at: int) -> int:
        return self.words[(at - BASE) // 4] if BASE <= at < self.end else 0

    def loaded(self, at: int) -> int | None:
        """The constant an instruction puts in a register: ldr rd, [pc, #n], or add/sub rd, pc, #n."""
        word = self.word(at)
        if word & 0x0F7F0000 == 0x051F0000:
            literal = at + 8 + (word & 0xFFF if word & 0x00800000 else -(word & 0xFFF))
            return self.word(literal) if BASE <= literal < self.end and literal % 4 == 0 else None
        if word & 0x0FFF0000 in (0x028F0000, 0x024F0000):
            value = immediate(word)
            return at + 8 + (value if word & 0x00800000 else -value)
        return None

    def strings(self, name: str) -> list[int]:
        out, wanted, at = [], name.encode() + b"\0", 0
        while (at := self.data.find(wanted, at)) >= 0:
            if at == 0 or not (chr(self.data[at - 1]).isalnum() or self.data[at - 1] in b"_:"):
                out.append(BASE + at)
            at += 1
        return out

    def text(self, at: int) -> str | None:
        if not BASE <= at < self.end:
            return None
        raw = self.data[at - BASE : at - BASE + 80].split(b"\0")[0]
        return raw.decode("latin1") if len(raw) > 2 and all(32 < c < 127 for c in raw) else None


def immediate(word: int) -> int:
    turn = (word >> 8 & 15) * 2
    value = word & 0xFF
    return (value >> turn | value << (32 - turn)) & 0xFFFFFFFF if turn else value


def only(what: str, found) -> int:
    found = sorted(set(found))
    if len(found) != 1:
        raise SystemExit(f"error: {what}: {len(found)} candidates ({', '.join(f'0x{a:08x}' for a in found[:8])})")
    return found[0]


def registration_at(exe: Executable, at: int) -> tuple[int, int] | None:
    """The registration whose name is loaded in r1 at `at`, and the class's size: r0 and r3 of the call that follows."""
    if exe.word(at) >> 12 & 15 != 1:
        return None
    found: dict[int, int] = {}
    for step in range(-14, 12):
        here = at + 4 * step
        word = exe.word(here)
        target = word >> 12 & 15
        if word & 0x0F000000 == 0x0B000000:  # bl: the registration
            if step > 0:
                break
            found.clear()
        elif target in (0, 3):
            value = exe.loaded(here)
            if value is None and word & 0x0FFF0000 == 0x03A00000:  # mov rd, #n
                value = immediate(word)
            if value is not None:
                found[target] = value
    return (found[0], found.get(3, 0)) if 0 in found and found[0] >= exe.end - 0x200000 else None


def registrations(exe: Executable, name: str) -> set[int]:
    return {r[0] for s in exe.strings(name) for at in exe.loads.get(s, []) if (r := registration_at(exe, at)) is not None}


def table(exe: Executable, name: str) -> int:
    """The class's table of virtual functions."""
    found = []
    for registration in registrations(exe, name):
        for at in exe.loads.get(registration, []):
            if exe.word(at) >> 12 & 15 == 0 and exe.word(at + 4) == 0xE12FFF1E:  # ldr r0, =registration; bx lr
                found += [held - 4 * GET_REGISTRATION for held in exe.holders.get(at, [])]
    return only(f"{name}'s table of virtual functions", found)


def function_start(exe: Executable, at: int) -> int:
    while exe.word(at) & 0xFFFF4000 != 0xE92D4000:  # push {..., lr}
        at -= 4
        if at < BASE:
            raise SystemExit("error: a function has no start")
    return at


def stored_in(exe: Executable, function: int, depth: int = 0) -> set[int]:
    """The globals where a constructor (or its parent's, which it calls first) stores the object it constructs."""
    out: set[int] = set()
    registers: dict[int, object] = {0: (THIS, 0)}
    for step in range(700):
        at = function + 4 * step
        word = exe.word(at)
        target, base = word >> 12 & 15, word >> 16 & 15
        constant = exe.loaded(at)
        if constant is not None:
            registers[target] = constant
        elif word & 0x0F000000 == 0x0B000000 or word & 0xFE000000 == 0xFA000000:  # bl, or blx to Thumb code
            this = registers.get(0)
            if this == (THIS, 0) and depth < 3 and step < 12 and word >> 28 != 15:
                offset = word & 0xFFFFFF
                out |= stored_in(exe, at + 8 + 4 * (offset - (offset >> 23 << 24)), depth + 1)
            for lost in (0, 1, 2, 3, 12, 14):
                registers.pop(lost, None)
            if isinstance(this, tuple):
                registers[0] = this  # the constructor of a parent, or of a member, returns what it constructs
        elif word & 0x0FF00000 == 0x05800000:  # str rt, [rn, #n]
            where = registers.get(base)
            if registers.get(target) == (THIS, 0) and isinstance(where, int):
                out.add(where + (word & 0xFFF))
        elif word & 0x0E100000 == 0x04000000 and word & 0x01200000 != 0x01000000:  # a store that moves its base register
            source = registers.get(base)
            value = word & 0xFFF if word & 0x00800000 else -(word & 0xFFF)
            registers[base] = (THIS, source[1] + value) if isinstance(source, tuple) else \
                source + value if isinstance(source, int) else None
        elif word & 0x0FFF0FF0 == 0x01A00000:  # mov rd, rm
            registers[target] = registers.get(word & 15)
        elif word & 0x0FE00000 in (0x02800000, 0x02400000):  # add or sub rd, rn, #n
            value = immediate(word) if word & 0x00800000 else -immediate(word)
            source = registers.get(base)
            registers[target] = source + value if isinstance(source, int) else \
                (THIS, source[1] + value) if isinstance(source, tuple) else None
        elif word & 0x0FF0F000 == 0x03500000 or word & 0x0E100000 == 0x04000000 or word & 0x0E000000 == 0x0C000000:
            pass  # a comparison, another store or a floating-point access: no register changes
        elif word & 0x0FFF8000 == 0x08BD8000 or word & 0x0FFFFFFF == 0x012FFF1E:  # pop {..., pc}; bx lr
            break
        elif word & 0x0C000000 == 0x04000000 or word & 0x0C000000 == 0:
            registers.pop(target, None)
    return out


def singleton(exe: Executable, name: str) -> int:
    found: set[int] = set()
    for at in exe.loads.get(table(exe, name), []):
        # The destructor loads the table too, but never stores the object.
        found |= stored_in(exe, function_start(exe, at))
    return only(f"{name}'s instance", found)


def getter_called_before(exe: Executable, at: int, span: int) -> int | None:
    """The static data whose address the nearest call before `at` returns (ldr r0, =data; bx lr)."""
    for step in range(1, span):
        here = at - 4 * step
        word = exe.word(here)
        if word & 0x0F000000 == 0x0B000000:
            offset = word & 0xFFFFFF
            callee = here + 8 + 4 * (offset - (offset >> 23 << 24))
            if exe.word(callee + 4) == 0xE12FFF1E and exe.loaded(callee) is not None:
                return exe.loaded(callee)
    return None


def compares_with(exe: Executable, at: int, count: int, span: int) -> bool:
    """cmp rn, #count and a jump through a table, soon after `at`."""
    return any(exe.word(at + 4 * k) & 0x0FF0FFFF == 0x03500000 | count and
               any(exe.word(at + 4 * j) & 0x0FFFF000 == 0x079FF000 for j in (k + 1, k + 2)) for k in range(1, span))


def quest_hud(exe: Executable) -> tuple[int, int]:
    hud, panels = [], []
    for i, word in enumerate(exe.words):
        at = BASE + 4 * i
        if word & 0x0FF00FFF == 0x05D00000 | HUD_STATE and compares_with(exe, at, HUD_STATES, 4):
            for step in range(1, 5):  # ldrb rt, [rn, #state], just after ldr rn, =hud
                if exe.word(at - 4 * step) >> 12 & 15 == word >> 16 & 15 and exe.loaded(at - 4 * step) is not None:
                    hud.append(exe.loaded(at - 4 * step))
        kinds = (PANEL_KINDS >> 4) << 8 | (PANEL_KINDS & 15)
        if word & 0x0FF00FFF == 0x01D000B0 | kinds and compares_with(exe, at, PANEL_KIND_COUNT, 24):  # ldrh
            # The function asks for the panels first, then for the HUD.
            start = function_start(exe, at)
            first = next((getter_called_before(exe, start + 4 * k + 4, 2) for k in range(12)
                          if getter_called_before(exe, start + 4 * k + 4, 2) is not None), None)
            if first is not None:
                panels.append(first)
    return only("the quest HUD", hud), only("the quest HUD's panels", panels)


def list_classes(exe: Executable, text: str) -> None:
    for value, where in sorted(exe.loads.items()):
        name = exe.text(value)
        if name is None or text.lower() not in name.lower():
            continue
        for at in where:
            registration = registration_at(exe, at)
            if registration is not None:
                print(f"{name}: registered at 0x{registration[0]:08x}, 0x{registration[1]:x} bytes")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("executable", type=pathlib.Path)
    parser.add_argument("--classes", metavar="<text>")
    args = parser.parse_args()
    exe = Executable(args.executable.read_bytes())
    if args.classes is not None:
        list_classes(exe, args.classes)
        return 0
    found = [(field, exe.word(table(exe, name) + 4 * FILTER_RENDER), name) for field, name in FILTERS]
    found += [("cameras", exe.word(table(exe, name) + 4 * CAMERA_PROJECTION), name) for name in CAMERAS]
    found += [(field, singleton(exe, name), name) for field, name in SINGLETONS]
    hud, panels = quest_hud(exe)
    found += [("hud", hud, "the quest HUD"), ("panels", panels, "its panels")]
    for field, address, what in found:
        print(f"{field:<13}0x{address:08x}  {what}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
