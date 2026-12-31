"""The game's programs for the second vector unit (VU1), as C++ for ps2_vu1_compiled.cpp. They are on the disc in one place, as
the uploads the console's bus reads.

Every (pair address, pipeline state) becomes one node, so stalls and the cycle at which Q, P and the clip flags become
visible are worked out here and the C++ keeps no queues."""
import collections, hashlib, io, struct

START, SIZE = 0x17DE6000, 0x1B000  # in DATA.BIN
MASK = 0x3FFF
MAX_NODES = 30000

class Unsupported(Exception):
    pass

lanes = lambda m: [c for c in range(4) if m & (8 >> c)]           # dest mask (x = 8) -> components
imm8 = lambda m: sum(1 << c for c in lanes(m))                    # dest mask -> blend immediate

class Use:
    def __init__(s):
        s.vfr = {}; s.vfw = None; s.vir = set(); s.viw = 0; s.lat = 0; s.vilat = 0; s.pipe = ''; s.bkdelay = False
        s.op = 'NOP'; s.a = {}
    def rd(s, r, m):
        if r and m: s.vfr[r] = s.vfr.get(r, 0) | m

FMAC = ['ADD', 'SUB', 'MADD', 'MSUB']
def dec_upper(w):
    u = Use(); u.lat = 4
    op = w & 63; dest = w >> 21 & 15; ft = w >> 16 & 31; fs = w >> 11 & 31; fd = w >> 6 & 31
    sp = (w & 3) | (w >> 4 & 0x7C)
    acc = op >= 0x3C
    n = sp if acc else op
    d = 'A' if acc else fd
    if not acc and op > 0x2F: raise Unsupported('upper %08x' % w)
    kind = None
    if n <= 0x0F: kind = (FMAC[n >> 2], 'bc')
    elif 0x18 <= n <= 0x1B: kind = ('MUL', 'bc')
    elif n == 0x1C: kind = ('MUL', 'q')
    elif n == 0x1E: kind = ('MUL', 'i')
    elif 0x20 <= n <= 0x27: kind = ([('ADD', 'q'), ('MADD', 'q'), ('ADD', 'i'), ('MADD', 'i'), ('SUB', 'q'), ('MSUB', 'q'), ('SUB', 'i'), ('MSUB', 'i')][n - 0x20])
    elif n in (0x28, 0x29, 0x2A, 0x2C, 0x2D): kind = ({0x28: 'ADD', 0x29: 'MADD', 0x2A: 'MUL', 0x2C: 'SUB', 0x2D: 'MSUB'}[n], 'v')
    elif n == 0x2E: kind = ('OPMULA' if acc else 'OPMSUB', 'x')
    elif not acc and 0x10 <= n <= 0x17: kind = ('MAX' if n < 0x14 else 'MINI', 'bc')
    elif not acc and n in (0x1D, 0x1F): kind = ('MAX' if n == 0x1D else 'MINI', 'i')
    elif not acc and n in (0x2B, 0x2F): kind = ('MAX' if n == 0x2B else 'MINI', 'v')
    if kind:
        u.op, u.src = kind
        u.a = dict(d=d, fs=fs, ft=ft, dest=dest, bc=n & 3)
        u.rd(fs, 0xE if u.src == 'x' else dest)
        if u.src == 'bc': u.rd(ft, 8 >> (n & 3))
        elif u.src == 'v': u.rd(ft, dest)
        elif u.src == 'x': u.rd(ft, 0xE)
        if d != 'A' and d and dest: u.vfw = (d, dest)
        return u
    if acc and 0x10 <= sp <= 0x17 or acc and sp == 0x1D:
        u.op = 'ABS' if sp == 0x1D else ('ITOF' if sp < 0x14 else 'FTOI')
        u.a = dict(d=ft, fs=fs, dest=dest, sh=[0, 4, 12, 15][sp & 3])
        u.rd(fs, dest)
        if ft and dest: u.vfw = (ft, dest)
        return u
    if acc and sp == 0x1F:
        u.op = 'CLIP'; u.a = dict(fs=fs, ft=ft); u.rd(fs, 0xE); u.rd(ft, 1); return u
    if acc and sp in (0x2F, 0x30): return u
    raise Unsupported('upper %08x' % w)

