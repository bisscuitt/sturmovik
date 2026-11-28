"""Run the original game (SU25_NOPROT.EXE) under tests/render/dosemu.py with the same inputs as a
headless run of the port (sturmovik --screen frontend --headless --keys ... --picks ... --flight F):

  - front-end keys go to the blocking key waits (kbd_get_key 2cc5:007c), one per wait, like the
    port's --keys; the non-blocking polls see no key
  - --picks feed the RNG entry points (rand_bits/rand16/rand8/random) in call order, like rng.c;
    mission_init's reseed is forced to the port's (pick ^ 0, 0 -> 1)
  - in flight every game_clock_tick sees exactly --ticks timer ticks (the INT 8 handler runs that
    many times right before it) and flight-script keys arrive at their frame
  - FRAME shot OUT.ppm saves the presented frame (A000 after gfx_present)

usage: emugame.py --keys K,K,... --picks N,N,... --flight FILE [--ticks 6] [--frames N]
                  [--dump DIR] (render_view inputs per frame for tests/render) [-v]
"""
import argparse
import re
import os
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from dosemu import Machine, DGROUP, lin  # noqa: E402
from unicorn.x86_const import *  # noqa: E402,F401

ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
KEYNAMES = {
    'Enter': 0x0d, 'Esc': 0x1b, 'BS': 0x08, 'Space': 0x20, 'Tab': 0x09,
    'Up': 0x4800, 'Down': 0x5000, 'Left': 0x4b00, 'Right': 0x4d00, 'Home': 0x4700, 'End': 0x4f00,
    'PgUp': 0x4900, 'PgDn': 0x5100, 'Kp5': 0x4c00,
    'CtrlC': 3, 'CtrlP': 0x10, 'CtrlQ': 0x11, 'CtrlR': 0x12,
}
for i in range(10):
    KEYNAMES['F%d' % (i + 1)] = (0x3b + i) << 8
    KEYNAMES['sF%d' % (i + 1)] = ((0x3b + i) << 8) | 2


def keycode(k):
    k = k.strip()
    if k in KEYNAMES: return KEYNAMES[k]
    if k.lower().startswith('0x'): return int(k, 16)
    if len(k) == 1: return ord(k)
    raise ValueError('key ' + k)


