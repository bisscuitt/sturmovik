"""AI tests: the C port (src/ai.c, src/aimath.c via libaishim.so) against the original seg 1068 AI
under unicorn (tests/ai/run.sh).

  math      bearing_between, maybe_pitch_between, isqrt32, angle_approach, angle_norm and
            maybe_add_heading_vector on random arguments
  think     random objects and brains (every state 0..0x16, engagement phases, scripts, events):
            ai_load_state 219e + ai_think 472a, compared field by field (the working copy
            DS:e347..e3a2, dt/delay, RNG state, other objects, threat counters, the weapon /
            effect calls)
  sched     several brains through ai_scheduler_tick 4634 for many frames (wake list, every brain)
  detect    player_detection_update a13f + enemy_intercept_dispatch a360

usage: aitest.py [math|think|sched|detect|all] [-n N] [-s SEED] [-v]"""
import ctypes, os, random, struct, sys
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR
from unicorn.x86_const import *

EXE = os.environ.get('SU25_UNP', 'build/re/SU25_UNP.EXE')
DATA = os.environ.get('SU25_DATA', 'su25').encode()
LIB = os.environ.get('AISHIM', 'build/aitest/libaishim.so')

DSEG = 0x31d7
OBJSEG = 0x6000
SCRSEG = 0x7000
STUB = 0x9F000
SPTOP = 0xFFC0
RETIP = 0xe570          # near return address inside seg 1068 where the emulation stops
OBJ0, OBJSTRIDE = 0x100, 0x50


def R(gseg, off):
    return (gseg - 0x1000) * 16 + off


img = open(EXE, 'rb').read()[0x2340:]
DSIMG = img[R(0x41d7, 0):R(0x41d7, 0) + 0x10000]


def ds8(a): return DSIMG[a]
def ds16(a): return struct.unpack_from('<H', DSIMG, a)[0]
def s16(v): v &= 0xffff; return v - 0x10000 if v & 0x8000 else v
def s32(v): v &= 0xffffffff; return v - (1 << 32) if v & 0x80000000 else v
def off_of(i): return OBJ0 + (i - 1) * OBJSTRIDE


