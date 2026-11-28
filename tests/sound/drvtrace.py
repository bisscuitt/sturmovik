"""Run an original sound driver (*DRIVE.DRV) under unicorn and log its port writes.

Reference for src/sound.c, which runs the same driver code on its own 8086 interpreter
(src/x86.c).  Same call sequence and the same log format ("tick reg value", see
sound_log_writes), so the two logs must be identical:

  python3 tests/sound/drvtrace.py --drv build/assets/ADLDRIVE.DRV --song build/assets/ADLRUSSI.SNG \
      --ticks 22000 > ref.log
  build/cmake/sturmovik --play-song --wav x.wav --log ours.log && cmp ref.log ours.log

The driver is loaded as sound_init 3402:0002 does (file at seg 0x1000, entry at
seg + ((hdrlen + 15) >> 4):0000) and called like call_driver_far 2cc5:060f, as a far cdecl
fn(int fn, int a, int b, int c) that returns with RETF.
"""
import argparse
import struct
import sys

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INSN, UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_INS_OUT, UC_X86_INS_IN, UC_X86_REG_AX, UC_X86_REG_CS,
                               UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_IP, UC_X86_REG_SP,
                               UC_X86_REG_SS)

DRV_SEG = 0x1000
SONG_SEG = 0x3000
STACK_SEG = 0x5000
STOP_CS, STOP_IP = 0xF000, 0xFFF0

SLOTS = {'adl': 0xB05, 'ibm': 0x415}
SONGPTR = {'adl': 0xECB, 'ibm': 0x754}


class Drv:
    def __init__(self, drv, kind):
        self.u = u = Uc(UC_ARCH_X86, UC_MODE_16)
        u.mem_map(0, 0x110000)
        u.mem_write(DRV_SEG * 16, drv)
        u.mem_write(STOP_CS * 16 + STOP_IP, b'\xf4')
        hdrlen = struct.unpack_from('<H', drv, 2)[0]
        self.entry = DRV_SEG + ((hdrlen + 15) >> 4)
        self.kind = kind
        self.tick = 0
        self.out = []
        self.opl_addr = 0
        self.pit_lo = 0
        self.pit_hi_next = False
        self.port61 = 0
        u.hook_add(UC_HOOK_INSN, self._out, None, 1, 0, UC_X86_INS_OUT)
        u.hook_add(UC_HOOK_INSN, self._in, None, 1, 0, UC_X86_INS_IN)

    def _in(self, u, port, size, user):
        if port == 0x61:
            return self.port61
        return 0 if port == 0x388 else 0xff

    def _out(self, u, port, size, value, user):
        vals = [(port, value & 0xff)]
        if size == 2:
            vals.append((port + 1, (value >> 8) & 0xff))
        for p, v in vals:
            if p == 0x388:
                self.opl_addr = v
            elif p == 0x389:
                self.out.append('%d %02x %02x' % (self.tick, self.opl_addr, v))
            elif p == 0x42:
                if not self.pit_hi_next:
                    self.pit_lo = v
                else:
                    self.out.append('%d 42 %04x' % (self.tick, self.pit_lo | v << 8))
                self.pit_hi_next = not self.pit_hi_next
            elif p == 0x43:
                if v & 0xc0 == 0x80:
                    self.pit_hi_next = False
            elif p == 0x61:
                if (v & 3) != (self.port61 & 3):
                    self.out.append('%d 61 %02x' % (self.tick, v & 3))
                self.port61 = v

    def call(self, fn, a=0, b=0, c=0):
        u = self.u
        u.reg_write(UC_X86_REG_SS, STACK_SEG)
        sp = 0xFFF0
        for w in (c, b, a, fn, STOP_CS, STOP_IP):
            sp -= 2
            u.mem_write(STACK_SEG * 16 + sp, struct.pack('<H', w & 0xffff))
        u.reg_write(UC_X86_REG_SP, sp)
        u.reg_write(UC_X86_REG_DS, 0x41d7)
        u.reg_write(UC_X86_REG_ES, 0x41d7)
        u.reg_write(UC_X86_REG_CS, self.entry)
        u.emu_start(self.entry * 16, STOP_CS * 16 + STOP_IP, count=5_000_000)
        cs, ip = u.reg_read(UC_X86_REG_CS), u.reg_read(UC_X86_REG_IP)
        if (cs, ip) != (STOP_CS, STOP_IP):
            raise RuntimeError('driver fn %#x did not return (%04x:%04x)' % (fn, cs, ip))
        return u.reg_read(UC_X86_REG_AX)

    def word(self, off):
        return struct.unpack('<H', self.u.mem_read(self.entry * 16 + off, 2))[0]

    def busy(self):
        return any(self.word(SLOTS[self.kind] + 2 * i) for i in range(4))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--drv', required=True)
    ap.add_argument('--song')
    ap.add_argument('--sfx', help='ID[,A,B]')
    ap.add_argument('--ticks', type=int, default=256 * 20)
    ap.add_argument('--loops', type=int, default=1)
    a = ap.parse_args()
    drv = open(a.drv, 'rb').read()
    kind = 'adl' if b'ADL' in a.drv.upper().encode() else 'ibm'
    d = Drv(drv, kind)
    d.call(0x12)
    if kind == 'adl':
        d.call(0x1e, 0, 6)
    loops, last = 0, 0
    if a.song:
        d.u.mem_write(SONG_SEG * 16, open(a.song, 'rb').read())
        d.call(0x16, 0, SONG_SEG)
    else:
        p = [int(x, 0) for x in a.sfx.split(',')] + [0, 0]
        d.call(0, p[0], p[1], p[2])
    tail = -1
    for t in range(a.ticks):
        d.call(6)
        if a.song:
            ptr = d.word(SONGPTR[kind])
            if ptr < last:
                loops += 1
            last = ptr
        d.tick += 1
        end = loops >= a.loops if a.song else not d.busy()
        if end and tail < 0:
            tail = 0
        if tail >= 0:
            tail += 1
            if tail > 128:
                break
    if a.song:
        d.call(0x18, 0, SONG_SEG)
    for _ in range(64):
        d.call(6)
        d.tick += 1
    # sound_shutdown is not part of the comparison
    sys.stdout.write('\n'.join(d.out) + '\n')


if __name__ == '__main__':
    main()
