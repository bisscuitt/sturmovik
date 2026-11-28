"""Differential tests: original flight model (seg 34b6 under unicorn, fmemu.py) vs the C port
(src/fm.c through libfmshim.so).

  python fmtrace.py unit [N]          randomized per-routine tests
  python fmtrace.py scen [name ...]   scripted flights, compared tick by tick
  python fmtrace.py csv NAME OUT.csv  write the C trace of a scenario (for plots)

Environment: SU25_UNP (unpacked EXE for the emulator), SU25_DATA (game dir with SU25.EXE for the
C side's trig table), FMD / FME (su25.fmd / su25.fme), FMSHIM (path of libfmshim.so)."""
import ctypes, os, random, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmemu import FMEmu, FMSEG, FMEOFF, OBJSEG, BRAIN, R, UC_HOOK_CODE, DSEG

HERE = os.path.dirname(os.path.abspath(__file__))
FMD = open(os.environ['FMD'], 'rb').read()
FME = open(os.environ['FME'], 'rb').read()
GEAR = int(os.environ.get('FM_GEAR', '0x180'), 0)   # model descriptor +0x28 (Su-25: 0x1000); any value works for diffing
HITOBJ = 0x0200   # fake collision object in OBJSEG
HITDESC = 0xf840  # its model descriptor (DS)


class FM(ctypes.Structure):
    _fields_ = [('b', ctypes.c_uint8 * 0x2ba), ('obj', ctypes.c_uint8 * 0x18), ('fme', ctypes.c_uint8 * 0x240),
                ('stick_x', ctypes.c_int16), ('stick_y', ctypes.c_int16), ('stick_lim', ctypes.c_int16 * 4),
                ('trim_x', ctypes.c_int16), ('trim_y', ctypes.c_int16), ('alt_key', ctypes.c_uint8),
                ('clock', ctypes.c_int32), ('clock_sec', ctypes.c_int16),
                ('world_min_x', ctypes.c_int32), ('world_max_x', ctypes.c_int32),
                ('world_min_z', ctypes.c_int32), ('world_max_z', ctypes.c_int32),
                ('easy_landings', ctypes.c_uint8), ('mission_end', ctypes.c_int16), ('ejected', ctypes.c_uint8),
                ('dt', ctypes.c_int16), ('alt', ctypes.c_uint8), ('sx', ctypes.c_int16), ('sy', ctypes.c_int16),
                ('force', ctypes.c_int32 * 3), ('accel', ctypes.c_int32 * 3),
                ('brain_speed', ctypes.c_int32), ('climb', ctypes.c_int32),
                ('last_roll', ctypes.c_int16), ('last_pitch', ctypes.c_int16), ('stack_bp', ctypes.c_uint16),
                ('hooks', ctypes.c_void_p * 7)]


lib = ctypes.CDLL(os.environ.get('FMSHIM', os.path.join(HERE, 'libfmshim.so')))
lib.shim_fm.restype = ctypes.POINTER(FM)
lib.shim_call.restype = ctypes.c_int32
lib.shim_call.argtypes = [ctypes.c_int] + [ctypes.c_int32] * 4
assert lib.shim_sizeof() == ctypes.sizeof(FM), (lib.shim_sizeof(), ctypes.sizeof(FM))
assert lib.shim_init(os.environ['SU25_DATA'].encode()) == 0
C = lib.shim_fm().contents

# DS globals mirrored between the two sides: name -> (DS offset, size, signed)
GLOB = {
    'dt': (0xe777, 2), 'alt': (0xe779, 1), 'sx': (0xe77a, 2), 'sy': (0xe77c, 2),
    'stick_x': (0xd95c, 2), 'stick_y': (0xd95e, 2), 'alt_key': (0x2873, 1),
    'clock': (0xe67f, 4), 'clock_sec': (0xe67d, 2), 'easy_landings': (0xd958, 1), 'mission_end': (0xcd88, 2),
    'world_min_x': (0xe62f, 4), 'world_max_x': (0xe637, 4), 'world_min_z': (0xe63b, 4), 'world_max_z': (0xe63f, 4),
    'climb': (0x010a, 4),
}
ARRG = {'force': 0xe7be, 'accel': 0xe7ca}
MASK = set(range(0x29c, 0x2a6))   # far pointers (object, curves) differ by construction


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def s32(v):
    return v - (1 << 32) if v & 0x80000000 else v