class Emu:
    def __init__(self):
        u = Uc(UC_ARCH_X86, UC_MODE_16)
        u.mem_map(0, 0x100000)
        u.mem_write(0, img)
        u.mem_write(STUB, b'\xf4')
        self.u = u
        self.log = []
        # (addr) -> (near, pop bytes after the return address, fn(args) -> ax)
        st = {
            R(0x1068, 0x2334): (True, 0x10, self._launch),
            R(0x1068, 0x389f): (True, 0x12, self._explosion),
            R(0x1068, 0x99ce): (False, 0, self._smoke),
            R(0x38bf, 0x036d): (False, 0, self._crater),
            R(0x1068, 0xb02b): (False, 0, self._groundkill),
            R(0x1068, 0xb849): (False, 4, self._message),
            R(0x3402, 0x03d5): (False, 0, self._lsound),
            R(0x3402, 0x0378): (False, 0, lambda a: self._sfx(0)),
            R(0x3402, 0x0395): (False, 0, lambda a: self._sfx(1)),
            R(0x3402, 0x04dc): (False, 0, lambda a: self._sfx(9)),
            R(0x1068, 0x765e): (False, 2, lambda a: 0),
            R(0x32e6, 0x014e): (False, 0x1a, lambda a: 0),
            R(0x2e1c, 0x033d): (False, 8, lambda a: 0),
        }
        self.stubs = st
        for a in st:
            u.hook_add(UC_HOOK_CODE, self._stub, begin=a, end=a)
        u.hook_add(UC_HOOK_INTR, self._intr)
        self.trace = None
        u.hook_add(UC_HOOK_CODE, self._rand, begin=R(0x1ec0, 0x8f08), end=R(0x1ec0, 0x8f08))
        u.hook_add(UC_HOOK_CODE, self._think, begin=R(0x1068, 0x472a), end=R(0x1068, 0x472a))
        self.thinks = []
        u.hook_add(UC_HOOK_CODE, self._ev, begin=R(0x1068, 0x50a1), end=R(0x1068, 0x50a1))
        u.hook_add(UC_HOOK_CODE, self._wk, begin=R(0x1068, 0x50fa), end=R(0x1068, 0x50fa))
        u.hook_add(UC_HOOK_CODE, self._spawn, begin=R(0x1068, 0x917b), end=R(0x1068, 0x917b))
        self.respawn = False

    def _spawn(self, u, addr, size, ud):
        self.respawn = True
        self.spawns = getattr(self, 'spawns', 0) + 1

    def _ev(self, u, addr, size, ud):
        o, = self.r(DSEG, 0xe37a, 'H')
        self.thinks.append('%d:%x' % (self.objid(o), 0x100 | u.reg_read(UC_X86_REG_AX)))

    def _wk(self, u, addr, size, ud):
        o, = self.r(DSEG, 0xe37a, 'H')
        self.thinks.append('%d:%x' % (self.objid(o), 0x10000 | u.reg_read(UC_X86_REG_AX)))
        self.thinks.append('%d:%x' % (self.objid(o), 0x20000 | self.r(DSEG, 0xe372, 'H')[0]))
        self.thinks.append('%d:%x' % (self.objid(o), 0x30000 | self.r(DSEG, 0xe347, 'H')[0]))
        self.thinks.append('%d:%x' % (self.objid(o), 0x40000 | self.r(DSEG, 0xb462, 'H')[0]))

    def _think(self, u, addr, size, ud):
        o, = self.r(DSEG, 0xe37a, 'H')
        self.thinks.append('%d:%x' % (self.objid(o), self.r(DSEG, 0xe384, 'B')[0]))
        tr = os.environ.get('AITRACE')
        if tr:
            a, b = [int(x, 16) for x in tr.split(',')]
            u.hook_add(UC_HOOK_CODE, self._tr, begin=R(0x1068, a), end=R(0x1068, b))

    def _tr(self, u, addr, size, ud):
        if self.trace is not None:
            self.trace.append('%04x' % (addr - R(0x1068, 0)))

    def _rand(self, u, addr, size, ud):
        if self.trace is None: return
        sp = u.reg_read(UC_X86_REG_SP); ss = u.reg_read(UC_X86_REG_SS)
        ip, cs, n = struct.unpack('<HHH', u.mem_read(ss * 16 + sp, 6))
        if cs + 0x1000 == 0x1ec0:  # rand8 / random / rand_bit: one more level
            bp = u.reg_read(UC_X86_REG_BP)
            ip2, = struct.unpack('<H', u.mem_read(ss * 16 + sp + 0x8, 2))
            self.trace.append('rand_bits(%d) from 1ec0:%04x' % (n, ip))
        else:
            self.trace.append('rand_bits(%d) from %04x:%04x' % (n, cs + 0x1000, ip))

    def objid(self, off):
        if off == 0: return 0
        i = (off - OBJ0) // OBJSTRIDE + 1
        return i if off_of(i) == off else 0x10000 + off

    def _args(self, near, n):
        u = self.u
        sp = u.reg_read(UC_X86_REG_SP); ss = u.reg_read(UC_X86_REG_SS)
        base = ss * 16 + sp + (2 if near else 4)
        return list(struct.unpack('<%dH' % n, u.mem_read(base, 2 * n)))

    def _launch(self, a):
        tgt, pitch, yaw, pos, slo, shi, sh, d = a[:8]
        p = self.r(DSEG, pos, 'iii')
        self.log.append((1, d, self.objid(sh), self.objid(tgt), p[0], p[1], p[2], s32(slo | shi << 16), s16(yaw), s16(pitch)))
        return 1

    def _explosion(self, a):
        z = s32(a[0] | a[1] << 16); y = s32(a[2] | a[3] << 16); x = s32(a[4] | a[5] << 16)
        self.log.append((2, x, y, z, a[6], a[7], self.objid(a[8])))
        return 0

    def _smoke(self, a):
        p = self.r(DSEG, a[0], 'iii')
        self.log.append((3, p[0], p[1], p[2], s16(a[1])))
        return 0

    def _crater(self, a):
        self.log.append((4, s32(a[0] | a[1] << 16), s32(a[2] | a[3] << 16)))
        return 0

    def _groundkill(self, a):
        self.log.append((5, self.objid(a[0])))
        return 0

    def _message(self, a):
        off, seg = a[0], a[1]
        s = bytes(self.u.mem_read(seg * 16 + off, 128)).split(b'\0')[0]
        self.log.append((6, len(s)))
        return 0

    def _lsound(self, a):
        self.log.append((7, a[0]))
        return 0

    def _sfx(self, i):
        self.log.append((8, i))
        return 0

    def _stub(self, u, addr, size, ud):
        near, pop, fn = self.stubs[addr]
        v = fn(self._args(near, 12)) or 0
        sp = u.reg_read(UC_X86_REG_SP); ss = u.reg_read(UC_X86_REG_SS)
        if near:
            ip, = struct.unpack('<H', u.mem_read(ss * 16 + sp, 2))
            u.reg_write(UC_X86_REG_SP, sp + 2 + pop)
        else:
            ip, cs = struct.unpack('<HH', u.mem_read(ss * 16 + sp, 4))
            u.reg_write(UC_X86_REG_SP, sp + 4 + pop)
            u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_AX, v & 0xffff)
        u.reg_write(UC_X86_REG_IP, ip)

    def _intr(self, u, intno, ud):
        self.fault = intno
        u.emu_stop()

    def w(self, seg, off, fmt, *v):
        self.u.mem_write(seg * 16 + off, struct.pack('<' + fmt, *v))

    def r(self, seg, off, fmt):
        n = struct.calcsize('<' + fmt)
        return struct.unpack('<' + fmt, self.u.mem_read(seg * 16 + off, n))

    def rd(self, seg, off, n):
        return bytes(self.u.mem_read(seg * 16 + off, n))

    def call_near(self, off, words=()):
        u = self.u
        for reg in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS):
            u.reg_write(reg, DSEG)
        sp = SPTOP
        for x in reversed([RETIP] + list(words)):
            sp -= 2
            u.mem_write(DSEG * 16 + sp, struct.pack('<H', x & 0xffff))
        u.reg_write(UC_X86_REG_SP, sp)
        u.reg_write(UC_X86_REG_BP, 0)
        cs = 0x1068 - 0x1000
        u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_IP, off)
        self.fault = None
        end = cs * 16 + RETIP
        u.emu_start(cs * 16 + off, end, count=20_000_000)
        if self.fault is not None:
            raise RuntimeError('int %d' % self.fault)
        if u.reg_read(UC_X86_REG_CS) * 16 + u.reg_read(UC_X86_REG_IP) != end:
            raise RuntimeError('stopped at %04x:%04x' % (u.reg_read(UC_X86_REG_CS) + 0x1000, u.reg_read(UC_X86_REG_IP)))
        return u.reg_read(UC_X86_REG_AX) | u.reg_read(UC_X86_REG_DX) << 16

    def call_far(self, gseg, off, words=()):
        u = self.u
        for reg in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS):
            u.reg_write(reg, DSEG)
        sp = SPTOP
        for x in reversed([0, STUB >> 4] + list(words)):
            sp -= 2
            u.mem_write(DSEG * 16 + sp, struct.pack('<H', x & 0xffff))
        u.reg_write(UC_X86_REG_SP, sp)
        u.reg_write(UC_X86_REG_BP, 0)
        cs = gseg - 0x1000
        u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_IP, off)
        self.fault = None
        u.emu_start(cs * 16 + off, STUB, count=20_000_000)
        if self.fault is not None:
            raise RuntimeError('int %d' % self.fault)
        return u.reg_read(UC_X86_REG_AX) | u.reg_read(UC_X86_REG_DX) << 16


def load_lib():
    L = ctypes.CDLL(LIB)
    L.shim_get_brain.restype = ctypes.POINTER(ctypes.c_uint8)
    L.shim_ds.restype = ctypes.POINTER(ctypes.c_uint8)
    L.shim_isqrt.argtypes = [ctypes.c_uint32]
    for f in ('shim_bearing',):
        getattr(L, f).argtypes = [ctypes.c_int32] * 4
    L.shim_move.argtypes = [ctypes.POINTER(ctypes.c_int32), ctypes.c_int32, ctypes.c_int, ctypes.c_int]
    if L.shim_init(DATA) != 0:
        sys.exit('aishim: cannot load the game data from %s' % DATA.decode())
    return L