def dec_lower(w):
    u = Use()
    if w in (0, 0x8000033C): return u
    h = w >> 25; dest = w >> 21 & 15
    ft = w >> 16 & 31; fs = w >> 11 & 31; it = ft & 15; is_ = fs & 15; id_ = w >> 6 & 15
    imm11 = ((w & 0x7FF) ^ 0x400) - 0x400
    imm15 = (w & 0x7FF) | (w >> 10 & 0x7800)
    u.a = dict(ft=ft, fs=fs, it=it, is_=is_, id=id_, dest=dest, imm=imm11, fsf=dest & 3, ftf=dest >> 2)
    def vi(*r): u.vir |= {x for x in r if x}
    if h == 0: u.op = 'LQ'; u.pipe = 'LSU'; u.lat = 4; vi(is_); u.vfw = (ft, dest) if ft and dest else None
    elif h == 1: u.op = 'SQ'; u.pipe = 'LSU'; u.lat = 1; vi(it); u.rd(fs, dest)
    elif h == 4: u.op = 'ILW'; u.lat = 4; vi(is_); u.viw = it
    elif h == 5: u.op = 'ISW'; u.lat = 1; vi(is_, it)
    elif h in (8, 9): u.op = 'IADDIU' if h == 8 else 'ISUBIU'; u.a['imm'] = imm15; u.lat = 1; u.bkdelay = True; vi(is_); u.viw = it
    elif h in (0x10, 0x12, 0x13): u.op = {0x10: 'FCEQ', 0x12: 'FCAND', 0x13: 'FCOR'}[h]; u.a['imm'] = w & 0xFFFFFF; u.lat = 1; u.viw = 1
    elif h == 0x11: u.op = 'FCSET'; u.a['imm'] = w & 0xFFFFFF
    elif h == 0x1C: u.op = 'FCGET'; u.lat = 1; u.viw = it
    elif h == 0x1A: u.op = 'FMAND'; u.lat = 1; u.viw = it; vi(is_)
    elif h in (0x20, 0x21, 0x24, 0x25, 0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F):
        u.pipe = 'BR'; u.op = {0x20: 'B', 0x21: 'BAL', 0x24: 'JR', 0x25: 'JALR', 0x28: 'IBEQ', 0x29: 'IBNE', 0x2C: 'IBLTZ', 0x2D: 'IBGTZ', 0x2E: 'IBLEZ', 0x2F: 'IBGEZ'}[h]
        if h in (0x21, 0x25): u.viw = it; u.lat = 1
        if h in (0x28, 0x29): vi(is_, it)
        elif h >= 0x24: vi(is_)
    elif h == 0x40:
        dfn = w & 63
        if dfn in (0x30, 0x31, 0x34, 0x35):
            u.op = {0x30: 'IADD', 0x31: 'ISUB', 0x34: 'IAND', 0x35: 'IOR'}[dfn]; u.lat = 1; u.bkdelay = True; vi(is_, it); u.viw = id_
        elif dfn == 0x32:
            u.op = 'IADDI'; u.a['imm'] = ((w >> 6 & 31) ^ 16) - 16; u.lat = 1; u.bkdelay = True; vi(is_); u.viw = it
        elif dfn >= 0x3C:
            sp = (w & 3) | (w >> 4 & 0x7C)
            if sp in (0x30, 0x31): u.op = 'MOVE' if sp == 0x30 else 'MR32'; u.lat = 4; u.rd(fs, dest if sp == 0x30 else 15); u.vfw = (ft, dest) if ft and dest else None
            elif sp in (0x34, 0x36): u.op = 'LQI' if sp == 0x34 else 'LQD'; u.lat = 4; u.vilat = 1; u.bkdelay = True; vi(is_); u.viw = is_; u.vfw = (ft, dest) if ft and dest else None
            elif sp in (0x35, 0x37): u.op = 'SQI' if sp == 0x35 else 'SQD'; u.lat = 1; u.bkdelay = True; vi(it); u.viw = it; u.rd(fs, dest)
            elif sp == 0x38: u.op = 'DIV'; u.pipe = 'FDIV'; u.lat = 7; u.rd(fs, 8 >> u.a['fsf']); u.rd(ft, 8 >> u.a['ftf'])
            elif sp == 0x39: u.op = 'SQRT'; u.pipe = 'FDIV'; u.lat = 7; u.rd(ft, 8 >> u.a['ftf'])
            elif sp == 0x3A: u.op = 'RSQRT'; u.pipe = 'FDIV'; u.lat = 13; u.rd(fs, 8 >> u.a['fsf']); u.rd(ft, 8 >> u.a['ftf'])
            elif sp == 0x3B: u.op = 'WAITQ'; u.pipe = 'FDIV'
            elif sp == 0x3C: u.op = 'MTIR'; u.lat = 1; u.bkdelay = True; u.rd(fs, 8 >> u.a['fsf']); u.viw = it
            elif sp == 0x3D: u.op = 'MFIR'; u.lat = 4; vi(is_); u.vfw = (ft, dest) if ft and dest else None
            elif sp == 0x3E: u.op = 'ILWR'; u.lat = 4; vi(is_); u.viw = it
            elif sp == 0x3F: u.op = 'ISWR'; u.lat = 1; vi(is_, it)
            elif sp == 0x64: u.op = 'MFP'; u.lat = 4; u.vfw = (ft, dest) if ft and dest else None
            elif sp in (0x68, 0x69): u.op = 'XTOP' if sp == 0x68 else 'XITOP'; u.lat = 1; u.viw = it
            elif sp == 0x6C: u.op = 'XGKICK'; vi(is_)
            elif sp in (0x70, 0x71, 0x72, 0x73): u.op = 'EFUV'; u.a['f'] = ['esadd', 'ersadd', 'eleng', 'erleng'][sp & 3]; u.pipe = 'EFU'; u.lat = [11, 18, 18, 24][sp & 3]; u.rd(fs, 0xE)
            elif sp in (0x78, 0x79, 0x7A): u.op = 'EFUS'; u.a['f'] = ['esqrt', 'ersqrt', 'ercpr'][sp & 3]; u.pipe = 'EFU'; u.lat = [12, 18, 12][sp & 3]; u.rd(fs, 8 >> u.a['fsf'])
            elif sp == 0x7B: u.op = 'WAITP'; u.pipe = 'EFU'
            else: raise Unsupported('lower %08x' % w)
        else: raise Unsupported('lower %08x' % w)
    else: raise Unsupported('lower %08x' % w)
    return u