class Pair:
    def __init__(self):
        e = self.e = FMEmu()
        e.wr(FMSEG, FMEOFF, FME)
        e.set_fm_ptr()
        e.ws(0xf800 + 0x28, GEAR)
        e.ws(0, 0xf800, OBJSEG)
        self.rwa = self.rwb = 0x7fffffff
        self.home = 0

    # ---- state transfer C -> emulator
    def push(self):
        e = self.e
        b = bytearray(bytes(C.b))
        b[0x29c:0x2a0] = struct.pack('<HH', 0, OBJSEG)
        b[0x2a2:0x2a6] = struct.pack('<HH', FMEOFF, FMSEG)
        e.set_block(b)
        e.wr(OBJSEG, 2, bytes(C.obj)[2:])   # keep obj[0] = descriptor pointer
        e.wr(FMSEG, FMEOFF, bytes(C.fme))
        for k, (o, n) in GLOB.items():
            v = getattr(C, k)
            (e.wb if n == 1 else e.ws if n == 2 else e.wl)(o, v)
        for k, o in ARRG.items():
            for i in range(3):
                e.wl(o + 4 * i, getattr(C, k)[i])
        for i, o in enumerate((0xd961, 0xd963, 0xd969, 0xd96b)):
            e.ws(o, C.stick_lim[i])
        e.ws(0xe807, C.trim_x); e.ws(0xe809, C.trim_y)
        e.ws(0x0796, lib.shim_get_seed())
        e.runway_a, e.runway_b, e.home = self.rwa, self.rwb, self.home
        lib.shim_set_world(ctypes.c_int32(self.rwa), ctypes.c_int32(self.rwb), self.home)

    def set_hit(self, hid, flags=0, pos=(0, 0, 0), box=(0, 0, 0, 0, 0), hitpt=(0, 0, 0)):
        e = self.e
        e.collide = hid
        if hid not in (0, -1):
            e.collide = HITOBJ
            e.ws(HITOBJ, HITDESC, OBJSEG)
            e.ws(HITOBJ + 2, flags, OBJSEG)
            for i, v in enumerate(pos):
                e.wl(HITOBJ + 6 + 4 * i, v, OBJSEG)
            for o, v in zip((0x2c, 0x30, 0x38, 0x3c, 0x40), box):
                e.wl(HITDESC + o, v)
            e.hitpt = hitpt
            hid = HITOBJ
        vals = (ctypes.c_int32 * 11)(*(list(pos) + [box[0], box[1], box[2], box[3], box[4]] + list(hitpt)))
        lib.shim_set_hit(hid, flags, vals)

    # ---- comparison
    def diff(self):
        e = self.e
        out = []
        eb, cb = e.block(), bytes(C.b)
        for i in range(0x2ba):
            if i not in MASK and eb[i] != cb[i]:
                out.append('blk+%03x emu %02x c %02x' % (i, eb[i], cb[i]))
        eo, co = e.obj(), bytes(C.obj)
        for i in range(2, 0x18):
            if eo[i] != co[i]:
                out.append('obj+%02x emu %02x c %02x' % (i, eo[i], co[i]))
        for k, (o, n) in GLOB.items():
            ev = (e.rb if n == 1 else e.rs if n == 2 else e.rl)(o)
            cv = getattr(C, k) & ((1 << (8 * n)) - 1)
            if ev != cv:
                out.append('%s emu %x c %x' % (k, ev, cv))
        for k, o in ARRG.items():
            for i in range(3):
                ev, cv = e.rl(o + 4 * i), getattr(C, k)[i] & 0xffffffff
                if ev != cv:
                    out.append('%s[%d] emu %x c %x' % (k, i, ev, cv))
        if e.rs(0x0796) != lib.shim_get_seed():
            out.append('rng emu %x c %x' % (e.rs(0x0796), lib.shim_get_seed()))
        bs = e.rl(BRAIN + 0x1a, OBJSEG)
        if bs != C.brain_speed & 0xffffffff:
            out.append('brain emu %x c %x' % (bs, C.brain_speed & 0xffffffff))
        return out