def I32(*v):
    return (ctypes.c_int32 * len(v))(*[s32(x) for x in v])


# ------------------------------------------------------------------ math

def run_math(L, E, n, rnd):
    bad = 0
    def big():
        return rnd.choice([rnd.randint(-0x100, 0x100), rnd.randint(-0x10000, 0x10000), rnd.randint(-0x4000000, 0x4000000),
                           rnd.randint(-0x7fffffff, 0x7fffffff)])
    for k in range(n):
        f = [rnd.randint(0, 0x4400000) for _ in range(3)]
        t = [x + big() for x in f]
        t = [s32(x) for x in t]
        a = s16(E.call_far(0x1ec0, 0x7afc, [t[2] & 0xffff, t[2] >> 16 & 0xffff, t[0] & 0xffff, t[0] >> 16 & 0xffff,
                                             f[2] & 0xffff, f[2] >> 16 & 0xffff, f[0] & 0xffff, f[0] >> 16 & 0xffff]) & 0xffff)
        b = L.shim_bearing(f[0], f[2], t[0], t[2])
        if a != b:
            bad += 1
            if bad < 6: print('bearing', f, t, a, b)
        ws = []
        for v in (t[2], t[1], t[0], f[2], f[1], f[0]):
            ws += [v & 0xffff, v >> 16 & 0xffff]
        a = s16(E.call_far(0x1ec0, 0x7c35, ws) & 0xffff)
        b = L.shim_pitch(I32(*f), I32(*t))
        if a != b:
            bad += 1
            if bad < 6: print('pitch', f, t, a, b)
        v = rnd.randint(0, 0x3fffffff) >> rnd.randint(0, 28)
        a = E.call_far(0x1ec0, 0x7a8d, [v & 0xffff, v >> 16]) >> 16
        b = L.shim_isqrt(v)
        if a != b:
            bad += 1
            if bad < 6: print('isqrt', v, a, b)
        c, tg, st = rnd.randint(0, 2879), rnd.randint(0, 2879), rnd.choice([rnd.randint(0, 100), rnd.randint(0, 3000)])
        a = s16(E.call_near(0x2cb1, [st, tg, c]) & 0xffff)
        b = L.shim_approach(c, tg, st)
        if a != b:
            bad += 1
            if bad < 6: print('approach', c, tg, st, a, b)
        x = rnd.randint(-30000, 30000)
        a = s16(E.call_far(0x1ec0, 0x49c0, [x & 0xffff]) & 0xffff)
        b = L.shim_norm(x)
        if a != b:
            bad += 1
            if bad < 6: print('norm', x, a, b)
        p = [rnd.randint(-0x1000000, 0x1000000) for _ in range(3)]
        d = rnd.choice([rnd.randint(-10, 0x4000), rnd.randint(0x4000, 0x200000)])
        pt, yw = rnd.choice([0, rnd.randint(0, 2879)]), rnd.randint(0, 2879)
        E.w(DSEG, 0xf000, 'iii', *p)
        E.call_far(0x2d2c, 0x000c, [d & 0xffff, d >> 16 & 0xffff, pt, yw, 0xf000, DSEG])
        a = list(E.r(DSEG, 0xf000, 'iii'))
        cp = I32(*p)
        L.shim_move(cp, d, pt, yw)
        if a != list(cp):
            bad += 1
            if bad < 6: print('move', p, d, pt, yw, a, list(cp))
    print('math: %d cases, %d mismatches' % (n, bad))
    return bad


# ------------------------------------------------------------------ world construction

BRAIN_CLASSES = None


def brain_classes():
    global BRAIN_CLASSES
    if BRAIN_CLASSES is None:
        s = set()
        for t in range(0x80):
            a = R(0x3b78, 2) + 3 * t
            k = img[a]; p = struct.unpack_from('<H', img, a + 1)[0]
            if k == 0 and 0 < p < 0xfff0 and ds8(p + 0x16) & 4 and ds16(p):
                s.add(p)
        BRAIN_CLASSES = sorted(s)
    return BRAIN_CLASSES


