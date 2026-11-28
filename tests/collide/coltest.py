"""Collision tests: the C port (src/collide.c via libcolshim.so) against the original seg 32e6 and
1068:7c52/7cdb/7d7e under unicorn (tests/collide/run.sh).

For each mission the C port builds its collision world from the mission loader; the same object
memory (object segment, world grid cells, group objects, the global and friend lists) is laid
out for the emulator, then
  - group_end 1ec0:4efa recomputes every group object and its descriptor,
  - maybe_collision_init 32e6:0008 builds both quadtrees (compared byte for byte),
  - random segment / point queries 32e6:014e are compared (result and hit point),
  - the runway / home helpers are compared at random player positions.

usage: coltest.py [missions...] [-n QUERIES] [-s SEED]"""
import ctypes, os, random, struct, sys
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR
from unicorn.x86_const import *

EXE = os.environ.get('SU25_UNP', 'build/re/SU25_UNP.EXE')
DATA = os.environ.get('SU25_DATA', 'su25').encode()
LIB = os.environ.get('COLSHIM', 'build/coltest/libcolshim.so')

DSEG = 0x31d7
OBJSEG = 0x6000      # object segment (DS:00ec)
CELLSEG = 0x7000     # world cells (DS:00f0), at offset 0 (DS:00ea)
GRIDSEG = (0x7800, 0x8800)  # far_alloc results for the two quadtrees
BRAINS = 0xf000      # friend brain stubs in the object segment (+2 = object)
# group descriptors (near_alloc'd in DGROUP): free space past the EXE's data and the renderer's
# draw-record buffer DS:cd9e (3000 bytes), which the code under test never touches
GDESC = [(0xf000, 46), (0xcd9e, 40), (0xe970, 20)]
P0, P1, OUT = 0xffd0, 0xffdc, 0xffe8
STUB = 0x9F000
SPTOP = 0xFFC0


def R(gseg, off):
    return (gseg - 0x1000) * 16 + off


img = open(EXE, 'rb').read()[0x2340:]


class Fatal(Exception):
    pass


class Emu:
    def __init__(self):
        u = Uc(UC_ARCH_X86, UC_MODE_16)
        u.mem_map(0, 0x100000)
        u.mem_write(0, img)
        u.mem_write(STUB, b'\xf4')
        self.u = u
        self.allocs = 0
        stubs = {
            R(0x1ec0, 0x3747): (2, self._far_alloc),    # far_alloc(bytes) Pascal
            R(0x1ec0, 0x377e): (4, lambda: 1),          # far_realloc(size, seg) Pascal
            R(0x2ea2, 0x07a6): (0, self._fatal),        # fatal_out_of_memory
            R(0x2d5a, 0x005c): (0, self._fatal),        # fatal_not_enough_memory
            R(0x2d5a, 0x0066): (2, self._fatal),        # fatal_error_code
        }
        self.stubs = stubs
        for a in stubs:
            u.hook_add(UC_HOOK_CODE, self._stub, begin=a, end=a)
        u.hook_add(UC_HOOK_INTR, self._intr)

    def _far_alloc(self):
        s = GRIDSEG[self.allocs % 2]
        self.allocs += 1
        return s

    def _fatal(self):
        raise Fatal('fatal')

    def _stub(self, u, addr, size, ud):
        pop, fn = self.stubs[addr]
        v = fn()
        sp = u.reg_read(UC_X86_REG_SP)
        ss = u.reg_read(UC_X86_REG_SS)
        ip, cs = struct.unpack('<HH', u.mem_read(ss * 16 + sp, 4))
        u.reg_write(UC_X86_REG_SP, sp + 4 + pop)
        u.reg_write(UC_X86_REG_AX, v & 0xffff)
        u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_IP, ip)

    def _intr(self, u, intno, ud):
        self.fault = intno
        u.emu_stop()

    # memory
    def w(self, seg, off, fmt, *v):
        self.u.mem_write(seg * 16 + off, struct.pack('<' + fmt, *v))

    def r(self, seg, off, fmt):
        n = struct.calcsize('<' + fmt)
        return struct.unpack('<' + fmt, self.u.mem_read(seg * 16 + off, n))

    def rd(self, seg, off, n):
        return bytes(self.u.mem_read(seg * 16 + off, n))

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
        u.emu_start(cs * 16 + off, STUB, count=50_000_000)
        if self.fault is not None:
            raise ZeroDivisionError('int %d' % self.fault)
        cs2 = u.reg_read(UC_X86_REG_CS); ip2 = u.reg_read(UC_X86_REG_IP)
        if cs2 * 16 + ip2 != STUB:
            op = u.mem_read(cs2 * 16 + ip2, 2)
            if op[0] in (0xf6, 0xf7) and (op[1] >> 3) & 7 in (6, 7):
                raise ZeroDivisionError('divide error at %04x:%04x' % (cs2 + 0x1000, ip2))
            raise RuntimeError('stopped at %04x:%04x' % (cs2 + 0x1000, ip2))
        return u.reg_read(UC_X86_REG_AX) | u.reg_read(UC_X86_REG_DX) << 16


