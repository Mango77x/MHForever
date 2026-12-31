#!/usr/bin/env python3
"""Writes a Wii U program's code as C (platforms/wiiu/recomp/ppc.h), one function for each of its own.

    rpxrecomp.py <program.rpx> <output folder> [--per-file <instructions>]

The program's symbol table gives every function's place and its relocations name every address in it, so nothing is
guessed: a jump table is a run of branches after the bctr, named by a relocation. The output is a player's game code:
it never goes into the repository.
"""
import collections
import os
import struct
import sys
import zlib


class Rpx:
    def __init__(self, path):
        b = open(path, 'rb').read()
        assert b[:4] == b'\x7fELF' and struct.unpack_from('>H', b, 16)[0] == 0xFE01, 'not an .rpx'
        self.entry = struct.unpack_from('>I', b, 24)[0]
        table, = struct.unpack_from('>I', b, 32)
        count, names = struct.unpack_from('>HH', b, 48)
        self.sections = []
        for i in range(count):
            name, kind, flags, address, offset, size, link, info, _, _ = struct.unpack_from('>10I', b, table + i * 40)
            data = b[offset:offset + size] if kind != 8 and offset else b''
            if flags & 0x08000000 and data:
                data = zlib.decompress(data[4:])
            self.sections.append(dict(name=name, kind=kind, flags=flags, address=address, data=data, size=size, link=link, info=info))
        strings = self.sections[names]['data']
        for s in self.sections:
            s['name'] = self.text(strings, s['name'])
        self.symbols = []
        for s in self.sections:
            if s['kind'] == 2:
                own = self.sections[s['link']]['data']
                for k in range(0, len(s['data']), 16):
                    n, value, size, info, _, section = struct.unpack_from('>IIIBBH', s['data'], k)
                    self.symbols.append((self.text(own, n), value, size, info & 15, section))

        # A variable of a system library gets a page of its own: the stub sections are too small to hold one.
        for k, (_, _, address, is_function) in enumerate(self.imports()):
            if not is_function:
                self.symbols = [(n, 0xC1000000 + 0x1000 * k, *rest) if value == address else (n, value, *rest) for n, value, *rest in self.symbols]

    @staticmethod
    def text(table, at):
        return table[at:table.index(b'\0', at)].decode('latin1')

    def section(self, name):
        return next(i for i, s in enumerate(self.sections) if s['name'] == name)

    def imports(self):
        """(library, name, address, is a function), in the order of the symbol table."""
        out, seen = [], set()
        for name, value, _, _, section in self.symbols:
            if name and section < len(self.sections) and self.sections[section]['kind'] == 0x80000002 and value not in seen:
                seen.add(value)
                kind = self.sections[section]['name']
                out.append((kind[9:].removesuffix('.rpl'), name, value, kind[1] == 'f'))
        return out


def relocations(rpx, index):
    for s in rpx.sections:
        if s['kind'] == 4 and s['info'] == index:
            for at, info, addend in struct.iter_unpack('>IIi', s['data']):
                symbol = rpx.symbols[info >> 8]
                yield at, info & 255, (symbol[1] + addend) & 0xFFFFFFFF, symbol[4]


def signed(v, bits):
    return v - (1 << bits) if v >> (bits - 1) else v