class Scene:
    """objects 1..n (1 = the player), brains for all of them, mirrored into the C port and the emulator"""

    def __init__(self, rnd, n):
        self.rnd = rnd
        self.n = n
        self.cls = [0] * (n + 1)
        self.obj = [None] * (n + 1)
        self.brain = [None] * (n + 1)
        self.scripts = []
        self.fixups = {}  # script index -> offsets of 0x15 leader words (ids; brain pointers in the emulator)

    def cls_of(self, b):
        return self.cls[b[2] | b[3] << 8]

    def make_script(self, ids):
        rnd = self.rnd
        b = bytearray()
        fix = []
        for k in range(rnd.randint(1, 5)):
            d = rnd.choice([0, 1, 5, 30, 0xfffe, 0xffff])
            op = rnd.choice([0, 2, 3, 6, 8, 9, 0xa, 0xb, 0x15, 0x16, 0xee, 0xef, 0xf0, 0xf1, 0xf2, 0xfe, 0xff, 2, 2, 0xb])
            b += struct.pack('<HB', d, op)
            def c24():
                v = rnd.randint(0, 0x4400000) >> 8
                return struct.pack('<I', v)[:3]
            if op in (2, 3): b += c24() + c24() + c24()
            elif op == 6: b += c24() + c24() + c24() + c24() + c24() + c24()
            elif op == 0xb: b += c24() + c24()
            elif op == 0x15:
                fix.append(len(b))
                b += struct.pack('<Hhhh', rnd.choice(ids), *[rnd.randint(-300, 300) for _ in range(3)])
            elif op == 0xee: b += struct.pack('<H', rnd.randint(0, 4))
            elif op == 0xef: b += b'HELLO\0'
            elif op == 0xf0: b += struct.pack('<H', rnd.randint(0, 0x50))
        b += struct.pack('<HB', 0, 0xff)
        self.scripts.append(bytes(b))
        self.fixups[len(self.scripts)] = fix
        return len(self.scripts)

    def build(self):
        rnd, n = self.rnd, self.n
        classes = brain_classes()
        cx, cz = rnd.randint(0x400000, 0x3c00000), rnd.randint(0x400000, 0x3c00000)
        ids = list(range(1, n + 1))
        for i in ids:
            c = 0x1d06 if i == 1 else rnd.choice(classes)
            self.cls[i] = c
            kind = ds8(c + 0x12)
            desc = ds16(c)
            flags = (ds16(c + 2) | 0x801) & (0xffff if kind == 5 else ~0x10 & 0xffff)
            flags |= ds16(desc + 0x2a)
            flags &= ~0x0a  # no static (2) or drawn (8) objects
            if i > 1 and rnd.random() < 0.1: flags &= ~1
            if rnd.random() < 0.05: flags |= 0x4000
            spread = rnd.choice([0x10000, 0x100000, 0x400000, 0x2000000])
            x = cx + rnd.randint(-spread, spread)
            z = cz + rnd.randint(-spread, spread)
            gr = ds16(desc + 0x28)
            if kind <= 1 and rnd.random() < 0.8:
                y = rnd.choice([gr, rnd.randint(0, 0x100000), rnd.randint(0, 0x1000000), rnd.randint(0x7f0000, 0x900000)])
            else:
                y = gr
            yaw = rnd.randint(0, 2879)
            pitch = rnd.choice([0, rnd.randint(0, 0xf0), rnd.randint(0xa50, 0xb3f), rnd.randint(0, 2879)])
            roll = rnd.choice([0, rnd.randint(0, 2879)])
            self.obj[i] = dict(desc=desc, flags=flags & 0xffff, x=x, y=y, z=z, yaw=yaw, pitch=pitch, roll=roll)
        for i in ids:
            self.brain[i] = self.make_brain(i, ids)
        return self

    def make_brain(self, i, ids):
        rnd = self.rnd
        c = self.cls[i]
        b = bytearray(0x2b)
        struct.pack_into('<HH', b, 0, c, i)
        b[4] = ds8(c + 0xb)
        kind = ds8(c + 0x12)
        b[5] = rnd.choice([0x10, 0x10, 0x10, 0x11, 0x12, 0x14, 0x50, 0x00, 0x16])
        if kind >= 4 and rnd.random() < 0.3: b[5] |= 0x20
        st = rnd.choice(list(range(0x17)) + [kind == 4 and 1 or 0] * 3)
        if b[5] & 0x20: st = rnd.choice([0, 1, 1, 7])  # small brains (sites) never leave these states
        b[0xc] = st
        b[0xd] = rnd.choice([0, 0, 1, 2, 3])
        b[0x10] = rnd.choice([0, 0, 1, 0xff])
        b[0x11] = rnd.choice([0, 1, 2, 5])
        self.sec = getattr(self, 'sec', 0)
        others = [j for j in ids if j != i]
        tgt = rnd.choice([0, 1, 1, rnd.choice(others)]) if others else 0
        struct.pack_into('<H', b, 0x14, tgt)
        if rnd.random() < 0.5:
            struct.pack_into('<HH', b, 0x16, self.make_script(ids), 0)
        else:
            struct.pack_into('<HH', b, 0x16, 0, 0xffff)
        sp = rnd.choice([0, rnd.randint(0, 0x30000), rnd.randint(-0x1000, 0x80000)])
        struct.pack_into('<i', b, 0x1a, sp)
        b[0x1e] = rnd.randint(0, 255) if rnd.random() < 0.3 else 0
        b[0x1f] = rnd.choice([0, 0, rnd.randint(0, 255)])
        for k in range(0x20, 0x2b): b[k] = rnd.randint(0, 255)
        b[0x2a] &= 7
        if st in (4, 5):
            struct.pack_into('<H', b, 0x20, rnd.choice(ids))
            struct.pack_into('<hhh', b, 0x22, *[rnd.randint(-2000, 2000) for _ in range(3)])
        if st == 0x15:
            struct.pack_into('<H', b, 0x20, rnd.choice(ids))
            struct.pack_into('<hhh', b, 0x22, *[rnd.randint(-300, 300) for _ in range(3)])
        return b

    # --- C side
    def to_c(self, L):
        L.shim_setup(self.n)
        for k, s in enumerate(self.scripts):
            L.shim_script(s, len(s))
        for i in range(1, self.n + 1):
            o = self.obj[i]
            L.shim_obj(i, I32(o['desc'], o['flags'], o['x'], o['y'], o['z'], o['yaw'], o['pitch'], o['roll']))
            L.shim_brain(i, bytes(self.brain[i]))

    # --- emulator side
    def brain_to_emu(self, b, st=None):
        e = bytearray(b)
        nx = struct.unpack_from('<H', b, 6)[0]
        struct.pack_into('<H', e, 6, off_of(nx) + 0x18 if nx else 0)
        o = struct.unpack_from('<H', b, 2)[0]
        struct.pack_into('<H', e, 2, off_of(o) if o else 0)
        t = struct.unpack_from('<H', b, 0x14)[0]
        struct.pack_into('<H', e, 0x14, off_of(t) if t else 0)
        sg = struct.unpack_from('<H', b, 0x16)[0]
        if not (b[5] & 0x20):
            struct.pack_into('<H', e, 0x16, SCRSEG + (sg - 1) * 0x20 if sg else 0)
            st = b[0xc] if st is None else st
            p = struct.unpack_from('<H', b, 0x20)[0]
            if st in (4, 5): struct.pack_into('<H', e, 0x20, off_of(p) if p else 0)
            if st == 0x15: struct.pack_into('<H', e, 0x20, off_of(p) + 0x18 if p else 0)
        return e

    def to_emu(self, E):
        for k, s in enumerate(self.scripts):
            e = bytearray(s)
            for at in self.fixups.get(k + 1, []):
                i = struct.unpack_from('<H', e, at)[0]
                struct.pack_into('<H', e, at, off_of(i) + 0x18)
            E.u.mem_write((SCRSEG + k * 0x20) * 16, bytes(e))
        for i in range(1, self.n + 1):
            o = self.obj[i]
            off = off_of(i)
            E.w(OBJSEG, off, 'HHHiiihhh', o['desc'], o['flags'], 0, o['x'], o['y'], o['z'], s16(o['yaw']), s16(o['pitch']), s16(o['roll']))
            E.u.mem_write(OBJSEG * 16 + off + 0x18, bytes(self.brain_to_emu(self.brain[i])))
        E.w(DSEG, 0x00ec, 'H', OBJSEG)
        E.w(DSEG, 0x011c, 'HH', off_of(1), OBJSEG)
        E.w(DSEG, 0xe462, 'H', off_of(1) + 0x18)
        # the global list DS:00ee: n .. 1
        E.w(DSEG, 0x00ee, 'H', off_of(self.n))
        for i in range(1, self.n + 1):
            E.w(OBJSEG, off_of(i) + 4, 'H', off_of(i - 1) if i > 1 else 0)