def s32(v):
    v &= 0xffffffff
    return v - (1 << 32) if v & 0x80000000 else v


class World:
    """the C port's collision world, mirrored into emulator memory"""

    def __init__(self, L, emu):
        self.L, self.e = L, emu
        n = L.shim_count()
        v = (ctypes.c_int32 * 10)()
        self.objs = [None]
        for h in range(1, n + 1):
            L.shim_obj(h, v)
            self.objs.append(dict(desc=v[0] & 0xffff, flags=v[1] & 0xffff, next=v[2], child=v[3], cls=v[4] & 0xffff,
                                  x=v[5], y=v[6], z=v[7], yaw=v[8], group=v[9]))
        self.nobj = L.shim_nobj()
        # offsets in the object segment
        self.off = [0] * (n + 1)
        o = 0x10
        for h in range(1, n + 1):
            ob = self.objs[h]
            self.off[h] = o
            if h > self.nobj:
                o += 0x24
            elif ob['flags'] & 2:
                o += 0x14
            else:
                o += 0x1a
        assert o < BRAINS, 'object segment overflow (%x)' % o
        self.byoff = {self.off[h]: h for h in range(1, n + 1)}

    def gdesc_addr(self, g):
        for base, n in GDESC:
            if g < n:
                return base + 0x4a * g
            g -= n
        raise RuntimeError('too many groups for the emulator layout')

    def write_obj(self, h):
        e, ob, o = self.e, self.objs[h], self.off[h]
        desc = self.gdesc_addr(ob['group']) if h > self.nobj else ob['desc']
        e.w(OBJSEG, o, 'HHH', desc, ob['flags'], self.off[ob['next']] if ob['next'] else 0)
        e.w(OBJSEG, o + 6, 'iii', ob['x'], ob['y'], ob['z'])
        if h > self.nobj:
            e.w(OBJSEG, o + 0x12, 'hhh', 0, 0, 0)
            e.w(OBJSEG, o + 0x18, 'H', self.off[ob['child']] if ob['child'] else 0)
        elif ob['flags'] & 2:
            e.w(OBJSEG, o + 0x12, 'H', ob['cls'])
        else:
            e.w(OBJSEG, o + 0x12, 'hhh', ob['yaw'], 0, 0)
            e.w(OBJSEG, o + 0x18, 'H', ob['cls'])

    def setup(self):
        L, e = self.L, self.e
        for h in range(1, len(self.objs)):
            self.write_obj(h)
        e.w(DSEG, 0x00ec, 'H', OBJSEG)
        e.w(DSEG, 0x00e6, 'HH', 5, 5)
        e.w(DSEG, 0x00ea, 'H', 0)
        e.w(DSEG, 0x00f0, 'H', CELLSEG)
        for i in range(25):
            c = L.shim_cell(i)
            e.w(CELLSEG, 4 * i, 'HH', self.off[c] if c else 0, 0)
        g = L.shim_global()
        e.w(DSEG, 0x00ee, 'H', self.off[g] if g else 0)
        nf = L.shim_nfriends()
        e.w(DSEG, 0xe35d, 'H', min(nf, 5))
        for i in range(5):
            fid = L.shim_friend(i) if i < nf else 0
            e.w(OBJSEG, BRAINS + 4 * i, 'HH', 0, self.off[fid] if fid else 0)
            e.w(DSEG, 0xe353 + 2 * i, 'H', BRAINS + 4 * i if fid else 0)

    def check_groups(self):
        """group_end 1ec0:4efa for every group: object +0..+0x24 and the descriptor"""
        L, e = self.L, self.e
        bad = 0
        L.shim_gdesc.restype = ctypes.POINTER(ctypes.c_uint8)
        for h in range(self.nobj + 1, len(self.objs)):
            ob = self.objs[h]
            g = ob['group']
            d = self.gdesc_addr(g)
            e.w(DSEG, d, '74s', b'\xee' * 0x4a)
            o = self.off[h]
            e.w(OBJSEG, o, 'HH', 0, 0)
            e.w(DSEG, 0xb296, 'HH', o, OBJSEG)
            e.w(DSEG, 0xde64, 'H', OBJSEG)
            e.call_far(0x1ec0, 0x4efa, [d])
            got = e.rd(DSEG, d, 0x4a)
            want = bytes(L.shim_gdesc(g)[:0x4a])
            fl, = e.r(OBJSEG, o + 2, 'H')
            x, y, z = e.r(OBJSEG, o + 6, 'iii')
            dd, = e.r(OBJSEG, o, 'H')
            if got != want or fl != ob['flags'] or (x, y, z) != (ob['x'], ob['y'], ob['z']) or dd != d:
                bad += 1
                if bad <= 3:
                    print('  group %d: flags %04x/%04x pos %s/%s' % (g, fl, ob['flags'], (x, y, z),
                                                                     (ob['x'], ob['y'], ob['z'])))
                    print('   emu ', got.hex())
                    print('   port', want.hex())
            self.write_obj(h)
        return bad

    def check_grids(self):
        """maybe_collision_init 32e6:0008: both quadtrees, byte for byte (object offsets -> handles)"""
        L, e = self.L, self.e
        e.allocs = 0
        e.call_far(0x32e6, 0x0008)
        segs = e.r(DSEG, 0xe696, 'HH')
        assert segs == GRIDSEG, segs
        bad = 0
        for which in (0, 1):
            n = ctypes.c_int()
            L.shim_grid.restype = ctypes.POINTER(ctypes.c_uint8)
            p = L.shim_grid(which, ctypes.byref(n))
            want = bytes(p[:n.value])
            raw = bytearray(e.rd(GRIDSEG[which], 0, max(n.value, 16)))

            # translate leaf object offsets to handles
            def walk(node):
                if raw[node] == 0:
                    for i in range(4):
                        walk(struct.unpack_from('<H', raw, node + 5 + 2 * i)[0])
                else:
                    q = node + 1
                    while True:
                        off = struct.unpack_from('<H', raw, q)[0]
                        if off == 0:
                            break
                        struct.pack_into('<H', raw, q, self.byoff[off])
                        q += 2
            walk(0)
            got = bytes(raw[:n.value])
            if got != want:
                bad += 1
                k = next(i for i in range(len(want)) if got[i] != want[i])
                print('  grid %d differs at %#x (len %d)' % (which, k, n.value))
        top, = e.r(DSEG, 0xe69c, 'H')
        if top != n.value:
            print('  grid 1 top %#x vs %#x' % (top, n.value))
            bad += 1
        return bad

    # ---- queries
    def query(self, p0, p1, r, mask, all_, terrain, glob, friends, excl):
        L, e = self.L, self.e
        e.w(DSEG, P0, 'iii', *p0)
        e.w(DSEG, P1, 'iii', *p1)
        e.w(DSEG, OUT, 'iii', 0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a)
        words = [friends, glob, terrain, all_, mask, OUT, r & 0xffff, (r >> 16) & 0xffff, P1, DSEG, P0, DSEG,
                 self.off[excl] if excl else 0]
        ax = e.call_far(0x32e6, 0x014e, words) & 0xffff
        sp = e.u.reg_read(UC_X86_REG_SP)
        assert sp == SPTOP, 'stack %x' % sp
        res = -1 if ax == 0xffff else (self.byoff[ax] if ax else 0)
        out = e.r(DSEG, OUT, 'iii')
        a0 = (ctypes.c_int32 * 3)(*p0)
        a1 = (ctypes.c_int32 * 3)(*p1)
        o = (ctypes.c_int32 * 3)(0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a)
        mine = L.shim_query(a0, a1, r, o, mask, all_, terrain, glob, friends, excl)
        return res, out, mine, tuple(o)

    def set_yaw(self, h, yaw):
        ob = self.objs[h]
        if h > self.nobj or ob['flags'] & 2:
            return
        ob['yaw'] = yaw
        self.L.shim_set_pos(h, ob['x'], ob['y'], ob['z'], yaw)
        self.e.w(OBJSEG, self.off[h] + 0x12, 'h', yaw)