# Pipeline state between two pairs, everything as "cycles left": vf {(reg, lane)}, vi, q, clip and p queues (with the
# C++ variable each value waits in), EFU busy, links (VI registers known to hold a return address) and bk (the VI
# register whose old value the next branch reads).
State = collections.namedtuple('State', 'vf vi q clip mac p efu links bk')
CLEAN = State((), (), 0, (), (), (), 0, (), 0)
MAC_WRITERS = ('ADD', 'SUB', 'MUL', 'MADD', 'MSUB', 'OPMULA', 'OPMSUB')

class Program:
    def __init__(self, img, entry):
        self.img, self.entry = img, entry
        self.pairs = {}; self.nodes = {}; self.used = set(); self.linkpcs = set(); self.dyn = []
        # MAC flags are followed only in programs that read them.
        self.macs = any(struct.unpack_from('<I', img, k)[0] >> 25 == 0x1A and not img[k + 7] & 0x80 for k in range(0, 0x4000, 8))
        self.explore()

    def pair(self, pc):
        if pc not in self.pairs:
            lo, up = struct.unpack_from('<II', self.img, pc)
            ib = up >> 31
            u = dec_upper(up); l = Use() if ib else dec_lower(lo)
            self.pairs[pc] = (u, l, F32(lo) if ib else None, bool(up >> 30 & 1))
        self.used.add(pc)
        return self.pairs[pc]

    # Runs the timing of one pair. Returns the statements that make queued values visible before and after it, the
    # variables its own queued results go to, and the state after it.
    def time(self, pc, st):
        u, l, ib, _ = self.pair(pc)
        vf, vi, q, clip, p, efu = dict(st.vf), dict(st.vi), st.q, list(st.clip), list(st.p), st.efu
        mac = list(st.mac)
        links = dict(st.links)
        wait = 0
        for use in (u, l):
            for r, m in use.vfr.items():
                for c in lanes(m): wait = max(wait, vf.get((r, c), 0))
            for r in use.vir: wait = max(wait, vi.get(r, 0))
        if l.pipe == 'FDIV': wait = max(wait, q)
        if l.pipe == 'EFU': wait = max(wait, efu)
        if l.op == 'WAITP': wait = max([wait] + [r for r, _ in p])
        def advance(n):
            nonlocal vf, vi, q, clip, p, efu, mac
            out = []
            vf = {k: r - n for k, r in vf.items() if r > n}
            vi = {k: r - n for k, r in vi.items() if r > n}
            if q and q <= n: out.append('q = qn;')
            q = max(0, q - n); efu = max(0, efu - n)
            for r, s in clip:
                if r <= n: out.append('clip = cn%d;' % s)
            clip = [(r - n, s) for r, s in clip if r > n]
            for r, s in mac:
                if r <= n: out.append('mac = mn%d;' % s)
            mac = [(r - n, s) for r, s in mac if r > n]
            for r, s in p:
                if r <= n: out.append('p = pn%d;' % s)
            p = [(r - n, s) for r, s in p if r > n]
            return out
        pre = advance(wait)
        slots = {}
        def slot(queue, n):
            free = [s for s in range(n) if s not in [x for _, x in queue]]
            if not free: raise Unsupported('queue full at %04x' % pc)
            return free[0]
        if u.op == 'CLIP' and l.op != 'FCSET':
            slots['clip'] = slot(clip, 5); clip.append((4, slots['clip']))
        if l.op == 'FCSET':
            slots['clip'] = slot(clip, 5); clip.append((4, slots['clip']))
        if self.macs and u.op in MAC_WRITERS and u.a['dest']:
            slots['mac'] = slot(mac, 5); mac.append((4, slots['mac']))
        if l.op in ('DIV', 'SQRT', 'RSQRT'): q = l.lat
        if l.op in ('EFUV', 'EFUS'):
            slots['p'] = slot(p, 3); p.append((l.lat, slots['p'])); efu = l.lat - 1
        if l.vfw and not (u.vfw and u.vfw[0] == l.vfw[0]):
            for c in lanes(l.vfw[1]): vf[l.vfw[0], c] = l.lat
        if u.vfw:
            for c in lanes(u.vfw[1]): vf[u.vfw[0], c] = 4
        bk = 0
        if l.viw:
            vi[l.viw] = l.vilat or l.lat
            links.pop(l.viw, None)
            if l.op in ('BAL', 'JALR'): links[l.viw] = (pc + 16) & MASK; self.linkpcs.add((pc + 16) & MASK)
            if l.bkdelay: bk = l.viw
        post = advance(1)
        out = State(tuple(sorted(vf.items())), tuple(sorted(vi.items())), q, tuple(clip), tuple(mac), tuple(p), efu, tuple(sorted(links.items())), bk)
        return pre, post, slots, out

    def enter(self, pc, st):                      # state as the pair at pc sees it
        l = self.pair(pc)[1]
        keep = st.bk if l.pipe == 'BR' and st.bk in l.vir else 0
        return (pc, st._replace(bk=keep))

    def explore(self):
        self.start = self.enter(self.entry, CLEAN)
        todo = [self.start]
        while todo or self.dyn_pending():
            if not todo:
                todo = self.expand_dynamic(); continue
            key = todo.pop()
            if key in self.nodes: continue
            if len(self.nodes) > MAX_NODES: raise Unsupported('too many states')
            node = self.nodes[key] = self.make(key)
            todo += [k for k in node['succ'] if k not in self.nodes]

    def dyn_pending(self):
        return any(len(n['jr']) != len(self.linkpcs) for n in self.dyn)
    def expand_dynamic(self):
        out = []
        for n in self.dyn:
            for t in sorted(self.linkpcs):
                if t not in n['jr']:
                    n['jr'][t] = self.enter(t, n['jrst']); n['succ'].append(n['jr'][t]); out.append(n['jr'][t])
        return out

    def make(self, key):
        pc, st = key
        u, l, ib, e = self.pair(pc)
        pre, post, slots, s1 = self.time(pc, st)
        steps = [(pc, pre, post, slots, st.bk)]
        node = dict(steps=steps, succ=[], kind='next', jr={})
        nx = (pc + 8) & MASK
        if l.pipe == 'BR':
            u2, l2, _, e2 = self.pair(nx)
            if l2.pipe == 'BR' or e2: raise Unsupported('branch or E in delay slot %04x' % nx)
            target = (pc + 8 + l.a['imm'] * 8) & MASK
            fall = (pc + 16) & MASK
            jump = None
            if l.op in ('JR', 'JALR'):
                known = dict(st.links).get(l.a['is_'])
                if known is not None and not st.bk: target = known; s1 = s1._replace(links=tuple(x for x in s1.links if x[0] != l.a['is_']))
                else: jump = 'dyn'
            pre2, post2, slots2, s2 = self.time(nx, s1)
            steps.append((nx, pre2, post2, slots2, 0))
            if e:
                if jump or l.op.startswith('IB'): raise Unsupported('conditional branch with E %04x' % pc)
                node.update(kind='end', pc=target, state=s2); return node
            if jump:
                node.update(kind='dyn', jrst=s2); self.dyn.append(node); return node
            if l.op.startswith('IB'):
                node.update(kind='if', succ=[self.enter(target, s2), self.enter(fall, s2)], back=target <= pc)
            else:
                node.update(kind='goto', succ=[self.enter(target, s2)], back=target <= pc)
            return node
        if e:
            if self.pair(nx)[1].pipe == 'BR': raise Unsupported('branch after E %04x' % nx)
            pre2, post2, slots2, s2 = self.time(nx, s1)
            steps.append((nx, pre2, post2, slots2, 0))
            node.update(kind='end', pc=(pc + 16) & MASK, state=s2)
            return node
        node['succ'] = [self.enter(nx, s1)]
        return node

    # Registers known to hold no infinity/NaN on entry to each node, so operands need no clamp.
    def cleanliness(self):
        full = {(r, c) for r in range(1, 32) for c in range(4)} | {('A', c) for c in range(4)}
        inn = {k: None for k in self.nodes}
        inn[self.start] = frozenset()
        todo = [self.start]
        while todo:
            k = todo.pop(); node = self.nodes[k]
            s = set(inn[k])
            for step in node['steps']: s = self.clean_step(step[0], s)
            s = frozenset(s)
            for n in node['succ']:
                new = s if inn[n] is None else inn[n] & s
                if new != inn[n]: inn[n] = new; todo.append(n)
        self.cleanin = inn

    def clean_step(self, pc, s):
        u, l, _, _ = self.pair(pc)
        ok = lambda r, c: r == 0 or (r, c) in s
        out = set(s)
        w = lambda r, c, good: (out.add if good else out.discard)((r, c))
        if l.vfw and not (u.vfw and u.vfw[0] == l.vfw[0]):
            r, m = l.vfw
            for c in lanes(m):
                w(r, c, l.op == 'MFP' or (l.op == 'MOVE' and ok(l.a['fs'], c)) or (l.op == 'MR32' and ok(l.a['fs'], (c + 1) & 3)))
        if u.a.get('d') and u.op not in ('NOP', 'CLIP'):
            for c in lanes(u.a['dest']): w(u.a['d'], c, u.op != 'FTOI')
        return out