def set_env(L, E, rnd, sc):
    sec = rnd.randint(20, 3000)
    clk = sec * 256 + rnd.randint(0, 255)
    sc.sec, sc.clk = sec, clk
    view = rnd.choice([1, 1, 7, 8, 0])
    tp = rnd.choice([0, 0, rnd.randint(1, sc.n)])
    a = sc.obj[2 if sc.n >= 2 else 1]
    camx, camz = a['x'] + rnd.randint(-0x80000, 0x80000), a['z'] + rnd.randint(-0x80000, 0x80000)
    ja, jb = rnd.random() < 0.2, rnd.random() < 0.2
    flare, chaff = sec + rnd.randint(-5, 5), sec + rnd.randint(-5, 5)
    psp = rnd.choice([0, rnd.randint(-0x1000, 0x80000)])
    detail, weather = rnd.randint(0, 2), rnd.randint(0, 4)
    dt = rnd.randint(1, 30)
    L.shim_env(I32(clk, sec, dt, view, 0, tp, camx, camz, ja, jb, flare & 0xffff, chaff & 0xffff, psp, detail, weather))
    tier, year = rnd.randint(0, 5), rnd.randint(0, 2)
    xs = sorted([rnd.randint(0, 0x4400000) for _ in range(2)])
    zs = sorted([rnd.randint(0, 0x4400000) for _ in range(2)])
    if rnd.random() < 0.5: xs, zs = [0, 0x4400000], [0, 0x4400000]
    nf = rnd.randint(1, min(5, sc.n))
    fr = [1] + rnd.sample(range(2, sc.n + 1), nf - 1) if sc.n > 1 else [1]
    fr = (fr + [0] * 5)[:5]
    slots = [rnd.randint(1, sc.n) for _ in range(5)]
    L.shim_mission(I32(tier, year, xs[0], xs[1], zs[0], zs[1], nf, *fr, *slots))
    sc.dbg = 'tier %d year %d nf %d fr %s slots %s bounds %s %s' % (tier, year, nf, fr, slots, xs, zs)
    alert = rnd.randint(0, 255)
    dp = bytes(rnd.randint(0, 255) for _ in range(3))
    do = bytes(rnd.randint(0, 255) for _ in range(3))
    e35f = rnd.random() < 0.9
    L.shim_globals(alert, dp, do, e35f)
    seed = rnd.randint(1, 0xffff)
    L.shim_seed(seed)
    lock = [rnd.choice([0, 0, 1]) for _ in range(4)]
    illum = [rnd.choice([0, 0, 1]) for _ in range(4)]
    L.shim_threats(I32(*lock), I32(*illum))
    # emulator
    E.u.mem_write(DSEG * 16 + 0xe340, bytes(0x80))  # the C side starts with a clear working copy too
    E.w(DSEG, 0xe67f, 'I', clk)
    E.w(DSEG, 0xe67d, 'H', sec)
    E.w(DSEG, 0xe67b, 'H', dt)
    E.w(DSEG, 0xd970, 'H', view)
    E.w(DSEG, 0x0118, 'H', 0)
    E.w(DSEG, 0x011a, 'H', off_of(tp) if tp else 0)
    E.w(DSEG, 0xde46, 'i', camx)
    E.w(DSEG, 0xde4e, 'i', camz)
    E.w(DSEG, 0xe5f9, 'BB', ja, jb)
    E.w(DSEG, 0xe623, 'H', flare & 0xffff)
    E.w(DSEG, 0xe629, 'H', chaff & 0xffff)
    E.w(DSEG, 0xe666, 'BBBB', detail, tier, year, weather)
    E.w(DSEG, 0xe61f, 'i', xs[0]); E.w(DSEG, 0xe625, 'i', xs[1])
    E.w(DSEG, 0xe62b, 'i', zs[0]); E.w(DSEG, 0xe633, 'i', zs[1])
    E.w(DSEG, 0xe35d, 'H', nf)
    for k in range(5):
        E.w(DSEG, 0xe353 + 2 * k, 'H', off_of(fr[k]) + 0x18 if fr[k] else 0)
        E.w(DSEG, 0xe3c6 + 2 * k, 'H', off_of(slots[k]))
    E.w(DSEG, 0xe66a, 'B', alert)
    E.w(DSEG, 0xe650, 'BBBB', dp[1], dp[0], dp[2], dp[0])
    E.w(DSEG, 0xe655, 'BBBB', do[1], do[0], do[2], do[0])
    E.w(DSEG, 0xe35f, 'B', e35f)
    E.w(DSEG, 0x0e4f, 'B', 1)
    E.w(DSEG, 0x0796, 'H', seed)
    E.w(DSEG, 0xb4c8, 'H', 0)
    E.w(DSEG, 0xe7f8, 'B', 0)
    for k in range(4):
        E.w(DSEG, 0xe66b + 2 * k, 'h', lock[k])
        E.w(DSEG, 0xe64c + k, 'B', illum[k])
        E.w(DSEG, 0xe673 + 2 * k, 'h', 0)
    E.w(DSEG, 0xde60, 'H', 0xf100)
    E.w(DSEG, 0xf100, 'H', 0xe2)
    E.log = []
    L.shim_clear_log()