def box_of(L, ob):
    """descriptor box (raw) of a mission object"""
    d = ob['desc']
    rl = lambda o: struct.unpack_from('<i', img, 0x31d70 + d + o)[0]
    return rl(8), rl(0x2c), rl(0x30), rl(0x34), rl(0x38), rl(0x3c), rl(0x40)


def run_queries(W, n, rnd):
    L = W.L
    cand = [h for h in range(1, W.nobj + 1) if W.objs[h]['flags'] & 0x101 == 0x101]
    gl = [h for h in range(1, W.nobj + 1) if W.objs[h]['flags'] & 0x1]
    stats = dict(n=0, hit=0, ground=0, bad=0, div=0, divat={})
    headings = [0, 0x2d0, 0x5a0, 0x870]
    for i in range(n):
        kind = rnd.random()
        h = rnd.choice(cand if kind < 0.8 else gl)
        ob = W.objs[h]
        if rnd.random() < 0.3:
            yaw = rnd.choice(headings + [rnd.randrange(2880)])
            W.set_yaw(h, yaw)
        R_, x0, x1, y0, y1, z0, z1 = box_of(L, ob)
        def pt():
            m = rnd.choice([0.0, 0.3, 1.0, 2.0])
            sx = max(x1 - x0, 0x100) * m + 0x400
            sy = max(y1 - y0, 0x100) * m + 0x400
            sz = max(z1 - z0, 0x100) * m + 0x400
            return [int(ob['x'] + (x0 + x1) / 2 + rnd.uniform(-sx, sx)),
                    int(ob['y'] + (y0 + y1) / 2 + rnd.uniform(-sy, sy)),
                    int(ob['z'] + (z0 + z1) / 2 + rnd.uniform(-sz, sz))]
        p0 = pt()
        if rnd.random() < 0.4:
            p1 = list(p0)                        # the FM's point query
        else:
            p1 = pt()
        if rnd.random() < 0.15:                  # below / across the ground
            p1[1] = -rnd.randrange(0, 0x20000)
            if rnd.random() < 0.5:
                p0[1] = -rnd.randrange(0, 0x20000)
            if p0[1] == p1[1]:                   # 0a73 divides by p1.y - p0.y
                p1[1] -= 0x100
        r = rnd.choice([0, 0x1000, rnd.randrange(0, 0x40000)])
        mask = 0x100 if rnd.random() < 0.9 else 0x1000
        all_ = int(rnd.random() < 0.3)
        terrain = int(rnd.random() < 0.7)
        glob = int(rnd.random() < 0.3)
        friends = int(rnd.random() < 0.2)
        excl = rnd.choice([0, 1, h])
        try:
            res, out, mine, mo = W.query(p0, p1, r, mask, all_, terrain, glob, friends, excl)
        except ZeroDivisionError as ex:
            stats['div'] += 1                    # the original faults (IDIV); not compared
            k = str(ex).split()[-1]
            stats['divat'][k] = stats['divat'].get(k, 0) + 1
            continue
        stats['n'] += 1
        stats['hit'] += res > 0
        stats['ground'] += res == -1
        if res != mine or (out != mo):
            stats['bad'] += 1
            if stats['bad'] <= 5:
                print('  query %d: obj %d desc %04x yaw %d flags %04x p0 %s p1 %s r %x mask %x all %d t %d g %d f %d x %d'
                      % (i, h, ob['desc'], ob['yaw'], ob['flags'], p0, p1, r, mask, all_, terrain, glob, friends, excl))
                print('    emu  %d %s' % (res, out))
                print('    port %d %s' % (mine, mo))
    return stats