# ---------------------------------------------------------------- initial states
def fresh(p, x=0x100000, z=0x100000, head=0, y=None):
    """fm_init from the shipped fmd on a parked object (both sides)"""
    o = (ctypes.c_uint8 * 0x18)()
    struct.pack_into('<iii', o, 6, x, GEAR if y is None else y, z)
    struct.pack_into('<h', o, 0x12, head)
    ctypes.memmove(C.obj, o, 0x18)
    assert lib.shim_init_fm(FMD, FME, GEAR, 0) == 0
    C.world_min_x = C.world_min_z = -0x7f000000
    C.world_max_x = C.world_max_z = 0x7f000000
    C.clock = 1000
    C.clock_sec = 1000 >> 8
    C.stack_bp = 0xef30
    struct.pack_into('<i', C.b, 0x298, 1000 - 5)
    p.push()


def fresh_emu_create(p):
    """run the original fm_create on the emulator and check it against fm_init"""
    e = p.e
    e.set_block(FMD)
    e.stubs[R(0x34b6, 0x0008)] = ('near', lambda: (FMSEG << 16), 'load')
    e.u.hook_add(UC_HOOK_CODE, e._stub, begin=R(0x34b6, 0x0008), end=R(0x34b6, 0x0008))

    def fme_stub():
        e.ws(0x2a2, FMEOFF, FMSEG); e.ws(0x2a4, FMSEG, FMSEG); return 0
    e.stubs[R(0x34b6, 0x147d)] = ('near', fme_stub, 'fme')
    e.u.hook_add(UC_HOOK_CODE, e._stub, begin=R(0x34b6, 0x147d), end=R(0x34b6, 0x147d))
    e.ws(0x2cc2, 500)
    e.wl(6, 0x123456, OBJSEG); e.wl(0xa, 0x4000, OBJSEG); e.wl(0xe, -0x654321, OBJSEG)
    o = (ctypes.c_uint8 * 0x18)()
    struct.pack_into('<iii', o, 6, 0x123456, 0x4000, -0x654321)
    ctypes.memmove(C.obj, o, 0x18)
    e.call_far(0x34b6, 0x0042, [0x1d8e, 0, OBJSEG])
    lib.shim_init_fm(FMD, FME, GEAR, 500)
    d = [x for x in p.diff() if x.startswith(('blk', 'obj'))]
    return d


# ---------------------------------------------------------------- unit tests
REC_OFFS = [0x00, 0x20, 0x40, 0x6c, 0x8c, 0xac, 0xcc, 0xec, 0x10c, 0x12c, 0x1a8, 0x21e, 0x23e]


def randomize(p, rnd, fly=True):
    """perturb a fresh state into a random but plausible flight state"""
    fresh(p, head=rnd.randrange(2880))
    b = C.b

    def wl(o, v):
        struct.pack_into('<i', b, o, v)
    wl(0x8c, rnd.randint(-179 * 256, 179 * 256))
    wl(0xac, rnd.randint(-89 * 256, 89 * 256))
    wl(0xcc, rnd.randint(-179 * 256, 179 * 256))
    wl(0xec, rnd.choice([0, rnd.randint(0, 900 * 256), rnd.randint(-50 * 256, 50 * 256)]))
    wl(0x10c, rnd.randint(-30 * 256, 30 * 256))
    wl(0x12c, rnd.randint(-60 * 256, 60 * 256))
    for r in (0x00, 0x20, 0x40):
        wl(r, rnd.randint(-40 * 256, 40 * 256)); wl(r + 4, rnd.randint(-40 * 256, 40 * 256))
    wl(0x6c, rnd.randint(-20 * 256, 20 * 256))
    wl(0x1a8, rnd.randint(0, 100 * 256)); wl(0x1ac, rnd.choice([0, 15, 30, 45, 100]) * 256)
    wl(0x21e, rnd.randint(-15 * 256, 15 * 256)); wl(0x23e, rnd.randint(-3 * 256, 8 * 256))
    wl(0x242, rnd.randint(-3 * 256, 8 * 256))
    wl(0x1d2, rnd.randint(0, 40)); wl(0x1fe, rnd.randint(0, 300))
    if rnd.random() < 0.1:
        wl(0x1fa, rnd.choice([0, 1, 200]))
    b[0x1a6] = rnd.choice([0, 1]); b[0x1a7] = rnd.choice([0, 0, 1])
    b[0x2b4] ^= rnd.choice([0, 0, 0x10, 0x08])
    b[0x1a1] = rnd.randint(-8, 8) & 0xff
    struct.pack_into('<h', b, 0x2a6, rnd.choice([1, 6, 6, 6, 7]) if fly else 1)
    struct.pack_into('<h', b, 0x278, rnd.randint(0, 300))
    y = rnd.choice([GEAR, GEAR + rnd.randint(0, 0x400), rnd.randint(0x1000, 0x2000000)])
    struct.pack_into('<i', C.obj, 0xa, y)
    if rnd.random() < 0.3:
        wl(0x27c, rnd.randint(0, 0x8000))
    C.dt = rnd.randint(1, 12)
    C.sx = rnd.choice([0, rnd.randint(-120, 120)]); C.sy = rnd.choice([0, rnd.randint(-120, 120)])
    C.stick_x, C.stick_y = C.sx, C.sy
    C.clock = rnd.randint(1000, 300000); C.clock_sec = C.clock >> 8
    struct.pack_into('<i', b, 0x298, C.clock - C.dt)
    wl(0x18c, C.clock + rnd.randint(-600, 600)); wl(0x190, C.clock + rnd.randint(-300, 300))
    C.mission_end = rnd.choice([-1, 100])
    lib.shim_seed(rnd.randrange(1, 65536))
    p.rwa = rnd.choice([0x7fffffff, rnd.randint(-100, 100)])
    p.rwb = rnd.choice([0x7fffffff, rnd.randint(-100, 100)])
    p.home = rnd.choice([0, 1])
    p.push()