PTR_FIELDS = {0xe37a, 0xe38c}
DEBUG = -1


def compare_ds(L, E, sc, label, verbose):
    """working copy DS:e347..e352 and e360..e3a2, pointer fields mapped"""
    c = bytes(L.shim_ds()[0:0x80])
    e = E.rd(DSEG, 0xe340, 0x80)
    bad = []
    def cw(a): return c[a - 0xe340] | c[a - 0xe340 + 1] << 8
    def ew(a): return e[a - 0xe340] | e[a - 0xe340 + 1] << 8
    st = c[0xe384 - 0xe340]
    skip = set()
    for a in sorted(PTR_FIELDS):
        cv, ev = cw(a), ew(a)
        if not ((cv == 0 and ev == 0) or (cv and ev == off_of(cv))):
            bad.append('%04x C %04x emu %04x' % (a, cv, ev))
        skip |= {a, a + 1}
    # script segment
    cv, ev = cw(0xe38e), ew(0xe38e)
    if not ((cv == 0 and ev == 0) or (cv and ev == SCRSEG + (cv - 1) * 0x20)):
        bad.append('e38e C %04x emu %04x' % (cv, ev))
    skip |= {0xe38e, 0xe38f}
    cv, ev = cw(0xe398), ew(0xe398)
    if cv != ev and 0 < cv <= sc.n and ev in (off_of(cv), off_of(cv) + 0x18):
        skip |= {0xe398, 0xe399}
    skip |= {0xe364, 0xe365, 0xe37e, 0xe37f}  # list links
    for a in list(range(0xe347, 0xe353)) + list(range(0xe360, 0xe3a3)):
        if a in skip: continue
        if c[a - 0xe340] != e[a - 0xe340]:
            bad.append('%04x C %02x emu %02x' % (a, c[a - 0xe340], e[a - 0xe340]))
    for name, ca, ea in (('dt', L.shim_dt(), E.r(DSEG, 0xb462, 'H')[0]), ('delay', L.shim_delay(), E.r(DSEG, 0xb464, 'H')[0]),
                         ('seed', L.shim_get_seed(), E.r(DSEG, 0x0796, 'H')[0]),
                         ('alertness', L.shim_alertness(), E.r(DSEG, 0xe66a, 'B')[0])):
        if (ca & 0xffff) != (ea & 0xffff):
            bad.append('%s C %04x emu %04x' % (name, ca & 0xffff, ea & 0xffff))
    t = (ctypes.c_int32 * 8)()
    L.shim_get_threats(t)
    et = list(E.r(DSEG, 0xe66b, '4h')) + list(E.r(DSEG, 0xe64c, '4B'))
    if list(t) != et:
        bad.append('threats C %s emu %s' % (list(t), et))
    # calls
    cl = []
    v = (ctypes.c_int32 * 10)()
    for k in range(L.shim_nlog()):
        L.shim_log(k, v)
        kind = v[0]
        nargs = {1: 9, 2: 6, 3: 4, 4: 2, 5: 1, 6: 1, 7: 1, 8: 1}[kind]
        cl.append(tuple([kind] + [v[1 + j] for j in range(nargs)]))
    el = [tuple(s32(x) if isinstance(x, int) else x for x in r) for r in E.log]
    cl = [tuple(s32(x) for x in r) for r in cl]
    if cl != el:
        bad.append('calls C %s emu %s' % (cl, el))
    # other objects: flags and brain targets
    for i in range(1, sc.n + 1):
        ov = (ctypes.c_int32 * 8)()
        L.shim_get_obj(i, ov)
        eo = E.r(OBJSEG, off_of(i), 'HHHiiihhh')
        if (ov[1] & 0xffff) != eo[1]:
            bad.append('obj %d flags C %04x emu %04x' % (i, ov[1] & 0xffff, eo[1]))
        cb = bytes(L.shim_get_brain(i)[0:0x2b])
        eb = E.rd(OBJSEG, off_of(i) + 0x18, 0x2b)
        ct, et2 = struct.unpack_from('<H', cb, 0x14)[0], struct.unpack_from('<H', eb, 0x14)[0]
        if not ((ct == 0 and et2 == 0) or (ct and et2 == off_of(ct))):
            bad.append('brain %d target C %04x emu %04x' % (i, ct, et2))
    if bad and verbose:
        print(label, '\n   ' + '\n   '.join(bad[:12]))
    return bad


def aim(L, rnd, sc, actor):
    """a firing geometry: armed, locked (or tracking), the target in range and in front"""
    c = sc.cls[actor]
    sel = rnd.choice([0, 0, 1])
    d = ds16(c + 0xc + 2 * sel)
    if not d: return
    b, o = sc.brain[actor], sc.obj[actor]
    t = rnd.choice([1, 1, rnd.randint(1, sc.n)])
    if t == actor: t = 1
    rng = ds16(d + 0x22) << 8 or 0x10000
    dist = rnd.randint(0x100, int(rng * 1.1))
    ang = rnd.randint(0, 2879)
    import math
    to = sc.obj[t]
    to['x'] = o['x'] + int(dist * math.sin(ang * math.pi / 1440))
    to['z'] = o['z'] + int(dist * math.cos(ang * math.pi / 1440))
    to['y'] = o['y'] + rnd.randint(0, 0x80000)
    to['flags'] |= 1
    o['yaw'] = L.shim_bearing(o['x'], o['z'], to['x'], to['z']) + rnd.randint(-40, 40)
    o['yaw'] %= 2880
    f = [o['x'], o['y'], o['z']]
    o['pitch'] = L.shim_pitch(I32(*f), I32(to['x'], to['y'], to['z'])) % 2880
    b[0xd] = rnd.choice([1, 2, 2, 3])
    b[0x10] = sel
    b[0x11] = rnd.randint(1, 4)
    struct.pack_into('<H', b, 0x14, t)
    struct.pack_into('<HH', b, 0x16, 0, 0xffff)
    b[5] = (b[5] & ~0x40) | 0x10