class Game:
    def __init__(self, keys, picks, flight, ticks=6, data=None, exe=None, verbose=False):
        data = data or os.environ.get('SU25_DATA', os.path.join(ROOT, 'su25'))
        exe = exe or os.environ.get('SU25_NOPROT', os.path.join(ROOT, 'build/re/SU25_NOPROT.EXE'))
        self.tmp = tempfile.mkdtemp(prefix='su25emu')
        for f in os.listdir(data):
            p = os.path.join(data, f)
            if os.path.isfile(p): shutil.copy(p, self.tmp)
        self.m = m = Machine(exe, self.tmp)
        self.verbose = verbose
        self.keys = list(keys)
        self.picks = list(picks)
        self.ticks = ticks
        self.flight = {}
        for fr, kind, arg in flight:
            self.flight.setdefault(fr, []).append((kind, arg))
        self.frame = -1
        self.in_flight = False
        self.frame_keys = []
        self.done = False
        self.on_frame = None
        self.on_render = None
        self.reseed = False
        m.timer_on = True
        m.hook(0x2cc5, 0x000b, self._getkey)
        m.hook(0x2cc5, 0x0205, self._palette)
        m.hook(0x1ec0, 0x8f08, self._rand_bits)
        m.hook(0x1ec0, 0x8f5e, self._random)
        m.hook(0x1ec0, 0x8ee6, self._rand_bit)
        m.hook(0x1ec0, 0x8ed8, self._srand)
        m.hook(0x1068, 0xaad5, self._mission_init)
        m.hook(0x1068, 0xae28, self._clock_tick)
        m.hook(0x1068, 0xae00, self._clock_reset)
        m.hook(0x1068, 0x0006, self._game_main)
        self.trace = set()
        m.hook(0x1ec0, 0xc6fa, self._draw_object)
        m.hook(0x1ec0, 0x7cf6, self._horizon)
        m.hook(0x1ec0, 0xa594, self._sphere)
        m.hook(0x1ec0, 0x14d7, self._poly)
        if os.environ.get('PDUMP'): m.hook(0x1ec0, 0x8362, self._proj)

    def _proj(self, m):
        if self.frame not in self.trace or not self.in_flight: return False
        r = m.reg(UC_X86_REG_AX)
        print('  proj %04x %d %d %d' % (r, self.s32(m.ds32(r)), self.s32(m.ds32(r + 4)), self.s32(m.ds32(r + 8))), file=sys.stderr)
        return False

    def _poly(self, m):
        if self.frame not in self.trace or not self.in_flight: return False
        ss, sp = m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)
        a, b, cw = m.r16(ss, sp + 4), m.r16(ss, sp + 6), m.r16(ss, sp + 8)
        n, pts = (a, b) if a < 64 else (b, a)
        if os.environ.get('VDUMP') and self._vd != self._cur_rec:
            self._vd = self._cur_rec
            vp, nv = m.ds16(0x6c0), m.ds8(m.ds16(self._cur_rec)+1)
            print('  verts ' + ' '.join('%d,%d,%d' % (self.s32(m.ds32(vp+16*i)), self.s32(m.ds32(vp+16*i+4)), self.s32(m.ds32(vp+16*i+8))) for i in range(nv)), file=sys.stderr)
        print('  poly %04x %s' % (cw, ' '.join('%d,%d' % (self.s16(m.ds16(pts + 4 * i)), self.s16(m.ds16(pts + 4 * i + 2)))
                                             for i in range(n))), file=sys.stderr)
        return False

    def _sphere(self, m):
        if self.frame not in self.trace: return False
        ss, sp = m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)
        di = m.reg(UC_X86_REG_DI)
        print('  sphere %d %d r %d cw %04x v %d %d %d' % (self.s16(m.r16(ss, sp + 6)), self.s16(m.r16(ss, sp + 4)),
              self.s16(m.r16(ss, sp + 2)), m.r16(ss, sp), self.s32(m.ds32(di)), self.s32(m.ds32(di + 4)),
              self.s32(m.ds32(di + 8))), file=sys.stderr)
        return False

    def _horizon(self, m):
        if self.frame not in self.trace: return False
        cam = [self.s32(m.ds32(0xde46 + 4 * i)) for i in range(3)]
        print('frame %d cam %d %d %d hpr %d %d %d zoom %d' % ((self.frame,) + tuple(cam) + tuple(
            m.ds16(0xde52 + 2 * i) for i in range(3)) + (m.ds16(0xde5a),)), file=sys.stderr)
        v = m.ds16(0xde60)
        print('view frame %d stride %d n %d' % (m.ds32(v + 2), m.ds16(v + 6), m.ds16(v + 10)), file=sys.stderr)
        print('mat full %s noyaw %s' % ([self.s16(m.ds16(0xde66 + 2 * i)) for i in range(9)],
              [self.s16(m.ds16(0xde78 + 2 * i)) for i in range(9)]), file=sys.stderr)
        return False

    def s32(self, v): return v - (1 << 32) if v & 0x80000000 else v
    def s16(self, v): return v - 0x10000 if v & 0x8000 else v

    def desc_name(self, d):
        m = self.m
        p = m.ds16(d + 0x1e)
        n = m.rb(DGROUP, p, 9).split(b'\0')[0].decode('latin-1').lower()
        return n if re.fullmatch(r'[a-z0-9_]+', n) else '?'

    _vd = None
    _cur_rec = None

    def _draw_object(self, m):
        if self.frame not in self.trace: return False
        ss, sp = m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)
        rec, oo, os_ = m.r16(ss, sp + 2), m.r16(ss, sp + 4), m.r16(ss, sp + 6)
        self._cur_rec = rec
        d = m.r16(os_, oo)
        cam = [self.s32(m.ds32(0xde46 + 4 * i)) for i in range(3)]
        pos = [self.s32(m.r32(os_, oo + 6 + 4 * i)) for i in range(3)]
        model = m.ds16(rec)
        lod = 1 if model == m.ds16(d + 0x14) else 0 if model == m.ds16(d + 0x12) else -1
        v = [self.s16(m.ds16(rec + 6 + 2 * i)) for i in range(3)]
        print('obj %-8s rel %7d %6d %7d yaw %4d lod %d view %6d %6d %6d n%2d clip %x d %08x fl %04x' % (
            self.desc_name(d), (pos[0] - cam[0]) >> 8, (pos[1] - cam[1]) >> 8, (pos[2] - cam[2]) >> 8,
            0 if m.r16(os_, oo + 2) & 2 else m.r16(os_, oo + 0x12), lod, v[0], v[1], v[2], m.ds8(rec + 5), m.ds8(rec + 4), m.ds32(rec + 0xc),
            m.r16(os_, oo + 2)), file=sys.stderr)
        return False

    # far return from a hooked function with AX
    def ret(self, ax=None, dx=None):
        m = self.m
        ss, sp = m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)
        ip, cs = m.r16(ss, sp), m.r16(ss, sp + 2)
        m.setreg(UC_X86_REG_SP, sp + 4)
        if ax is not None: m.setreg(UC_X86_REG_AX, ax & 0xffff)
        if dx is not None: m.setreg(UC_X86_REG_DX, dx & 0xffff)
        m.setreg(UC_X86_REG_CS, cs)
        m.setreg(UC_X86_REG_IP, ip)

    def caller(self):
        m = self.m
        ss, sp = m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)
        return m.r16(ss, sp + 2), m.r16(ss, sp)

    def arg(self, i):
        m = self.m
        ss, sp = m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)
        return m.r16(ss, sp + 4 + 2 * i)

    def _getkey(self, m):
        cs, ip = self.caller()
        if self.in_flight:
            k = self.frame_keys.pop(0) if self.frame_keys else 0
        elif (cs, ip) == (0x2cc5, 0x0086) and self.keys:
            k = self.keys.pop(0)
            if self.verbose: print('key %04x' % k, file=sys.stderr)
        else:
            k = 0
            if (cs, ip) == (0x2cc5, 0x0086) and not self.keys:
                print('emugame: key script ended in a key wait', file=sys.stderr)
                self.done = True
                return True
        self.ret(k)
        return False

    def _palette(self, m):
        m.pal8 = m.rb(self.arg(1), self.arg(0), 768)
        return False

    def _rand_bits(self, m):
        if not self.picks: return False
        if not self.mission_started and self.caller() == (0x1068, 0x4378):
            return False  # the player's brain before mission_init: the port has no such call
        n = self.arg(0)
        v = self.picks.pop(0)
        if self.verbose: print('pick bits(%d)=%d from %04x:%04x' % ((n, v) + self.caller()), file=sys.stderr)
        self.ret(v & ((1 << n) - 1))
        return False

    def _rand_bit(self, m):
        if not self.picks: return False
        if self.verbose: print('pick bit from %04x:%04x' % self.caller(), file=sys.stderr)
        self.ret(self.picks.pop(0) & 1)
        return False

    def _random(self, m):
        if not self.picks: return False
        n = self.arg(0)
        v = self.picks.pop(0)
        if self.verbose: print('pick random(%d)=%d from %04x:%04x' % ((n, v) + self.caller()), file=sys.stderr)
        self.ret(v % n if n else 0)
        return False

    def _srand(self, m):
        if self.reseed:
            # mission_init: seed = rand16 ^ BIOS ticks ^ idle count; the port passes ticks 0
            self.reseed = False
            if self.verbose: print('reseed (picks left %d)' % len(self.picks), file=sys.stderr)
            m.w16(DGROUP, 0x796, self.seed_val or 1)
            self.ret()
        return False

    def _mission_init(self, m):
        self.reseed = True
        self.mission_started = True
        return False

    def _game_main(self, m):
        m.w8(DGROUP, 0xd8, 0)   # no title sequence, no protection quiz (the port starts at the roster)
        m.w8(DGROUP, 0xd9, 0)
        return False

    def _clock_reset(self, m):
        if self.mission_started and not self.in_flight:
            self.in_flight = True
            m.timer_on = False
        return False

    mission_started = False

    def _clock_tick(self, m):
        if not self.in_flight: return False
        # A000 now holds the frame presented last (gfx_present copies the back buffer)
        for k, a in self.flight.get(self.frame, []):
            if k == 'shot': m.save_ppm(a)
        if self.on_frame and self.frame >= 0: self.on_frame(self)
        self.frame += 1
        for kind, arg in self.flight.get(self.frame, []):
            if kind == 'key': self.frame_keys.append(arg)
            elif kind == 'stick':
                m.w16(DGROUP, 0xd95c, arg[0])
                m.w16(DGROUP, 0xd95e, arg[1])
            elif kind == 'end': self.done = True
        m.w16(DGROUP, 0xe605, (m.ds16(0xe605) + self.ticks) & 0xffff)
        if self.done: return True
        return False

    def _present(self, m):
        return False

    seed_val = 0

    def run(self, max_blocks=None):
        m = self.m
        while True:
            r = m.run(max_blocks=max_blocks)
            if r == 'exit' or self.done or r == 'limit':
                return r
            # a hook asked to stop: nothing else to do but continue
            if r == 'ret':
                return r