def run_runways(W, n, rnd):
    L, e = W.L, W.e
    nb = L.shim_nairbase()
    v = (ctypes.c_int32 * 3)()
    pts = []
    e.w(DSEG, 0xb4ce, 'H', nb)
    for i in range(nb):
        L.shim_airbase(i, v)
        e.w(DSEG, 0xb4d0 + 8 * i, 'ii', v[0], v[1])
        pts.append((v[0], v[1]))
    na = L.shim_nairfield()
    e.w(DSEG, 0xb4c8, 'H', na)
    for i in range(na):
        L.shim_airfield(i, v)
        e.w(DSEG, 0xe468 + 0x31 * i + 2, 'iii', v[0], v[1], v[2])
        pts.append((v[0], v[2]))
    L.shim_landing(v)
    e.w(DSEG, 0xe5d2, 'iii', v[0], v[1], v[2])
    pts.append((v[0], v[2]))
    L.shim_start(v)
    pts.append((v[0], v[2]))
    PL = 0xf200
    e.w(DSEG, 0x011c, 'HH', PL, OBJSEG)
    bad = 0
    for i in range(n):
        bx, bz = rnd.choice(pts)
        s = rnd.choice([0x100, 0x10000, 0x80000, 0x400000, 0x4000000])
        x = s32(bx + rnd.randrange(-s, s)); z = s32(bz + rnd.randrange(-s, s))
        if rnd.random() < 0.02:
            x, z = s32(rnd.getrandbits(32)), s32(rnd.getrandbits(32))
        e.w(OBJSEG, PL + 6, 'iii', x, 0, z)
        a = s32(e.call_far(0x1068, 0x7d7e)); b = s32(e.call_far(0x1068, 0x7c52)); h = e.call_far(0x1068, 0x7cdb) & 0xffff
        ma = L.shim_airbase_dist(x, z); mb = L.shim_airfield_dist(x, z); mh = L.shim_near_landing(x, z)
        if (a, b, h) != (ma, mb, mh):
            bad += 1
            if bad <= 5:
                print('  runway at %d,%d: emu %d %d %d port %d %d %d' % (x, z, a, b, h, ma, mb, mh))
    return bad


