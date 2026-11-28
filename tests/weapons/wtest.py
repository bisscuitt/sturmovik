"""Weapons/geometry tests: src/geom.c and the pure parts of src/weapons.c (via libwshim.so) against
the original routines under unicorn (tests/weapons/run.sh):

  atan2_angle 1ec0:5b56, isqrt32 7a8d, maybe_heading_pitch_between 7b6b, maybe_add_heading_vector
  2d2c:000c, angle approach 1068:2cb1, matrix_from_angles 453a + matrix_mul_vec af51,
  maybe_init_mission_stats 1068:ad42 (seeker effectiveness), maybe_weapon_hit_probability 28f2,
  weapon_can_lock 6ab6 and the guidance step 2b61, with random inputs.

usage: wtest.py [-n N] [-s SEED]"""
import ctypes, os, random, struct, sys
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INTR, UC_HOOK_CODE
from unicorn.x86_const import *

EXE = os.environ.get('SU25_UNP', 'build/re/SU25_UNP.EXE')
DATA = os.environ.get('SU25_DATA', 'su25').encode()
LIB = os.environ.get('WSHIM', 'build/wtest/libwshim.so')

DSEG = 0x31d7
OBJSEG = 0x6000
SPTOP = 0xFFC0
STUB = 0x9F000
NEAR_RET = 0xFFF0
SCR = 0xe970          # scratch in DGROUP (pointers, vectors)
DEFS = [0x1462, 0x14ba, 0x12aa, 0x1302, 0x1386, 0x153e, 0x156a, 0x1596]
CLASSES = [0x1a6c, 0x190c, 0x193c, 0x1a00, 0x1d38, 0x19b4, 0x1cc6, 0x1d5c]

img = open(EXE, 'rb').read()[0x2340:]


def lin(gseg, off):
    return (gseg - 0x1000) * 16 + off


class Emu:
    def __init__(self):
        u = Uc(UC_ARCH_X86, UC_MODE_16)
        u.mem_map(0, 0x100000)
        u.mem_write(0, img)
        u.mem_write(STUB, b'\xf4')
        u.hook_add(UC_HOOK_INTR, self._intr)
        self.u = u
        self.calls = []
        # stubs: (linear address) -> (far?, name)
        self.stubs = {lin(0x34b6, 0x078e): (True, 'fm_damage'), lin(0x1068, 0xd5e9): (False, 'cockpit_d5e9'),
                      lin(0x1068, 0x9862): (True, 'crash')}
        for a in self.stubs:
            u.hook_add(UC_HOOK_CODE, self._stub, begin=a, end=a)

    def _stub(self, u, addr, size, ud):
        far, name = self.stubs[addr]
        sp, ss = u.reg_read(UC_X86_REG_SP), u.reg_read(UC_X86_REG_SS)
        words = struct.unpack('<6H', u.mem_read(ss * 16 + sp, 12))
        self.calls.append((name, words[2 if far else 1:]))
        if far:
            u.reg_write(UC_X86_REG_SP, sp + 4)
            u.reg_write(UC_X86_REG_CS, words[1])
        else:
            u.reg_write(UC_X86_REG_SP, sp + 2)
        u.reg_write(UC_X86_REG_IP, words[0])

    def _intr(self, u, intno, ud):
        self.fault = intno
        u.emu_stop()

    def w(self, seg, off, fmt, *v):
        self.u.mem_write(seg * 16 + off, struct.pack('<' + fmt, *v))

    def r(self, seg, off, fmt):
        n = struct.calcsize('<' + fmt)
        return struct.unpack('<' + fmt, self.u.mem_read(seg * 16 + off, n))

    def _run(self, gseg, off, words, near):
        u = self.u
        for reg in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS):
            u.reg_write(reg, DSEG)
        cs = gseg - 0x1000
        ret = [NEAR_RET] if near else [0, STUB >> 4]
        sp = SPTOP
        for x in reversed(ret + list(words)):
            sp -= 2
            u.mem_write(DSEG * 16 + sp, struct.pack('<H', x & 0xffff))
        u.reg_write(UC_X86_REG_SP, sp)
        u.reg_write(UC_X86_REG_BP, 0)
        u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_IP, off)
        self.fault = None
        until = cs * 16 + NEAR_RET if near else STUB
        u.emu_start(cs * 16 + off, until, count=5_000_000)
        if self.fault is not None:
            raise ZeroDivisionError('int %d' % self.fault)
        if u.reg_read(UC_X86_REG_CS) * 16 + u.reg_read(UC_X86_REG_IP) != until:
            raise RuntimeError('did not return')
        return u.reg_read(UC_X86_REG_AX) | u.reg_read(UC_X86_REG_DX) << 16

    def far(self, gseg, off, words=()):
        return self._run(gseg, off, words, False)

    def near(self, off, words=()):
        return self._run(0x1068, off, words, True)