def run_think(L, E, n, rnd, verbose):
    nbad = 0
    states = [0] * 0x17
    kinds, eng = {}, [0, 0, 0, 0]
    for k in range(n):
        sc = Scene(rnd, rnd.randint(2, 7)).build()
        actor = rnd.randint(2, sc.n) if rnd.random() < 0.95 else 1
        if actor > 1 and rnd.random() < 0.35:
            aim(L, rnd, sc, actor)
        sc.to_c(L)
        sc.to_emu(E)
        set_env(L, E, rnd, sc)
        st = sc.brain[actor][0xc]
        states[st] += 1
        # last think time
        last = (sc.clk - rnd.choice([1, 6, 30, 256, 1500])) & 0xffff
        struct.pack_into('<H', sc.brain[actor], 8, last)
        struct.pack_into('<H', sc.brain[actor], 0x12, (sc.sec + rnd.randint(-3, 1)) & 0xffff)
        L.shim_brain(actor, bytes(sc.brain[actor]))
        E.u.mem_write(OBJSEG * 16 + off_of(actor) + 0x18, bytes(sc.brain_to_emu(sc.brain[actor])))
        boff = off_of(actor) + 0x18
        E.trace = [] if k == DEBUG else None
        try:
            E.call_near(0x219e, [boff])
            E.call_near(0x472a)
        except RuntimeError as ex:
            print('trial %d: emulator %s (state %d)' % (k, ex, st))
            nbad += 1
            continue
        L.shim_load(actor)
        L.shim_think()
        bad = compare_ds(L, E, sc, 'trial %d actor %d class %04x state %02x' % (k, actor, sc.cls[actor], st), verbose)
        for r in E.log: kinds[r[0]] = kinds.get(r[0], 0) + 1
        eng[E.rd(DSEG, 0xe385, 1)[0] & 3] += 1
        if bad:
            nbad += 1
        if k == DEBUG:
            print('emu rand calls:', E.trace)
            print(sc.dbg)
            print('brain', bytes(sc.brain[actor]).hex(), 'obj', sc.obj[actor])
            for i in range(1, sc.n + 1): print('  obj', i, hex(sc.cls[i]), sc.obj[i], bytes(sc.brain[i]).hex())
    print('think: %d trials, %d mismatches; states %s' % (n, nbad, states))
    print('  calls (1 launch 2 explosion 3 smoke 4 crater 5 kill 6 message 7 sound 8 sfx): %s; engagement phases after: %s' % (sorted(kinds.items()), eng))
    return nbad


def brain_eq(sc, cb, eb):
    """C brain vs emulator brain under the id/offset mapping; returns a list of differing offsets"""
    bad = []
    n = 0x16 if cb[5] & 0x20 else 0x2b
    def cw(o): return cb[o] | cb[o + 1] << 8
    def ew(o): return eb[o] | eb[o + 1] << 8
    skip = set()
    for o, add in ((2, 0), (6, 0x18), (0x14, 0)):
        c, e = cw(o), ew(o)
        if not ((c == 0 and e == 0) or (c and e == off_of(c) + add)): bad.append(o)
        skip |= {o, o + 1}
    if n > 0x16:
        c, e = cw(0x16), ew(0x16)
        if not ((c == 0 and e == 0) or (c and e == SCRSEG + (c - 1) * 0x20)): bad.append(0x16)
        skip |= {0x16, 0x17}
        c, e = cw(0x20), ew(0x20)
        if c != e and 0 < c <= sc.n and e in (off_of(c), off_of(c) + 0x18): skip |= {0x20, 0x21}
    for o in range(n):
        if o not in skip and cb[o] != eb[o]: bad.append(o)
    return bad