def far(off):
    return [off, FMSEG]


def L(v):
    return [v & 0xffff, (v >> 16) & 0xffff]


# (34b6 offset, emulator stack builder, C args builder)
UNITS = {
    'engine': (0x0e54, lambda r: [], lambda r: []),
    'fly': (0x2331, lambda r: [], lambda r: []),
    'ground': (0x0b4c, lambda r: [], lambda r: []),
    'stall': (0x0b5b, lambda r: [], lambda r: []),
    'kinematics': (0x350a, lambda r: [], lambda r: []),
    'turbulence': (0x2cfa, lambda r: [], lambda r: []),
    'integrate': (0x35cf, lambda r: [], lambda r: []),
    'move': (0x2b26, lambda r: [], lambda r: []),
    'surface': (0x2edf, lambda r: [], lambda r: []),
    'contact': (0x03b7, lambda r: [], lambda r: []),
    'attitude': (0x0561, lambda r: far(0), lambda r: []),
    'edge': (0x0527, lambda r: [], lambda r: []),
    'forces': (0x2082, lambda r: [], lambda r: []),
    'turn': (0x1666, lambda r: [], lambda r: []),
    'envelope': (0x1596, lambda r: far(0), lambda r: []),
}


def unit(n=300, seed=1):
    rnd = random.Random(seed)
    p = Pair()
    d = fresh_emu_create(p)
    print('fm_create      %s' % ('ok' if not d else 'FAIL ' + ' '.join(d[:6])))
    fails = 0
    for name, (off, es, cs) in UNITS.items():
        bad = 0
        first = None
        for i in range(n):
            randomize(p, rnd)
            if name == 'surface' and rnd.random() < 0.5:
                g = struct.unpack_from('<i', C.obj, 0xa)[0]
                top = rnd.randint(0, 0x2000)
                p.set_hit(1, rnd.choice([0, 0x8000]), (struct.unpack_from('<i', C.obj, 6)[0] + rnd.randint(-0x4000, 0x4000),
                                                      rnd.randint(0, 0x800), struct.unpack_from('<i', C.obj, 0xe)[0]),
                          (-0x8000, 0x8000, top, -0x20000, 0x20000), (0, g + rnd.randint(-0x400, 0x400), 0))
            else:
                p.set_hit(0)
            if name == 'turn' and struct.unpack_from('<i', C.b, 0xec)[0] <= 0:
                struct.pack_into('<i', C.b, 0xec, 0x100)   # garbage locals when called directly
            C.stack_bp = 0xef3c   # BP of a routine entered by call_near
            p.push()
            try:
                re_ = p.e.call_near(off, es(rnd))
            except Exception as ex:
                bad += 1
                first = first or 'emu: %s' % ex
                continue
            rc = lib.shim_call(off, *(cs(rnd) + [0] * 4)[:4])
            d = p.diff()
            if name == 'envelope' and (re_ & 0xffff) != (rc & 0xffff):
                d.append('ret emu %x c %x' % (re_ & 0xffff, rc & 0xffff))
            if d:
                bad += 1
                if first is None:
                    first = '#%d %s' % (i, ' | '.join(d[:8]))
        fails += bad
        print('%-14s %4d/%d ok%s' % (name, n - bad, n, '' if not first else '   first: ' + first))
    # far entry points: fm_handle_key 00e9 and the damage hook 078e
    for name in ('key', 'damage'):
        bad, first = 0, None
        for i in range(n):
            randomize(p, rnd)
            p.set_hit(0)
            p.push()
            if name == 'key':
                k = rnd.choice([0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x16, 0x40, 0x60, 0x67, 0x47, 0x62, 0x42, 0x76, 0x56, 0x1234])
                p.e.call_far(0x34b6, 0x00e9, [0, FMSEG, k])
                lib.shim_call(0x00e9, k, 0, 0, 0)
                d = p.diff()
            else:
                w, pct = rnd.choice([1, 2, 4, 0x20, 8, 0x10]), rnd.randint(-5, 105)
                re_ = p.e.call_far(0x34b6, 0x078e, [0, FMSEG, w, pct]) & 0xffff
                rc = lib.shim_call(0x078e, w, pct, 0, 0) & 0xffff
                d = p.diff() + (['ret emu %x c %x' % (re_, rc)] if re_ != rc else [])
            if d:
                bad += 1
                first = first or '#%d %s' % (i, ' | '.join(d[:8]))
        fails += bad
        print('%-14s %4d/%d ok%s' % (name, n - bad, n, '' if not first else '   first: ' + first))
    return fails