def load_flight(path):
    ev = []
    if not path: return ev
    for line in open(path):
        line = line.split('#')[0].split()
        if len(line) < 2: continue
        fr = int(line[0])
        if line[1] == 'key': ev.append((fr, 'key', keycode(line[2])))
        elif line[1] == 'shot': ev.append((fr, 'shot', line[2]))
        elif line[1] == 'end': ev.append((fr, 'end', None))
        elif line[1] == 'stick': ev.append((fr, 'stick', (int(line[2]), int(line[3]))))
    return ev


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--keys', default='')
    ap.add_argument('--picks', default='')
    ap.add_argument('--flight')
    ap.add_argument('--ticks', type=int, default=6)
    ap.add_argument('--shot')
    ap.add_argument('--max-blocks', type=int)
    ap.add_argument('-v', action='store_true')
    ap.add_argument('--trace', default='', help='frames whose draw list is printed (like RDEBUG)')
    a = ap.parse_args()
    keys = [keycode(k) for k in a.keys.split(',') if k]
    picks = [int(p, 0) for p in a.picks.split(',') if p]
    g = Game(keys, picks, load_flight(a.flight), a.ticks, verbose=a.v)
    g.trace = set(int(x) for x in a.trace.split(',') if x)
    try:
        r = g.run(a.max_blocks)
    finally:
        if a.shot: g.m.save_ppm(a.shot)
        if a.v:
            for l in g.m.log[-40:]: print(l, file=sys.stderr)
    print('emugame: %s after %d blocks, frame %d' % (r, g.m.blocks, g.frame), file=sys.stderr)


if __name__ == '__main__':
    main()