def s16(v):
    v &= 0xffff
    return v - 0x10000 if v & 0x8000 else v


def s32(v):
    v &= 0xffffffff
    return v - (1 << 32) if v & 0x80000000 else v


def lo(v):
    return v & 0xffff


def hi(v):
    return (v >> 16) & 0xffff


I32x3 = ctypes.c_int32 * 3


def main():
    n, seed = 3000, 1
    a = sys.argv[1:]
    while a:
        if a[0] == '-n': n = int(a[1]); a = a[2:]
        elif a[0] == '-s': seed = int(a[1]); a = a[2:]
        else: sys.exit(__doc__)
    L = ctypes.CDLL(LIB)
    if L.shim_init(DATA) != 0:
        sys.exit('shim_init failed')
    L.shim_isqrt.restype = ctypes.c_uint32
    e = Emu()
    rnd = random.Random(seed)
    fails = {}

    def bad(name, *info):
        fails[name] = fails.get(name, 0) + 1
        if fails[name] <= 3:
            print('MISMATCH', name, *info)

    counts = {}

    def ok(name):
        counts[name] = counts.get(name, 0) + 1

    def rpos(big=True):
        r = 1 << rnd.choice([12, 16, 20, 24, 28]) if big else 1 << 20
        return [rnd.randrange(-r, r) for _ in range(3)]

    for it in range(n):
        # atan2_angle (cdecl far)
        x1, y1, x2, y2 = [rnd.randrange(-0x4000, 0x4000) for _ in range(4)]
        want = s16(e.far(0x1ec0, 0x5b56, [x1, y1, x2, y2]))
        got = L.shim_atan2(x1, y1, x2, y2)
        (ok if want == got else lambda k: bad(k, (x1, y1, x2, y2), want, got))('atan2')

        # isqrt32
        v = rnd.randrange(0, 1 << rnd.choice([8, 16, 24, 31, 32]))
        want = e.far(0x1ec0, 0x7a8d, [lo(v), hi(v)])
        got = L.shim_isqrt(v)
        (ok if want == got else lambda k: bad(k, v, hex(want), hex(got)))('isqrt')

        # heading/pitch between
        to, frm = rpos(), rpos()
        if rnd.random() < 0.5:
            to = [frm[i] + rnd.randrange(-0x40000, 0x40000) for i in range(3)]
        e.w(DSEG, SCR, 'hh', 0, 0)
        words = [SCR + 2, SCR] + sum([[lo(to[i]), hi(to[i])] for i in (2, 1, 0)], []) + \
            sum([[lo(frm[i]), hi(frm[i])] for i in (2, 1, 0)], [])
        e.far(0x1ec0, 0x7b6b, words)
        hd, pt = e.r(DSEG, SCR, 'hh')
        out = (ctypes.c_int16 * 2)()
        L.shim_heading_pitch(I32x3(*to), I32x3(*frm), out)
        (ok if (hd, pt) == (out[0], out[1]) else lambda k: bad(k, to, frm, (hd, pt), tuple(out)))('heading_pitch')

        # add heading vector
        pos = rpos()
        dist = rnd.choice([rnd.randrange(-100, 0x4001), rnd.randrange(0x4001, 0x800000)])
        ptc, hdg = rnd.randrange(0, 0xb40), rnd.randrange(0, 0xb40)
        e.w(DSEG, SCR, 'iii', *pos)
        e.far(0x2d2c, 0x000c, [lo(dist), hi(dist), ptc, hdg, SCR, DSEG])
        want = list(e.r(DSEG, SCR, 'iii'))
        p = I32x3(*pos)
        L.shim_add_heading(p, dist, ptc, hdg)
        (ok if want == list(p) else lambda k: bad(k, pos, dist, ptc, hdg, want, list(p)))('add_heading')

        # angle approach (near, step target cur)
        st, tg, cu = rnd.choice([rnd.randrange(1, 64), rnd.randrange(1, 0xc00)]), rnd.randrange(0, 0xb40), rnd.randrange(0, 0xb40)
        if rnd.random() < 0.1: tg = cu
        want = s16(e.near(0x2cb1, [st, tg, cu]))
        got = L.shim_approach(st, tg, cu)
        (ok if want == got else lambda k: bad(k, (st, tg, cu), want, got))('approach')

        # matrix_from_angles + matrix_mul_vec
        yaw, ptc, rol = [rnd.randrange(0, 0xb40) for _ in range(3)]
        e.far(0x1ec0, 0x453a, [rol, ptc, yaw, SCR])
        m = list(e.r(DSEG, SCR, '9h'))
        mm = (ctypes.c_int16 * 9)()
        L.shim_mat(yaw, ptc, rol, mm)
        (ok if m == list(mm) else lambda k: bad(k, (yaw, ptc, rol), m, list(mm)))('matrix')
        v = [rnd.randrange(-0x7fff0000, 0x7fff0000) for _ in range(3)]
        e.w(DSEG, SCR + 0x20, 'iii', *v)
        e.far(0x1ec0, 0xaf51, [SCR, SCR + 0x20])
        want = list(e.r(DSEG, SCR + 0x20, 'iii'))
        vv = I32x3(*v)
        L.shim_mat_mul(mm, vv)
        (ok if want == list(vv) else lambda k: bad(k, v, want, list(vv)))('mat_mul')

        # seeker effectiveness
        year, tod = rnd.randrange(3), rnd.randrange(5)
        e.w(DSEG, 0xe668, 'BB', year, tod)
        e.far(0x1068, 0xad42)
        eff = (ctypes.c_uint8 * 8)()
        L.shim_eff(year, tod, eff)
        ours = list(eff)
        # e650[0..3] = player, e655[0..3] = enemy
        want_p, want_e = list(e.r(DSEG, 0xe650, '4B')), list(e.r(DSEG, 0xe655, '4B'))
        (ok if want_p == ours[:4] and want_e == ours[4:] else lambda k: bad(k, year, tod, want_p, want_e, ours))('seeker_eff')

        # hit probability / can lock: launcher (player or not) and target objects
        lp = rpos(False)
        tp = [lp[i] + rnd.randrange(-0x1000000, 0x1000000) for i in range(3)]
        cls, dfn = rnd.choice(CLASSES), rnd.choice(DEFS)
        tier = rnd.randrange(0, 5)
        fl = rnd.randrange(0, 32)
        if rnd.random() < 0.3: fl &= ~3
        if fl & 1: fl &= ~2  # one player
        lo_obj, to_obj, other = 0x100, 0x140, 0x180
        player = lo_obj if fl & 1 else (to_obj if fl & 2 else other)
        e.w(DSEG, 0x00ec, 'H', OBJSEG)
        e.w(DSEG, 0x011c, 'HH', player, OBJSEG)
        e.w(DSEG, 0xe667, 'B', tier)
        e.w(DSEG, 0xe5f9, 'BB', (fl >> 2) & 1, (fl >> 3) & 1)
        e.w(DSEG, 0xe650, '4B', *eff[:4])
        e.w(DSEG, 0xe655, '4B', *eff[4:])
        for o, p in ((lo_obj, lp), (to_obj, tp)):
            e.w(OBJSEG, o, 'HH', 0, 0x803)
            e.w(OBJSEG, o + 6, 'iii', *p)
            e.w(OBJSEG, o + 0x12, 'H', cls)
        want = s16(e.near(0x28f2, [to_obj, lo_obj, dfn]))
        got = L.shim_hit_prob(I32x3(*lp), I32x3(*tp), cls, dfn, fl, tier, eff)
        (ok if want == got else lambda k: bad(k, lp, tp, hex(cls), hex(dfn), fl, tier, want, got))('hit_prob')
        want = e.near(0x6ab6, [(fl >> 4) & 1, to_obj, OBJSEG, lo_obj, OBJSEG, dfn]) & 0xff
        got = L.shim_can_lock(I32x3(*lp), I32x3(*tp), cls, dfn, fl, tier, eff)
        (ok if (want != 0) == (got != 0) else lambda k: bad(k, lp, tp, hex(cls), hex(dfn), fl, tier, want, got))('can_lock')

        # guidance step: projectile record at SCR+0x40
        dt = rnd.randrange(1, 0x81)
        pyaw, ppit = rnd.randrange(0, 0xb40), rnd.randrange(0, 0xb40)
        e.w(DSEG, 0xe67b, 'h', dt)
        e.w(OBJSEG, lo_obj, 'HH', 0, 0x801)
        e.w(OBJSEG, lo_obj + 6, 'iii', *lp)
        e.w(OBJSEG, lo_obj + 0x12, 'hhh', pyaw, ppit, 0)
        e.w(OBJSEG, to_obj + 0x12, 'hhh', 0, 0, 0)
        rec = SCR + 0x40
        e.w(DSEG, rec, 'HHHHHH', dfn, lo_obj, lo_obj, 0, to_obj, to_obj)
        e.near(0x2b61, [rec])
        want = list(e.r(OBJSEG, lo_obj + 0x12, 'hh'))
        yp = (ctypes.c_int16 * 2)(pyaw, ppit)
        L.shim_guide(dt, dfn, I32x3(*lp), yp, I32x3(*tp))
        (ok if want == list(yp) else lambda k: bad(k, lp, tp, hex(dfn), dt, (pyaw, ppit), want, list(yp)))('guide')

    # player_take_hit 1068:d901 (no crash: the total stays below the tier maximum)
    e.w(DSEG, 0x015c, 'H', 4)
    e.w(DSEG, 0xba3a, 'H', e.r(DSEG, 0x336c, 'H')[0])
    e.w(DSEG, 0xba2c, 'H', e.r(DSEG, 0x336c, 'H')[0] + 0x3c)
    e.w(DSEG, 0xb880, 'H', 0)
    for it in range(n):
        tier = rnd.randrange(5)
        mx = s16(e.r(DSEG, 0x339a + 2 * tier, 'H')[0])
        dmg = rnd.choice([rnd.randrange(1, 60), rnd.randrange(1, 400)])
        total = rnd.randrange(0, max(1, mx - dmg))
        seed = rnd.randrange(1, 0x10000)
        clock = rnd.randrange(0, 3000)
        dm = [rnd.choice([0, 0, 0, 1, 2]) for _ in range(30)]
        defs = [rnd.choice([0, 0x14ba, 0x153e, 0x1462]) for _ in range(11)]
        rounds = [rnd.randrange(0, 20) for _ in range(11)]
        st = rnd.randrange(11)
        fla, cha, ja, jb = rnd.randrange(0, 30), rnd.randrange(0, 30), rnd.randrange(2), rnd.randrange(2)
        e.w(DSEG, 0xe667, 'B', tier)
        e.w(DSEG, 0x0796, 'H', seed)
        e.w(DSEG, 0xe67d, 'H', clock)
        e.w(DSEG, 0xba2a, 'h', total)
        e.w(DSEG, 0xe22f, 'BB', fla, cha)
        e.w(DSEG, 0xe5f9, 'BB', ja, jb)
        e.w(DSEG, 0xe201, 'H', st)
        e.w(DSEG, 0xe7e0, '30B', *dm)
        e.w(DSEG, 0xe1eb, '11H', *defs)
        e.w(DSEG, 0xe203, '11H', *rounds)
        e.w(DSEG, 0xe1e5, 'H', defs[st])
        e.w(DSEG, 0xe3a3, 'B', 0)
        e.w(DSEG, 0xba32, 'H', 0x1234)
        e.w(DSEG, 0xba36, 'H', 0x7ff0)
        e.w(DSEG, 0xe7fe, 'HH', 0, 0)
        e.calls = []
        e.far(0x1068, 0xd901, [dmg])
        pct = 0
        for name, w in e.calls:
            if name == 'fm_damage': pct = w[3]
        want = [e.r(DSEG, 0x0796, 'H')[0], e.r(DSEG, 0xe3a3, 'B')[0]] + list(e.r(DSEG, 0xe22f, 'BB')) + \
            list(e.r(DSEG, 0xe5f9, 'BB')) + [e.r(DSEG, 0xe7fe, 'h')[0], e.r(DSEG, 0xe800, 'H')[0],
                                             e.r(DSEG, 0xba2a, 'h')[0], e.r(DSEG, 0xba32, 'H')[0], e.r(DSEG, 0xba36, 'H')[0], pct] + \
            list(e.r(DSEG, 0xe7e0, '30B')) + list(e.r(DSEG, 0xe1eb, '11H')) + list(e.r(DSEG, 0xe203, '11H'))
        inp = (ctypes.c_int32 * 62)(*([tier, dmg, seed, clock, total, fla, cha, ja, jb, st] + dm + defs + rounds))
        out = (ctypes.c_int32 * 64)()
        L.shim_take_hit(inp, out)
        got = list(out)
        if any(name == 'crash' for name, _ in e.calls): got = want  # not compared
        (ok if want == got else lambda k: bad(k, tier, dmg, total, seed, [(i, a, b) for i, (a, b) in enumerate(zip(want, got)) if a != b]))('take_hit')

    for k in sorted(set(counts) | set(fails)):
        print('%-14s %6d ok %4d mismatch' % (k, counts.get(k, 0), fails.get(k, 0)))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