# ---------------------------------------------------------------- scenarios
def sang(a):
    return a - 2880 if a >= 1440 else a


def clampi(v, lo, hi):
    return max(lo, min(hi, int(v)))


class Pilot:
    """Closed-loop scripted pilot (reads the C state, which equals the emulator's while the
    trace matches). Phases: roll, rotate, climb, turns, stall + recovery, approach, landing."""

    def __init__(self, plan):
        self.plan = plan
        self.phase = plan[0]
        self.t0 = 0
        self.ev = []

    def go(self, ph, t):
        self.phase, self.t0 = ph, t + 1

    def hold(self, s, pitch, roll=0, kp=1.5, kr=0.6):
        sy = clampi(kp * (pitch - sang(s['pitch'])) - 0.5 * s['vpitch'], -110, 110)
        sx = clampi(kr * (roll - sang(s['roll'])), -110, 110)
        return [('stick', sx, sy)]

    def __call__(self, t, s):
        ev = []
        spd = s['spd'] >> 8
        alt = s['y'] - GEAR
        ph = self.phase
        el = t - self.t0
        if t == 0:
            ev.append(('key', 0x35))
        if ph == 'roll':
            ev += [('stick', 0, 0)]
            if spd > 135:
                self.go('rotate', t)
        elif ph == 'rotate':
            ev += self.hold(s, 64)
            if s['status'] == 6 and alt > 0x1800:
                ev.append(('key', 0x67))
                self.go('climb', t)
        elif ph == 'climb':
            ev += self.hold(s, 80)
            if alt > 0x50000:
                self.go(self.plan[self.plan.index('climb') + 1] if 'climb' in self.plan[:-1] else 'level', t)
        elif ph == 'level':
            ev += self.hold(s, 8)
        elif ph == 'turns':
            ev += self.hold(s, 40, 240 if el < 1200 else -240 if el < 2400 else 0)
            if el == 1200 or el == 2400:
                pass
            if el > 3000:
                self.go(self.plan[self.plan.index('turns') + 1], t)
        elif ph == 'stall':
            if el == 0:
                ev.append(('key', 0x31))
            ev += self.hold(s, 280)
            if s['status'] == 7:
                self.go('stalled', t)
            elif el > 3000:
                self.go('stalled', t)
        elif ph == 'stalled':
            ev += [('stick', 0, 110)] if el < 400 else self.hold(s, -80)
            if el == 400:
                ev.append(('key', 0x35))
            if el > 400 and s['status'] == 6 and sang(s['pitch']) < -40:
                self.go('recover', t)
        elif ph == 'recover':
            ev += self.hold(s, 40)
            if el > 1200:
                self.go(self.plan[self.plan.index('stall') + 1], t)
        elif ph == 'approach':
            if el == 0:
                ev += [('key', 0x32), ('key', 0x67), ('key', 0x76)]
            target = -24 if alt > 0x1800 else -4
            ev += self.hold(s, target)
            if s['status'] == 1:
                ev += [('key', 0x62), ('key', 0x31)]
                self.go('rollout', t)
        elif ph == 'rollout':
            ev += [('stick', 0, 0)]
        return ev