class Recompiler:
    def __init__(self, rpx):
        self.rpx = rpx
        self.index = rpx.section('.text')
        text = rpx.sections[self.index]
        self.base, code = text['address'], text['data']
        self.words = list(struct.unpack('>%dI' % (len(code) // 4), code))
        self.end = self.base + 4 * len(self.words)
        self.named = {}
        for at, kind, target, section in relocations(rpx, self.index):
            i = ((at & ~3) - self.base) // 4
            w = self.words[i]
            self.named[at & ~3] = (kind, target)
            if kind == 10:
                w = w & 0xFC000003 | (target - (at & ~3)) & 0x03FFFFFC
            elif kind == 4:
                w = w & 0xFFFF0000 | target & 0xFFFF
            elif kind == 6:
                w = w & 0xFFFF0000 | (target + 0x8000 >> 16) & 0xFFFF
            else:
                raise SystemExit('relocation %d at %08x' % (kind, at))
            self.words[i] = w
        self.imports = {address: k for k, (_, _, address, is_function) in enumerate(rpx.imports()) if is_function}
        self.find_functions()
        self.unknown = collections.Counter()

    def word(self, at):
        return self.words[(at - self.base) // 4]

    def branch(self, at):
        """The target of a direct branch, or None. Calls to imports are too far for the instruction: the relocation has them."""
        w = self.word(at)
        if w >> 26 == 18:
            named = self.named.get(at)
            return named[1] if named else (at + signed(w & 0x03FFFFFC, 26)) & 0xFFFFFFFF
        if w >> 26 == 16:
            return (at + signed(w & 0xFFFC, 16)) & 0xFFFFFFFF
        return None

    def find_functions(self):
        import bisect
        starts = {self.base}
        for _, value, _, kind, section in self.rpx.symbols:
            if section == self.index and (kind == 2 or kind == 0) and self.base <= value < self.end and not value & 3:
                starts.add(value)
        ordered = sorted(starts)
        owner = lambda a: ordered[bisect.bisect_right(ordered, a) - 1]
        # The jump tables: the address a bctr's own lis/addi name.
        self.tables = {}
        inside = set()
        for i, w in enumerate(self.words):
            if w != 0x4E800420:
                continue
            at = self.base + 4 * i
            for back in range(at - 4, max(self.base, at - 48), -4):
                named = self.named.get(back)
                if named and named[0] == 4 and self.base <= named[1] < self.end and owner(named[1]) == owner(at) and named[1] not in starts:
                    cases, t = [], named[1]
                    while t < self.end and self.word(t) >> 26 == 18 and not self.word(t) & 1 and owner(t) == owner(at):
                        cases.append(t)
                        t += 4
                    if t < self.end and owner(t) == owner(at):
                        cases.append(t)
                    self.tables[at] = cases
                    inside.add(named[1])
                    break
        extra = set()
        for section in range(len(self.rpx.sections)):
            for at, kind, target, _ in relocations(self.rpx, section):
                if self.base <= target < self.end and target not in starts and target not in inside and kind != 10 and not target & 3:
                    extra.add(target)
        for i in range(len(self.words)):
            at = self.base + 4 * i
            target = self.branch(at)
            if target is not None and self.base <= target < self.end and target not in starts and (self.words[i] & 1 or owner(target) != owner(at)):
                extra.add(target)
        self.extra = len(extra)
        self.starts = sorted(starts | extra)
        self.is_start = set(self.starts)

    # One instruction --------------------------------------------------------------------------------------------

    def goto(self, at, target, first, last):
        """The statement that goes to a direct target from inside [first, last)."""
        if first <= target < last:
            return ('turn(c); ' if target <= at else '') + 'goto L%08x;' % target
        if target in self.imports:
            return '{ mhf_host.imports[%d](c); return; }' % self.imports[target]
        if target in self.is_start:
            return ('turn(c); ' if target <= at else '') + 'TAIL(f_%08x(c));' % target
        return '{ mhf_host.trap(c, 0x%08xu, 0); return; }' % at

    def condition(self, bo, bi):
        parts = []
        if not bo & 4:
            parts.append('--c->ctr %s 0' % ('==' if bo & 2 else '!='))
        if not bo & 16:
            parts.append('%sc->cr[%d].%s' % ('' if bo & 8 else '!', bi >> 2, ('lt', 'gt', 'eq', 'so')[bi & 3]))
        return ' & '.join('(%s)' % p for p in parts)

    def instruction(self, at, first, last):
        w = self.word(at)
        op, d, a, b, x = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 1 & 1023
        rd, ra, rb = 'c->r[%d]' % d, 'c->r[%d]' % a, 'c->r[%d]' % b
        base = ra if a else '0'
        si, ui = signed(w & 0xFFFF, 16), w & 0xFFFF
        record = ''
        def rc(reg):
            return ' cmps(c, 0, %s, 0);' % reg if w & 1 else ''
        ea = '%s + %du' % (base, si & 0xFFFFFFFF) if a else '%du' % (si & 0xFFFFFFFF)
        eax = '%s + %s' % (base, rb)
        update = '%s + %du' % (ra, si & 0xFFFFFFFF)
        if op == 14: return '%s = %s;' % (rd, ea)
        if op == 15: return '%s = %s%du;' % (rd, ra + ' + ' if a else '', ui << 16)
        if op == 18:
            target = self.branch(at)
            if not w & 1:
                return self.goto(at, target, first, last)
            if target in self.imports:
                return 'c->lr = 0x%08xu; mhf_host.imports[%d](c);' % (at + 4, self.imports[target])
            if target not in self.is_start:
                return 'mhf_host.trap(c, 0x%08xu, 0x%08xu);' % (at, w)
            return 'c->lr = 0x%08xu; f_%08x(c);' % (at + 4, target)
        if op == 16:
            test = self.condition(d, a)
            target = self.branch(at)
            if w & 1:
                go = 'c->lr = 0x%08xu; f_%08x(c);' % (at + 4, target)
            else:
                go = self.goto(at, target, first, last)
            return 'if (%s) { %s }' % (test, go) if test else go
        if op == 19:
            if x == 16 or x == 528:
                test = self.condition(d, a)
                if x == 16:
                    go = 'c->lr = 0x%08xu; mhf_host.find(c->lr)(c);' % (at + 4) if w & 1 else 'return;'
                elif w & 1:
                    go = 'c->lr = 0x%08xu; mhf_host.find(c->ctr)(c);' % (at + 4)
                elif at in self.tables:
                    go = 'switch (c->ctr) { %s } TAIL(mhf_host.find(c->ctr)(c));' % ' '.join('case 0x%08xu: goto L%08x;' % (t, t) for t in self.tables[at] if first <= t < last)
                else:
                    go = 'TAIL(mhf_host.find(c->ctr)(c));'
                return 'if (%s) { %s }' % (test, go) if test else go
            if x == 150: return ';'
            bit = lambda n: 'c->cr[%d].%s' % (n >> 2, ('lt', 'gt', 'eq', 'so')[n & 3])
            if x == 193: return '%s = %s ^ %s;' % (bit(d), bit(a), bit(b)) if a != b else '%s = 0;' % bit(d)
            if x == 289: return '%s = !(%s ^ %s);' % (bit(d), bit(a), bit(b)) if a != b else '%s = 1;' % bit(d)
            if x == 449: return '%s = %s | %s;' % (bit(d), bit(a), bit(b))
        if op == 7: return '%s = %s * %du;' % (rd, ra, si & 0xFFFFFFFF)
        if op == 8: return '%s = adc(c, ~%s, %du, 1);' % (rd, ra, si & 0xFFFFFFFF)
        if op == 10: return 'cmpu(c, %d, %s, %du);' % (d >> 2, ra, ui)
        if op == 11: return 'cmps(c, %d, %s, %du);' % (d >> 2, ra, si & 0xFFFFFFFF)
        if op == 12: return '%s = adc(c, %s, %du, 0);' % (rd, ra, si & 0xFFFFFFFF)
        if op == 13: return '%s = adc(c, %s, %du, 0); cmps(c, 0, %s, 0);' % (rd, ra, si & 0xFFFFFFFF, rd)
        if op in (20, 21, 23):
            mb, me = w >> 6 & 31, w >> 1 & 31
            mask = (0xFFFFFFFF >> mb) & (0xFFFFFFFF << (31 - me)) & 0xFFFFFFFF if mb <= me else ((0xFFFFFFFF >> mb) | (0xFFFFFFFF << (31 - me))) & 0xFFFFFFFF
            value = 'rotl(%s, %s)' % (rd, rb if op == 23 else b) if op == 23 or b else rd
            if op == 20: return '%s = (%s & 0x%08xu) | (%s & 0x%08xu);%s' % (ra, value, mask, ra, ~mask & 0xFFFFFFFF, rc(ra))
            return '%s = %s%s;%s' % (ra, value, '' if mask == 0xFFFFFFFF else ' & 0x%08xu' % mask, rc(ra))
        if op == 24: return ';' if w == 0x60000000 else '%s = %s | %du;' % (ra, rd, ui)
        if op == 25: return '%s = %s | %du;' % (ra, rd, ui << 16)
        if op == 26: return '%s = %s ^ %du;' % (ra, rd, ui)
        if op == 27: return '%s = %s ^ %du;' % (ra, rd, ui << 16)
        if op == 28: return '%s = %s & %du; cmps(c, 0, %s, 0);' % (ra, rd, ui, ra)
        if op == 29: return '%s = %s & %du; cmps(c, 0, %s, 0);' % (ra, rd, ui << 16, ra)
        loads = {32: 'l32', 34: 'l8', 40: 'l16', 42: 'l16s'}
        if op in loads: return '%s = %s(%s);' % (rd, loads[op], ea)
        if op - 1 in loads: return '{ uint32_t e = %s; %s = %s(e); %s = e; }' % (update, rd, loads[op - 1], ra)
        stores = {36: 's32', 38: 's8', 44: 's16'}
        if op in stores: return '%s(%s, %s);' % (stores[op], ea, rd)
        if op - 1 in stores: return '{ uint32_t e = %s; %s(e, %s); %s = e; }' % (update, stores[op - 1], rd, ra)
        fd = 'c->f[%d]' % d
        if op == 48: return '%s = lfs(%s);' % (fd, ea)
        if op == 49: return '{ uint32_t e = %s; %s = lfs(e); %s = e; }' % (update, fd, ra)
        if op == 50: return '%s = lfd(%s);' % (fd, ea)
        if op == 51: return '{ uint32_t e = %s; %s = lfd(e); %s = e; }' % (update, fd, ra)
        if op == 52: return 'sfs(%s, %s);' % (ea, fd)
        if op == 53: return '{ uint32_t e = %s; sfs(e, %s); %s = e; }' % (update, fd, ra)
        if op == 54: return 'sfd(%s, %s);' % (ea, fd)
        if op == 55: return '{ uint32_t e = %s; sfd(e, %s); %s = e; }' % (update, fd, ra)
        if op == 46: return '{ uint32_t e = %s; %s }' % (ea, ' '.join('c->r[%d] = l32(e + %d);' % (r, 4 * (r - d)) for r in range(d, 32)))
        if op == 47: return '{ uint32_t e = %s; %s }' % (ea, ' '.join('s32(e + %d, c->r[%d]);' % (4 * (r - d), r) for r in range(d, 32)))
        # Paired singles: the compiler keeps only the second half of a register it saves, which nothing here ever sets.
        if op == 4 and x in (528, 560, 592, 624): return ';'
        if op == 31:
            if x == 0: return 'cmps(c, %d, %s, %s);' % (d >> 2, ra, rb)
            if x == 32: return 'cmpu(c, %d, %s, %s);' % (d >> 2, ra, rb)
            if x == 4: return 'mhf_host.trap(c, 0x%08xu, 0x%08xu);' % (at, w)
            plain = {
                266: '%s + %s' % (ra, rb), 40: '%s - %s' % (rb, ra), 235: '%s * %s' % (ra, rb), 104: '0u - %s' % ra,
                75: '(uint32_t)((int64_t)(int32_t)%s * (int32_t)%s >> 32)' % (ra, rb), 11: '(uint32_t)((uint64_t)%s * %s >> 32)' % (ra, rb),
                459: '%s ? %s / %s : 0' % (rb, ra, rb), 491: 'divs(%s, %s)' % (ra, rb), 10: 'adc(c, %s, %s, 0)' % (ra, rb),
                8: 'adc(c, ~%s, %s, 1)' % (ra, rb), 138: 'adc(c, %s, %s, c->ca)' % (ra, rb), 136: 'adc(c, ~%s, %s, c->ca)' % (ra, rb),
                202: 'adc(c, %s, 0, c->ca)' % ra, 200: 'adc(c, ~%s, 0, c->ca)' % ra, 234: 'adc(c, %s, 0xffffffffu, c->ca)' % ra,
                232: 'adc(c, ~%s, 0xffffffffu, c->ca)' % ra}
            if x in plain: return '%s = %s;%s' % (rd, plain[x], rc(rd))
            logic = {
                444: '%s | %s' % (rd, rb) if d != b else rd, 28: '%s & %s' % (rd, rb), 60: '%s & ~%s' % (rd, rb), 316: '%s ^ %s' % (rd, rb),
                124: '~(%s | %s)' % (rd, rb), 476: '~(%s & %s)' % (rd, rb), 284: '~(%s ^ %s)' % (rd, rb), 412: '%s | ~%s' % (rd, rb),
                24: '(%s & 32) ? 0 : %s << (%s & 31)' % (rb, rd, rb), 536: '(%s & 32) ? 0 : %s >> (%s & 31)' % (rb, rd, rb),
                792: 'sra(c, %s, %s)' % (rd, rb), 824: 'sra(c, %s, %d)' % (rd, b), 26: 'clz(%s)' % rd,
                922: '(uint32_t)(int32_t)(int16_t)%s' % rd, 954: '(uint32_t)(int32_t)(int8_t)%s' % rd}
            if x in logic: return '%s = %s;%s' % (ra, logic[x], rc(ra))
            loads = {23: 'l32', 87: 'l8', 279: 'l16', 343: 'l16s', 20: 'l32'}
            if x in loads: return '%s = %s(%s);' % (rd, loads[x], eax)
            loads = {55: 'l32', 119: 'l8', 311: 'l16', 375: 'l16s'}
            if x in loads: return '{ uint32_t e = %s + %s; %s = %s(e); %s = e; }' % (ra, rb, rd, loads[x], ra)
            stores = {151: 's32', 215: 's8', 407: 's16'}
            if x in stores: return '%s(%s, %s);' % (stores[x], eax, rd)
            stores = {183: 's32', 247: 's8', 439: 's16'}
            if x in stores: return '{ uint32_t e = %s + %s; %s(e, %s); %s = e; }' % (ra, rb, stores[x], rd, ra)
            # A thread gives its turn only at a call or a backward branch, and there is none between the two.
            if x == 150: return 's32(%s, %s); c->cr[0].lt = c->cr[0].gt = c->cr[0].so = 0; c->cr[0].eq = 1;' % (eax, rd)
            if x == 662: return 's32(%s, __builtin_bswap32(%s));' % (eax, rd)
            if x == 535: return '%s = lfs(%s);' % (fd, eax)
            if x == 567: return '{ uint32_t e = %s + %s; %s = lfs(e); %s = e; }' % (ra, rb, fd, ra)
            if x == 599: return '%s = lfd(%s);' % (fd, eax)
            if x == 663: return 'sfs(%s, %s);' % (eax, fd)
            if x == 695: return '{ uint32_t e = %s + %s; sfs(e, %s); %s = e; }' % (ra, rb, fd, ra)
            if x == 727: return 'sfd(%s, %s);' % (eax, fd)
            if x == 983: return 'sfi(%s, %s);' % (eax, fd)
            if x == 597: return 'lswi(c, %d, %s, %d);' % (d, base, b or 32)
            if x == 725: return 'stswi(c, %d, %s, %d);' % (d, base, b or 32)
            if x == 19: return '%s = mfcr(c);' % rd
            if x in (54, 86, 278, 246, 470, 598, 854): return ';'
            special = {8: 'lr', 9: 'ctr'}.get((w >> 16 & 31) | (w >> 6 & 0x3E0))
            if x == 339 and special: return '%s = c->%s;' % (rd, special)
            if x == 467 and special: return 'c->%s = %s;' % (special, rd)
        if op in (59, 63):
            fa, fb, fc = 'c->f[%d]' % a, 'c->f[%d]' % b, 'c->f[%d]' % (w >> 6 & 31)
            short = w >> 1 & 31
            math = {18: '%s / %s' % (fa, fb), 20: '%s - %s' % (fa, fb), 21: '%s + %s' % (fa, fb), 25: '%s * %s' % (fa, fc),
                    28: '%s * %s - %s' % (fa, fc, fb), 29: '%s * %s + %s' % (fa, fc, fb),
                    30: '-(%s * %s - %s)' % (fa, fc, fb), 31: '-(%s * %s + %s)' % (fa, fc, fb)}
            if short in math: return '%s = %s;' % (fd, '(float)(%s)' % math[short] if op == 59 else math[short])
            if op == 63:
                if short == 23: return '%s = %s >= 0.0 ? %s : %s;' % (fd, fa, fc, fb)
                if x in (0, 32): return 'cmpf(c, %d, %s, %s);' % (d >> 2, fa, fb)
                one = {12: '(float)%s' % fb, 15: 'toint(%s)' % fb, 40: '-%s' % fb, 72: fb, 264: 'fabs(%s)' % fb, 136: '-fabs(%s)' % fb}
                if x in one: return '%s = %s;' % (fd, one[x])
        self.unknown[op, x] += 1
        return 'mhf_host.trap(c, 0x%08xu, 0x%08xu);' % (at, w)

    def function(self, first, last):
        labels = set()
        for at in range(first, last, 4):
            target = self.branch(at)
            if target is not None and not self.word(at) & 1 and first <= target < last:
                labels.add(target)
            for t in self.tables.get(at, ()):
                if first <= t < last:
                    labels.add(t)
        out = ['void f_%08x(MhfPpc* restrict c) {' % first]
        for at in range(first, last, 4):
            line = self.instruction(at, first, last)
            if at in labels:
                out.append('L%08x:;' % at)
            if line != ';':
                out.append(line)
        final = self.word(last - 4)
        if final != 0x4E800020 and final != 0x4E800420 and not (final >> 26 == 18 and not final & 1):
            out.append('TAIL(f_%08x(c));' % last if last in self.is_start else 'mhf_host.trap(c, 0x%08xu, 0);' % last)
        out.append('}')
        return '\n'.join(out)

    def write(self, folder, per_file):
        os.makedirs(folder, exist_ok=True)
        header = '#pragma once\n#include "ppc.h"\n' + ''.join('void f_%08x(MhfPpc*);\n' % s for s in self.starts)
        if not os.path.exists(folder + '/functions.h') or open(folder + '/functions.h', newline='').read() != header:
            with open(folder + '/functions.h', 'w', newline='\n') as f:
                f.write(header)
        files, body, count = 0, [], 0
        def flush():
            nonlocal files, body, count
            if body:
                path, text = '%s/code%03d.c' % (folder, files), '#include "functions.h"\n' + '\n'.join(body) + '\n'
                if not os.path.exists(path) or open(path, newline='').read() != text:  # what is the same is not compiled again
                    with open(path, 'w', newline='\n') as f:
                        f.write(text)
                files, body, count = files + 1, [], 0
        for first, last in zip(self.starts, self.starts[1:] + [self.end]):
            body.append(self.function(first, last))
            count += (last - first) // 4
            if count >= per_file:
                flush()
        flush()
        with open(folder + '/entries.c', 'w', newline='\n') as f:
            f.write('#include "functions.h"\n#if defined(_WIN32)\n#define EXPORT __declspec(dllexport)\n#else\n#define EXPORT __attribute__((visibility("default")))\n#endif\n')
            f.write('MhfHost mhf_host;\nEXPORT MhfHost* mhf_code_host(void) { return &mhf_host; }\n')
            f.write('EXPORT const uint32_t mhf_code_entry = 0x%08xu, mhf_code_count = %d;\n' % (self.rpx.entry, len(self.starts)))
            f.write('EXPORT const MhfEntry mhf_code_entries[] = {\n' + ''.join('{0x%08xu, f_%08x},\n' % (s, s) for s in self.starts) + '};\n')
        return files


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    per_file = int(sys.argv[sys.argv.index('--per-file') + 1]) if '--per-file' in sys.argv else 9000
    r = Recompiler(Rpx(sys.argv[1]))
    files = r.write(sys.argv[2], per_file)
    print('%d functions (%d entered in the middle), %d jump tables, %d instructions, %d files, not translated: %s' % (
        len(r.starts), r.extra, len(r.tables), len(r.words), files, dict(r.unknown) or 'none'))


if __name__ == '__main__':
    main()
