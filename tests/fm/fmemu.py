"""Run the original SU25 flight model (seg 34b6) under unicorn (tests/fm/fmtrace.py).

Image (SU25_UNP.EXE load module) at linear 0 => Ghidra seg S runs at real seg S-0x1000.
External far calls with side effects outside the FM are stubbed (hooks); math, trig,
angle_norm, random, matrices run natively."""
import struct, os
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR
from unicorn.x86_const import *

EXE = os.environ.get('SU25_UNP', '/home/paran01d/Projects/sturmovik/build/re/SU25_UNP.EXE')
DSEG = 0x31d7
FMCS = 0x24b6
FMSEG = 0x6000      # FM block at FMSEG:0000
FMEOFF = 0x0400     # .fme blob at FMSEG:0400
OBJSEG = 0x6100     # player object at OBJSEG:0000, brain at OBJSEG:0100
BRAIN = 0x0100
STUB = 0x9F000      # far return target (HLT)
SPTOP = 0xEF40

def R(gseg, off):
    return (gseg - 0x1000) * 16 + off

img = open(EXE, 'rb').read()[0x2340:]


class FMEmu:
    def __init__(self):
        u = Uc(UC_ARCH_X86, UC_MODE_16)
        u.mem_map(0, 0x100000)
        u.mem_write(0, img)
        u.mem_write(STUB, b'\xf4')
        self.u = u
        self.calls = []
        # stub values (set by the test before a run)
        self.runway_a = 0x7fffffff    # 1068:7d7e
        self.runway_b = 0x7fffffff    # 1068:7c52
        self.home = 0                 # 1068:7cdb
        self.collide = 0              # 32e6:014e result
        self.collide_args = None
        self.hitpt = None
        stubs = {
            R(0x1068, 0x7d7e): ('cdecl', lambda: self.runway_a & 0xffffffff, 'runway_a'),
            R(0x1068, 0x7c52): ('cdecl', lambda: self.runway_b & 0xffffffff, 'runway_b'),
            R(0x1068, 0x7cdb): ('cdecl', lambda: self.home, 'home'),
            R(0x1068, 0xb849): ('pascal4', lambda: 0, 'msg4'),
            R(0x1068, 0xb85d): ('pascal4', lambda: 0, 'msgn'),
            R(0x32e6, 0x014e): ('cdecl', self._collide, 'collide'),
        }
        for a in (0x030a, 0x0341, 0x03b2, 0x0378, 0x04dc):
            stubs[R(0x3402, a)] = ('cdecl', lambda: 0, 'sfx%04x' % a)
        self.stubs = stubs
        for a in stubs:
            u.hook_add(UC_HOOK_CODE, self._stub, begin=a, end=a)
        u.hook_add(UC_HOOK_INTR, self._intr)
        # globals
        self.wfar(0x011c, OBJSEG, 0)
        self.ws(0x00ec, OBJSEG)
        self.ws(0xe462, BRAIN)

    # ---- memory helpers
    def ws(self, off, v, seg=DSEG):
        self.u.mem_write(seg * 16 + off, struct.pack('<H', v & 0xffff))

    def wl(self, off, v, seg=DSEG):
        self.u.mem_write(seg * 16 + off, struct.pack('<I', v & 0xffffffff))

    def wb(self, off, v, seg=DSEG):
        self.u.mem_write(seg * 16 + off, bytes([v & 0xff]))

    def rs(self, off, seg=DSEG):
        return struct.unpack('<H', self.u.mem_read(seg * 16 + off, 2))[0]

    def rl(self, off, seg=DSEG):
        return struct.unpack('<I', self.u.mem_read(seg * 16 + off, 4))[0]

    def rb(self, off, seg=DSEG):
        return self.u.mem_read(seg * 16 + off, 1)[0]

    def wfar(self, off, seg, o):
        self.ws(off, o); self.ws(off + 2, seg)

    def rd(self, seg, off, n):
        return bytes(self.u.mem_read(seg * 16 + off, n))

    def wr(self, seg, off, b):
        self.u.mem_write(seg * 16 + off, bytes(b))

    # ---- stubs
    def _collide(self):
        """32e6:014e stub: cdecl far; [sp+4..] = args. The hit point goes through the near
        out pointer (arg 6); a hit object (self.collide != 0/-1) lives at OBJSEG:0x0200 with its
        model descriptor at DS:f840."""
        u = self.u
        sp = u.reg_read(UC_X86_REG_SP)
        args = struct.unpack('<13H', u.mem_read(DSEG * 16 + sp + 4, 26))
        self.collide_args = args
        if self.collide not in (0, -1, 0xffff) and self.hitpt is not None:
            u.mem_write(DSEG * 16 + args[5], struct.pack('<3i', *self.hitpt))
        return self.collide & 0xffff

    def _stub(self, u, addr, size, ud):
        kind, fn, name = self.stubs[addr]
        v = fn()
        self.calls.append(name)
        sp = u.reg_read(UC_X86_REG_SP)
        ss = u.reg_read(UC_X86_REG_SS)
        ip, cs = struct.unpack('<HH', u.mem_read(ss * 16 + sp, 4))
        if kind == 'near':
            cs = u.reg_read(UC_X86_REG_CS); sp += 2
        else:
            sp += 4
        if kind == 'pascal4':
            sp += 4
        u.reg_write(UC_X86_REG_SP, sp)
        u.reg_write(UC_X86_REG_AX, v & 0xffff)
        u.reg_write(UC_X86_REG_DX, (v >> 16) & 0xffff)
        u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_IP, ip)

    def _intr(self, u, intno, ud):
        cs = u.reg_read(UC_X86_REG_CS); ip = u.reg_read(UC_X86_REG_IP)
        raise RuntimeError('int %d at %04x:%04x' % (intno, cs + 0x1000, ip))

    # ---- calls
    def _go(self, cs, ip, until):
        u = self.u
        u.reg_write(UC_X86_REG_CS, cs)
        u.reg_write(UC_X86_REG_IP, ip)
        u.emu_start(cs * 16 + ip, until, count=20_000_000)
        cs2 = u.reg_read(UC_X86_REG_CS); ip2 = u.reg_read(UC_X86_REG_IP)
        if cs2 * 16 + ip2 != until:
            raise RuntimeError('stopped at %04x:%04x' % (cs2 + 0x1000, ip2))

    def _setup_stack(self, words):
        u = self.u
        u.reg_write(UC_X86_REG_DS, DSEG)
        u.reg_write(UC_X86_REG_ES, DSEG)
        u.reg_write(UC_X86_REG_SS, DSEG)
        sp = SPTOP
        for w in reversed(words):        # words[0] ends at the lowest address
            sp -= 2
            u.mem_write(DSEG * 16 + sp, struct.pack('<H', w & 0xffff))
        u.reg_write(UC_X86_REG_SP, sp)
        u.reg_write(UC_X86_REG_BP, 0)

    def call_far(self, gseg, off, stackwords=()):
        """cdecl far: stackwords in memory order (first = [bp+6])."""
        self._setup_stack([0, STUB >> 4] + list(stackwords))
        self._go(gseg - 0x1000, off, STUB)
        return self.u.reg_read(UC_X86_REG_AX) | self.u.reg_read(UC_X86_REG_DX) << 16

    def call_near(self, off, stackwords=()):
        """near call in seg 34b6; return to 34b6:0e53 (an otherwise-unused RET)."""
        ret = 0x0e53
        self._setup_stack([ret] + list(stackwords))
        self._go(FMCS, off, FMCS * 16 + ret)
        return self.u.reg_read(UC_X86_REG_AX) | self.u.reg_read(UC_X86_REG_DX) << 16

    # ---- FM specific
    def set_fm_ptr(self):
        self.wfar(0xe77e, FMSEG, 0)

    def block(self):
        return self.rd(FMSEG, 0, 0x2ba)

    def set_block(self, b):
        self.wr(FMSEG, 0, b)

    def obj(self):
        return self.rd(OBJSEG, 0, 0x18)

    def set_obj(self, b):
        self.wr(OBJSEG, 0, b)