SCEN = {
    # name: (plan, frames, options)
    'takeoff': (['roll', 'rotate', 'climb', 'level'], 3500, dict()),
    'turns': (['roll', 'rotate', 'climb', 'turns', 'level'], 7500, dict()),
    'stall': (['roll', 'rotate', 'climb', 'stall', 'level'], 9000, dict()),
    'landing': (['roll', 'rotate', 'climb', 'approach'], 9000, dict(runway=True)),
}


def run_scenario(name, compare=True, frame=5, trace=None, verbose=True):
    plan, nframes, opt = SCEN[name]
    script = Pilot(plan)
    p = Pair()
    fresh(p)
    lib.shim_seed(0x1234)
    p.rwa = p.rwb = (-1 if opt.get('runway') else 0x7fffffff)
    p.set_hit(0)
    p.push()
    rnd = random.Random(7)
    first = None
    for t in range(nframes):
        for ev in script(t, snapshot(t)):
            if ev[0] == 'key':
                if compare:
                    p.e.call_far(0x34b6, 0x00e9, [0, FMSEG, ev[1]])
                lib.shim_call(0x00e9, ev[1], 0, 0, 0)
            else:
                C.stick_x, C.stick_y = ev[1], ev[2]
                if compare:
                    p.e.ws(0xd95c, ev[1]); p.e.ws(0xd95e, ev[2])
        step = frame + (rnd.randrange(3) if frame > 1 else 0)   # frame jitter like the real loop
        C.clock += step
        C.clock_sec = C.clock >> 8
        if compare:
            p.e.wl(0xe67f, C.clock); p.e.ws(0xe67d, C.clock_sec)
            p.e.call_far(0x34b6, 0x1005, [0, FMSEG])
        lib.shim_call(0x1005, 0, 0, 0, 0)
        if trace is not None:
            r = snapshot(t)
            r['phase'] = script.phase
            trace.append(r)
        if compare:
            d = p.diff()
            if d:
                first = (t, d)
                break
    if verbose:
        st = snapshot(nframes)
        if first:
            print('%-8s DIVERGED at frame %d: %s' % (name, first[0], ' | '.join(first[1][:10])))
        else:
            print('%-8s %d frames bit-identical%s  (end: status %d y %d spd %d)' % (
                name, nframes, '' if compare else ' (C only)', st['status'], st['y'], st['spd']))
    return first


def snapshot(t):
    b = bytes(C.b)
    o = bytes(C.obj)
    x, y, z = struct.unpack_from('<iii', o, 6)
    hd, pt, rl = struct.unpack_from('<hhh', o, 0x12)
    g = lambda off: struct.unpack_from('<i', b, off)[0]
    return dict(t=t, clock=C.clock, x=x, y=y, z=z, head=hd, pitch=pt, roll=rl, vpitch=g(0x64) >> 8,
                status=struct.unpack_from('<h', b, 0x2a6)[0], spd=g(0xec), vz=g(0x12c), G=g(0x23e),
                aoa=g(0x21e), thrust=g(0x1a8), fuel=g(0x1fa), gear=b[0x1a6], climb=C.climb)


if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else 'unit'
    if cmd == 'unit':
        n = int(sys.argv[2]) if len(sys.argv) > 2 else 200
        sys.exit(1 if unit(n) else 0)
    elif cmd == 'scen':
        names = sys.argv[2:] or list(SCEN)
        bad = [nm for nm in names if run_scenario(nm)]
        sys.exit(1 if bad else 0)
    elif cmd == 'csv':
        tr = []
        run_scenario(sys.argv[2], compare=False, trace=tr)
        with open(sys.argv[3], 'w') as f:
            keys = list(tr[0])
            f.write(','.join(keys) + '\n')
            for r in tr:
                f.write(','.join(str(r[k]) for k in keys) + '\n')