def main():
    args = sys.argv[1:]
    nq, seed = 3000, 1
    missions = []
    while args:
        a = args.pop(0)
        if a == '-n': nq = int(args.pop(0))
        elif a == '-s': seed = int(args.pop(0))
        else: missions.append(a)
    if not missions:
        missions = ['recon.s:0', 'ship.s:1', 'bridge.s:2', 'airport.s:0', 'barge.s:1', 'free.s:2', ':0']
    L = ctypes.CDLL(LIB)
    L.shim_airbase_dist.restype = ctypes.c_int32
    L.shim_airfield_dist.restype = ctypes.c_int32
    if L.shim_init(DATA) != 0:
        sys.exit('shim_init failed (data %s)' % DATA.decode())
    fails = 0
    for k, m in enumerate(missions):
        name, _, year = m.partition(':')
        year = int(year or 0)
        tier = k % 4
        rc = L.shim_mission(name.encode(), year, tier, 1000 + k)
        if rc != 0:
            print('%s: load failed %d' % (m, rc)); fails += 1; continue
        e = Emu()
        W = World(L, e)
        W.setup()
        gb = W.check_groups()
        gr = W.check_grids()
        rnd = random.Random(seed * 1000 + k)
        st = run_queries(W, nq, rnd)
        rb = run_runways(W, nq // 3, rnd)
        ok = gb == 0 and gr == 0 and st['bad'] == 0 and rb == 0
        fails += not ok
        if st['divat']:
            print('  divide errors at', st['divat'])
        print('%-12s year %d tier %d: %d objects, %d groups (%s), grids %s, %d queries (%d hits, %d ground, %d skipped: divide error) %s, runways %s -> %s'
              % (name or '(world)', year, tier, W.nobj, len(W.objs) - 1 - W.nobj, 'ok' if not gb else '%d BAD' % gb,
                 'ok' if not gr else 'BAD', st['n'], st['hit'], st['ground'], st['div'],
                 'ok' if not st['bad'] else '%d BAD' % st['bad'], 'ok' if not rb else '%d BAD' % rb,
                 'PASS' if ok else 'FAIL'))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