def run_sched(L, E, n, rnd, verbose):
    """whole scenes through ai_scheduler_tick, player_detection_update and enemy_intercept_dispatch"""
    nbad = 0
    frames = 0
    for k in range(n):
        sc = Scene(rnd, rnd.randint(3, 8)).build()
        for i in range(2, sc.n + 1):
            if rnd.random() < 0.3: aim(L, rnd, sc, i)
        sc.to_c(L)
        set_env(L, E, rnd, sc)
        # airfields (0..2)
        naf = rnd.choice([0, 1, 2])
        afs = []
        for a in range(naf):
            o = sc.obj[rnd.randint(1, sc.n)]
            afs.append((rnd.randint(2, sc.n), o['x'] + rnd.randint(-0x400000, 0x400000), 0, o['z'] + rnd.randint(-0x400000, 0x400000)))
        flat = [v for r in afs for v in r]
        first = L.shim_airfields(naf, I32(*flat)) if naf else L.shim_airfields(0, I32(0))
        L.shim_get_brain.restype = ctypes.POINTER(ctypes.c_uint8)
        L.shim_script_bytes.restype = ctypes.POINTER(ctypes.c_uint8)
        for a in range(7):
            idx = first + a
            ln = L.shim_script_len(idx)
            sc.scripts.append(bytes(L.shim_script_bytes(idx)[0:ln]))
        # wake list: all brains but the player's, sorted by wake
        wake = {}
        for i in range(2, sc.n + 1):
            wake[i] = (sc.sec + rnd.randint(-3, 4)) & 0xffff
        order = sorted(wake, key=lambda i: wake[i])
        for j, i in enumerate(order):
            b = sc.brain[i]
            struct.pack_into('<HH', b, 6, order[j + 1] if j + 1 < len(order) else 0, wake[i])
            struct.pack_into('<H', b, 8, (sc.clk - rnd.randint(1, 600)) & 0xffff)
            L.shim_brain(i, bytes(b))
        L.shim_set_wake_list(order[0])
        if k == DEBUG:
            print('order', [(i, wake[i], sc.brain[i][0xc], struct.unpack_from('<H', sc.brain[i], 0x20)[0]) for i in order])
        sc.to_emu(E)
        E.w(DSEG, 0xe345, 'H', off_of(order[0]) + 0x18)
        E.w(DSEG, 0xb4c8, 'H', naf)
        for a, (ob, x, y, z) in enumerate(afs):
            E.w(DSEG, 0xe468 + 0x31 * a, 'Hiii', off_of(ob), x, y, z)
            E.w(DSEG, 0xe468 + 0x31 * a + 0x2f, 'H', SCRSEG + (first + a - 1) * 0x20)
        for a in range(7):
            E.u.mem_write((SCRSEG + (first + a - 1) * 0x20) * 16, sc.scripts[first + a - 1])
        alert, tracked = rnd.random() < 0.6, rnd.random() < 0.5
        last = [sc.obj[1]['x'], sc.obj[1]['y'], sc.obj[1]['z']]
        L.shim_detection(alert, tracked, I32(*last), 0, 0)
        L.shim_set_player_detected(0)
        E.w(DSEG, 0xe64b, 'B', alert); E.w(DSEG, 0xe654, 'B', tracked)
        E.w(DSEG, 0xe659, 'iii', *last)
        E.w(DSEG, 0xb6be, 'H', 0); E.w(DSEG, 0xb6b4, 'H', 0); E.w(DSEG, 0xe60a, 'B', 0)
        clk, sec = sc.clk, sc.sec
        failed = False
        for f in range(rnd.randint(5, 60)):
            dt = rnd.randint(4, 40)
            clk += dt
            sec = clk >> 8
            env = (ctypes.c_int32 * 15)()
            E.w(DSEG, 0xe67f, 'I', clk); E.w(DSEG, 0xe67d, 'H', sec); E.w(DSEG, 0xe67b, 'H', dt)
            L.shim_env_clock(clk, sec, dt)
            # the player moves a bit
            p = sc.obj[1]
            p['x'] += rnd.randint(-0x8000, 0x8000); p['z'] += rnd.randint(-0x8000, 0x8000)
            L.shim_obj_pos(1, p['x'], p['y'], p['z'])
            E.w(OBJSEG, off_of(1) + 6, 'iii', p['x'], p['y'], p['z'])
            E.log = []
            L.shim_clear_log()
            E.trace = [] if k == DEBUG and os.environ.get('AITRACE') else None
            E.thinks = []
            L.shim_trace.restype = ctypes.c_char_p
            L.shim_trace(1)
            try:
                E.call_near(0x4634)
                E.call_far(0x1068, 0xa13f)
                E.call_far(0x1068, 0xa360)
            except RuntimeError as ex:
                print('scene %d frame %d: emulator %s' % (k, f, ex))
                failed = True
                break
            L.shim_tick()
            L.shim_detect()
            L.shim_intercept()
            frames += 1
            bad = []
            if E.respawn:  # the original copies a stack template to brain +0x1e/+0x2a: take its bytes
                E.respawn = False
                for i in range(1, sc.n + 1):
                    cb = bytearray(L.shim_get_brain(i)[0:0x2b])
                    eb = E.rd(OBJSEG, off_of(i) + 0x18, 0x2b)
                    cb[0x1e], cb[0x2a] = eb[0x1e], eb[0x2a]
                    L.shim_brain(i, bytes(cb))
            ew_ = E.r(DSEG, 0xe345, 'H')[0]
            cwl = L.shim_wake_list()
            if not ((cwl == 0 and ew_ == 0) or (cwl and ew_ == off_of(cwl) + 0x18)):
                bad.append('wake list C %d emu %04x' % (cwl, ew_))
            for i in range(1, sc.n + 1):
                cb = bytes(L.shim_get_brain(i)[0:0x2b])
                eb = E.rd(OBJSEG, off_of(i) + 0x18, 0x2b)
                d = brain_eq(sc, cb, eb)
                if d: bad.append('brain %d at %s: C %s emu %s' % (i, ['%02x' % x for x in d[:8]], cb.hex(), eb.hex()))
                ov = (ctypes.c_int32 * 8)()
                L.shim_get_obj(i, ov)
                eo = E.r(OBJSEG, off_of(i), 'HHHiiihhh')
                cvals = [ov[0] & 0xffff, ov[1] & 0xffff, ov[2], ov[3], ov[4], s16(ov[5]), s16(ov[6]), s16(ov[7])]
                evals = [eo[0], eo[1], eo[3], eo[4], eo[5], eo[6], eo[7], eo[8]]
                if cvals != evals: bad.append('obj %d C %s emu %s' % (i, cvals, evals))
            for name, ca, ea in (('seed', L.shim_get_seed(), E.r(DSEG, 0x0796, 'H')[0]),
                                 ('detected', L.shim_player_detected(), E.r(DSEG, 0xe60a, 'B')[0]),
                                 ('alertness', L.shim_alertness(), E.r(DSEG, 0xe66a, 'B')[0])):
                if (ca & 0xffff) != ea: bad.append('%s C %x emu %x' % (name, ca, ea))
            ct = L.shim_trace(1).decode().split()
            if k == DEBUG or (verbose and E.thinks != ct):
                print('frame', f, 'emu thinks', E.thinks, 'C', ct)
                if E.trace: print('   trace', ' '.join(E.trace))
            if bad:
                if verbose: print('scene %d frame %d (n %d):\n   ' % (k, f, sc.n) + '\n   '.join(bad[:8]))
                if k == DEBUG:
                    for i in range(1, sc.n + 1): print('  obj', i, hex(sc.cls[i]), bytes(sc.brain[i]).hex())
                failed = True
                break
        nbad += failed
    print('sched: %d scenes, %d frames, %d mismatching scenes (%d intercept spawns)' % (n, frames, nbad, getattr(E, 'spawns', 0)))
    return nbad


def main():
    args = sys.argv[1:]
    what = args.pop(0) if args and not args[0].startswith('-') else 'all'
    n, seed, verbose = 300, 1, False
    while args:
        a = args.pop(0)
        if a == '-n': n = int(args.pop(0))
        elif a == '-s': seed = int(args.pop(0))
        elif a == '-v': verbose = True
        elif a == '-t':
            global DEBUG
            DEBUG = int(args.pop(0))
    L = load_lib()
    E = Emu()
    rnd = random.Random(seed)
    bad = 0
    if what in ('all', 'math'): bad += run_math(L, E, n, rnd)
    if what in ('all', 'think'): bad += run_think(L, E, n, rnd, verbose or what == 'think')
    if what in ('all', 'sched'): bad += run_sched(L, E, max(1, n // 10), rnd, verbose or what == 'sched')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