F32 = lambda bits: '0x%08Xu' % bits

class Emitter:
    def __init__(self, prog, name):
        self.p, self.name = prog, name
        prog.cleanliness()

    def vf(self, r): self.vused.add(r) if r else None; return 'v%d' % r if r else 'K0'
    def vi(self, r): self.iused.add(r) if r else None; return 'i%d' % r if r else '0'

    def operand(self, r, m, clean):
        name = 'acc' if r == 'A' else self.vf(r)
        if r == 0 or all((r, c) in clean for c in lanes(m)): return name
        return 'N(%s)' % name

    def upper(self, u, clean, flags=False):
        a = u.a; o = u.op
        if o == 'NOP' or o == 'CLIP': return None
        if (a['d'] == 0 and not flags) or not a['dest']: return None      # only its flags would remain
        dest = a['dest']
        A = self.operand(a['fs'], 0xE if o.startswith('OPM') else dest, clean)
        if o in ('ITOF', 'FTOI', 'ABS'):
            if o == 'ITOF': return '_mm_cvtepi32_ps(_mm_castps_si128(%s))' % self.vf(a['fs']) if not a['sh'] else 'itof(%s, 1.0f / %d.0f)' % (self.vf(a['fs']), 1 << a['sh'])
            if o == 'FTOI': return 'ftoi(%s, %d.0f)' % (A, 1 << a['sh'])
            return 'fabs4(%s)' % A
        src = u.src
        if src == 'bc': B = 'BC(%s, %d)' % (self.operand(a['ft'], 8 >> a['bc'], clean), a['bc'])
        elif src == 'q': B = '_mm_set1_ps(q)'
        elif src == 'i': B = '_mm_set1_ps(imm)'
        else: B = self.operand(a['ft'], 0xE if src == 'x' else dest, clean)
        acc = lambda: self.operand('A', dest, clean)
        if o in ('ADD', 'SUB', 'MUL'): return '_mm_%s_ps(%s, %s)' % (o.lower(), A, B)
        if o == 'MADD': return '_mm_add_ps(%s, _mm_mul_ps(%s, %s))' % (acc(), A, B)
        if o == 'MSUB': return '_mm_sub_ps(%s, _mm_mul_ps(%s, %s))' % (acc(), A, B)
        if o == 'MAX': return '_mm_max_ps(%s, %s)' % (A, B)
        if o == 'MINI': return '_mm_min_ps(%s, %s)' % (A, B)
        A, B = 'YZX(%s)' % A.replace('N(', 'N(', 1), 'ZXY(%s)' % B
        if o == 'OPMULA': return '_mm_mul_ps(%s, %s)' % (A, B)
        return '_mm_sub_ps(%s, _mm_mul_ps(%s, %s))' % (acc(), A, B)

    def setvf(self, r, m, expr):
        n = 'acc' if r == 'A' else self.vf(r)
        if r != 'A': self.vwritten.add(r)
        return '%s = %s;' % (n, expr) if m == 15 else '%s = _mm_blend_ps(%s, %s, %d);' % (n, n, expr, imm8(m))

    def step(self, step, clean, taken):
        pc, pre, post, slots, bk = step
        u, l, ib, _ = self.p.pair(pc)
        out = list(pre); a = l.a; VI, VF = self.vi, self.vf
        ur = self.upper(u, clean)
        # The lower half reads registers as they were before the upper half's write.
        late = ur is not None
        if 'mac' in slots: out.append('mn%d = macFlags(%s, %d);' % (slots['mac'], self.upper(u, clean, True), imm8(u.a['dest'])))
        reads_ur = late and ((u.a['d'] != 'A' and u.a['d'] in l.vfr) or l.op == 'XGKICK')
        shadow = bool(u.vfw and l.vfw and u.vfw[0] == l.vfw[0])
        up = []
        if late:
            if reads_ur or (l.vfw and not shadow and (l.vfw[0] in u.vfr)):
                out.append('{ const V ur = %s;' % ur); up = [self.setvf(u.a['d'], u.a['dest'], 'ur') + ' }']
            else: out.append(self.setvf(u.a['d'], u.a['dest'], ur))
        if u.op == 'CLIP':
            out.append('wclip = ((wclip << 6) | clipFlags(%s, %s)) & 0xFFFFFFu;' % (VF(u.a['fs']), VF(u.a['ft'])))
            if l.op != 'FCSET': out.append('cn%d = wclip;' % slots['clip'])
        lw = lambda expr: out.append(self.setvf(l.vfw[0], l.vfw[1], expr)) if l.vfw and not shadow else None
        def iw(expr):
            if l.viw:
                if l.bkdelay: out.append('bk = %s;' % VI(l.viw))
                self.iwritten.add(l.viw); out.append('%s = %s;' % (VI(l.viw), expr))
        s16 = lambda e: 'static_cast<int16_t>(%s)' % e
        o = l.op
        comp = lanes(a['dest'])[0] if o in ('ILW', 'ILWR') and a['dest'] else 3
        def store(addr):
            if a['dest'] == 15: out.append('ST(m, %s, %s);' % (addr, VF(a['fs'])))
            elif a['dest']: out.append('ST(m, %s, _mm_blend_ps(LD(m, %s), %s, %d));' % (addr, addr, VF(a['fs']), imm8(a['dest'])))
        off = lambda r, i: VI(r) + (' + %d' % i if i else '')
        if o == 'LQ': lw('LD(m, %s)' % off(a['is_'], a['imm']))
        elif o == 'SQ': store(off(a['it'], a['imm']))
        elif o == 'LQI': lw('LD(m, %s)' % VI(a['is_'])); iw(s16(VI(a['is_']) + ' + 1'))
        elif o == 'LQD': iw(s16(VI(a['is_']) + ' - 1')); lw('LD(m, %s)' % VI(a['is_']))
        elif o == 'SQI': store(VI(a['it'])); iw(s16(VI(a['it']) + ' + 1'))
        elif o == 'SQD': iw(s16(VI(a['it']) + ' - 1')); store(VI(a['it']))
        elif o == 'ILW': iw('LW(m, %s, %d)' % (off(a['is_'], a['imm']), comp))
        elif o == 'ILWR': iw('LW(m, %s, %d)' % (VI(a['is_']), comp))
        elif o in ('ISW', 'ISWR'):
            for c in lanes(a['dest']): out.append('SW(m, %s, %d, %s);' % (off(a['is_'], a['imm'] if o == 'ISW' else 0), c, VI(a['it'])))
        elif o in ('IADDIU', 'IADDI'): iw(s16('%s + %d' % (VI(a['is_']), a['imm'])))
        elif o == 'ISUBIU': iw(s16('%s - %d' % (VI(a['is_']), a['imm'])))
        elif o == 'IADD': iw(s16('%s + %s' % (VI(a['is_']), VI(a['it']))))
        elif o == 'ISUB': iw(s16('%s - %s' % (VI(a['is_']), VI(a['it']))))
        elif o == 'IAND': iw('%s & %s' % (VI(a['is_']), VI(a['it'])))
        elif o == 'IOR': iw('%s | %s' % (VI(a['is_']), VI(a['it'])))
        elif o == 'FCEQ': iw('clip == 0x%Xu ? 1 : 0' % a['imm'])
        elif o == 'FCAND': iw('(clip & 0x%Xu) != 0u ? 1 : 0' % a['imm'])
        elif o == 'FCOR': iw('(clip | 0x%Xu) == 0xFFFFFFu ? 1 : 0' % a['imm'])
        elif o == 'FMAND': iw('static_cast<int32_t>(mac & static_cast<uint16_t>(%s))' % VI(a['is_']))
        elif o == 'FCGET': iw('static_cast<int32_t>(clip & 0xFFFu)')
        elif o == 'FCSET': out.append('wclip = 0x%Xu; cn%d = wclip;' % (a['imm'], slots['clip']))
        elif o == 'MOVE': lw(VF(a['fs']))
        elif o == 'MR32': lw('MR32(%s)' % VF(a['fs']))
        elif o in ('DIV', 'RSQRT'): out.append('qn = %s(LANE(N(%s), %d), LANE(N(%s), %d));' % ('vuDiv' if o == 'DIV' else 'vuRsqrt', VF(a['fs']), a['fsf'], VF(a['ft']), a['ftf']))
        elif o == 'SQRT': out.append('qn = vuSqrt(LANE(N(%s), %d));' % (VF(a['ft']), a['ftf']))
        elif o == 'MTIR': iw('INT16(%s, %d)' % (VF(a['fs']), a['fsf']))
        elif o == 'MFIR': lw('_mm_castsi128_ps(_mm_set1_epi32(%s))' % VI(a['is_']))
        elif o == 'MFP': lw('_mm_set1_ps(p)')
        elif o in ('XTOP', 'XITOP'): iw('static_cast<int32_t>(s.%s & 0x3FFu)' % ('top' if o == 'XTOP' else 'itop'))
        elif o == 'XGKICK': out.append('context.kick(context, static_cast<uint16_t>(%s));' % VI(a['is_']))
        elif o == 'EFUV': out.append('pn%d = %s(N(%s));' % (slots['p'], a['f'], VF(a['fs'])))
        elif o == 'EFUS': out.append('pn%d = %s(LANE(N(%s), %d));' % (slots['p'], a['f'], VF(a['fs']), a['fsf']))
        elif l.pipe == 'BR':
            rb = lambda r: 'bk' if bk and r == bk else VI(r)
            cmp = {'IBEQ': '==', 'IBNE': '!=', 'IBLTZ': '<', 'IBGTZ': '>', 'IBLEZ': '<=', 'IBGEZ': '>='}.get(o)
            if cmp: out.append('%s = %s %s %s;' % (taken, rb(a['is_']), cmp, rb(a['it']) if o in ('IBEQ', 'IBNE') else '0'))
            if o in ('JR', 'JALR') and taken == 'jump': out.append('jump = (static_cast<uint32_t>(%s) * 8u) & 0x3FFFu;' % rb(a['is_']))
            if o in ('BAL', 'JALR'): iw('%d' % (((pc + 16) & 0x7FFF) // 8))
        elif o not in ('NOP', 'WAITQ', 'WAITP'): raise Unsupported(o)
        out += up
        if ib is not None: out.append('imm = normal(F(%s));' % ib)
        return out + post

    @staticmethod
    def flush(st):
        out = []
        if st.q: out.append('q = qn;')
        for r, s in sorted(st.clip): out.append('clip = cn%d;' % s)
        for r, s in sorted(st.mac): out.append('mac = mn%d;' % s)
        for r, s in sorted(st.p): out.append('p = pn%d;' % s)
        return out

    def emit(self):
        p = self.p
        self.vused, self.vwritten, self.iused, self.iwritten = set(), set(), set(), set()
        ids = {}; order = []; refs = collections.Counter()
        # Layout: follow the fall-through, then whatever is left.
        todo = [p.start]
        while todo:
            k = todo.pop()
            while k not in ids:
                ids[k] = len(ids); order.append(k)
                n = p.nodes[k]
                if not n['succ']: break
                if n['kind'] == 'if': todo.append(n['succ'][0]); k = n['succ'][1]
                elif n['kind'] == 'dyn': todo += n['succ']; break
                else: k = n['succ'][0]
        body = []
        for i, k in enumerate(order):
            n = p.nodes[k]; nxt = order[i + 1] if i + 1 < len(order) else None
            lines = []; clean = set(p.cleanin[k])
            taken = 'jump' if n['kind'] == 'dyn' else 'taken'
            for st in n['steps']:
                lines += self.step(st, clean, taken)
                clean = p.clean_step(st[0], clean)
            def go(t):
                refs[t] += 1; return 'goto L%d;' % ids[t]
            def bail(t):
                return '{ %s pc = 0x%Xu; done = false; goto SAVE; }' % (' '.join(self.flush(t[1])), t[0])
            if n['kind'] == 'if':
                if n['back']: lines.append('if (taken && --fuel == 0) ' + bail(n['succ'][0]))
                lines.append('if (taken) ' + go(n['succ'][0]))
                if n['succ'][1] != nxt: lines.append(go(n['succ'][1]))
            elif n['kind'] in ('goto', 'next'):
                if n.get('back'): lines.append('if (--fuel == 0) ' + bail(n['succ'][0]))
                if n['succ'][0] != nxt: lines.append(go(n['succ'][0]))
            elif n['kind'] == 'dyn':
                lines.append('switch (jump) {')
                for t, key in sorted(n['jr'].items()): lines.append('case 0x%Xu: %s' % (t, go(key)))
                lines.append('default: %s pc = jump; done = false; goto SAVE; }' % ' '.join(self.flush(n['jrst'])))
            else:
                lines += self.flush(n['state']); lines.append('pc = 0x%Xu; goto SAVE;' % n['pc'])
            body.append((k, lines))
        o = ['static bool %s(Vu1CompiledContext &context) // entry %04x, %d pairs, %d nodes' % (self.name, p.entry, len(p.used), len(p.nodes)), '{']
        o += ['RoundingScope rounding;', 'VU1State &s = *context.state;', 'uint8_t *const m = context.mem;', 'const V K0 = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);',
              'bool done = true, taken = false; uint32_t pc = 0, jump = 0; int fuel = 1 << 20; int32_t bk = 0;',
              'float q = s.q, p = s.p, imm = s.i, qn = 0.0f, pn0 = 0.0f, pn1 = 0.0f, pn2 = 0.0f;',
              'uint32_t clip = s.clip, wclip = s.clip, cn0 = 0, cn1 = 0, cn2 = 0, cn3 = 0, cn4 = 0;', 'uint32_t mac = s.mac, mn0 = 0, mn1 = 0, mn2 = 0, mn3 = 0, mn4 = 0;', 'V acc = _mm_loadu_ps(s.acc);']
        for r in sorted(self.vused): o.append('V v%d = _mm_loadu_ps(s.vf[%d]);' % (r, r))
        for r in sorted(self.iused): o.append('int32_t i%d = s.vi[%d];' % (r, r))
        o.append('(void)taken; (void)jump; (void)bk; (void)qn; (void)pn0; (void)pn1; (void)pn2; (void)cn0; (void)cn1; (void)cn2; (void)cn3; (void)cn4; (void)wclip; (void)mac; (void)mn0; (void)mn1; (void)mn2; (void)mn3; (void)mn4;')
        for k, lines in body:
            if refs[k]: o.append('L%d: // %04x' % (ids[k], k[0]))
            elif lines: lines[0] += ' // %04x' % k[0]
            o += lines or [';']
        o.append('SAVE:')
        for r in sorted(self.vwritten): o.append('_mm_storeu_ps(s.vf[%d], v%d);' % (r, r))
        for r in sorted(self.iwritten): o.append('s.vi[%d] = i%d;' % (r, r))
        o += ['_mm_storeu_ps(s.acc, acc);', 's.q = q; s.p = p; s.i = imm; s.clip = clip; s.pc = pc;', 'return done;', '}']
        return '\n'.join(o)

def programs_on(disc):
    d = disc.data(START, SIZE)
    programs = []; o = 0
    while o < len(d) - 8:
        code = struct.unpack_from('<I', d, o)[0]
        imm, n = code & 0xFFFF, ((code >> 16) & 0xFF) or 256
        if code >> 24 == 0x4A and (o + 4) % 8 == 0 and imm < 2048 and o + 4 + n * 8 <= len(d) and \
                all((struct.unpack_from('<I', d, o + 8 + k)[0] >> 25) & 3 == 0 for k in range(0, n * 8, 8)):
            body = d[o + 4:o + 4 + n * 8]
            if imm and programs: assert imm * 8 == len(programs[-1]); programs[-1] += body
            else: programs.append(body)
            o += 4 + n * 8
        else: o += 4
    return programs

def entries(code):
    """Address 0 and the pair after each program end (E bit and its delay slot): where MSCNT goes on and MSCAL enters."""
    ends = [k for k in range(0, len(code), 8) if struct.unpack_from('<I', code, k + 4)[0] & 0x40000000]
    return [0] + [k + 16 for k in ends if k + 16 < len(code)]


def translate(disc):
    progs, seen, skipped, total = [], set(), collections.Counter(), 0
    for img, pc in [(p.ljust(16384, b'\0'), pc) for p in programs_on(disc) for pc in entries(p)]:
        try: prog = Program(img, pc)
        except Unsupported as x: skipped['%04x: %s' % (pc, x)] += 1; continue
        used = sorted(prog.used); ranges = []
        for a in used:
            if ranges and ranges[-1][0] + ranges[-1][1] == a: ranges[-1][1] += 8
            else: ranges.append([a, 8])
        code = b''.join(img[a:a + n] for a, n in ranges)
        key = (pc, tuple(map(tuple, ranges)), code)
        if key in seen: continue
        seen.add(key)
        name = 'p%04x_%s' % (pc, hashlib.md5(repr(key).encode()).hexdigest()[:8])
        progs.append((name, pc, ranges, code, Emitter(prog, name).emit()))
        total += len(prog.nodes)
    f = io.StringIO()
    f.write('// Made by games/mhdos/tools/vu1_programs.py from the game\'s own. Never commit it.\n#include "vu1rt.h"\nusing namespace vu1rt;\nnamespace\n{\n')
    for name, pc, ranges, code, text in progs:
        f.write(text + '\n')
        f.write('const uint16_t %s_r[] = {%s};\n' % (name, ', '.join('0x%X, 0x%X' % tuple(r) for r in ranges)))
        f.write('const uint8_t %s_c[] = {%s};\n' % (name, ','.join(map(str, code))))
    f.write('const Vu1CompiledProgram kPrograms[] = {\n')
    for name, pc, ranges, code, _ in progs: f.write('{0x%X, %d, %s_r, %s_c, %s},\n' % (pc, len(ranges), name, name, name))
    f.write('};\n[[maybe_unused]] const bool registered = (ps2RegisterVu1Programs(kPrograms, sizeof(kPrograms) / sizeof(kPrograms[0])), true);\n}\n')
    print(f'{len(progs)} vector programs, {total} nodes, left to the interpreter: {dict(skipped)}')
    return f.getvalue()
