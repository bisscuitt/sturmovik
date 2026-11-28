"""A minimal DOS PC for running the original SU25.EXE under unicorn (tests/render).

The unpacked EXE (tools/unexepack.py; build/re/SU25_NOPROT.EXE has the protection patched out)
is loaded at segment 0x1000 with its relocations applied, so every real address equals the
Ghidra address used in docs/re (1ec0:3e5a is CS=0x1ec0, DS = 0x41d7).

What is emulated:
  - DOS: INT 21h file I/O on a private copy of the game directory (case-insensitive names),
    a real MCB chain for memory (48h/49h/4Ah, the game walks it), vectors, findfirst, DTA
  - BIOS: INT 10h (mode 13h, VGA detection), 11h/12h/15h/16h/1Ah/33h (no mouse)
  - ports: VGA DAC (3C8/3C9, the palette is kept), 3DA retrace toggling, PIT divisor (rate of
    INT 8), PIC EOI, keyboard 60h/61h, joystick 201h (absent), AdLib 388h (absent)
  - hardware interrupts: INT 8 at the PIT rate in "virtual time" (basic blocks), delivered
    through the game's own vectors; divide errors go to the game's INT 0 handler
Everything is deterministic: the same inputs give the same run.
"""
import ctypes
import os
import struct

from unicorn import (Uc, UcError, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INTR, UC_HOOK_INSN,
                     UC_HOOK_BLOCK, UC_HOOK_CODE)
from unicorn.x86_const import *

LOADSEG = 0x1000
PSPSEG = 0x0FF0
ENVSEG = 0x0FE0
BIOSSEG = 0xF000
DGROUP = 0x41d7
TOPSEG = 0xA000
DTA_DEFAULT = (PSPSEG, 0x80)


def lin(seg, off):
    return ((seg & 0xffff) << 4) + (off & 0xffff)


class DosExit(Exception):
    pass


class Machine:
    def __init__(self, exe, gamedir, args=b'', blocks_per_tick=40000):
        self.u = u = Uc(UC_ARCH_X86, UC_MODE_16)
        u.mem_map(0, 0x110000)
        self.dir = gamedir
        self.files = {}
        self.next_handle = 5
        self.dta = DTA_DEFAULT
        self.find = None
        self.palette = bytearray(768)
        self.dac_w = 0
        self.dac_r = 0
        self.pit_div = 0x10000
        self.pit_lohi = 0
        self.pit_latch = 0
        self.blocks = 0
        self.blocks_per_tick = blocks_per_tick  # blocks per 18.2 Hz tick at divisor 0x10000
        self.next_irq = blocks_per_tick
        self.timer_on = True
        self.pending_stop = None
        self.key_hook = None
        self.port60 = 0
        self.retrace = 0
        self.code_hooks = {}
        self.log = []
        self.exited = None
        self._load(exe, args)
        u.hook_add(UC_HOOK_INTR, self._intr)
        u.hook_add(UC_HOOK_INSN, self._in, None, 1, 0, UC_X86_INS_IN)
        u.hook_add(UC_HOOK_INSN, self._out, None, 1, 0, UC_X86_INS_OUT)
        u.hook_add(UC_HOOK_BLOCK, self._block)
        self._ctx0 = self._ctx_raw(u.context_save())

    # ------------------------------------------------------------------ memory
    def rb(self, seg, off, n): return bytes(self.u.mem_read(lin(seg, off), n))
    def r8(self, seg, off): return self.u.mem_read(lin(seg, off), 1)[0]
    def r16(self, seg, off): return struct.unpack('<H', self.u.mem_read(lin(seg, off), 2))[0]
    def r32(self, seg, off): return struct.unpack('<I', self.u.mem_read(lin(seg, off), 4))[0]
    def wb(self, seg, off, b): self.u.mem_write(lin(seg, off), bytes(b))
    def w8(self, seg, off, v): self.u.mem_write(lin(seg, off), bytes([v & 0xff]))
    def w16(self, seg, off, v): self.u.mem_write(lin(seg, off), struct.pack('<H', v & 0xffff))
    def w32(self, seg, off, v): self.u.mem_write(lin(seg, off), struct.pack('<I', v & 0xffffffff))
    def ds8(self, off): return self.r8(DGROUP, off)
    def ds16(self, off): return self.r16(DGROUP, off)
    def ds32(self, off): return self.r32(DGROUP, off)

    def reg(self, r): return self.u.reg_read(r)
    def setreg(self, r, v): self.u.reg_write(r, v)

    def _mcb(self, seg, kind, owner, size):
        self.wb(seg, 0, bytes([kind]) + struct.pack('<HH', owner, size) + b'\0' * 11)

    def _load(self, exe, args):
        d = open(exe, 'rb').read()
        hdr = struct.unpack('<14H', d[:28])
        nreloc, hpar = hdr[3], hdr[4]
        size = hdr[2] * 512 - (512 - hdr[1] if hdr[1] else 0)
        img = bytearray(d[hpar * 16:size])
        for i in range(nreloc):
            o, s = struct.unpack_from('<HH', d, hdr[12] + 4 * i)
            a = s * 16 + o
            v = struct.unpack_from('<H', img, a)[0]
            struct.pack_into('<H', img, a, (v + LOADSEG) & 0xffff)
        self.u.mem_write(LOADSEG * 16, bytes(img))
        # BIOS stubs: IRET for every vector, a real INT 8 handler (BDA tick + EOI) and INT 9 (EOI)
        stub = bytearray(b'\xcf' * 0x400)
        i8 = bytes.fromhex('50 1e 31c0 8ed8 8306 6c04 01 8316 6e04 00 b020 e620 1f 58 cf'.replace(' ', ''))
        i9 = bytes.fromhex('50 e460 b020 e620 58 cf'.replace(' ', ''))
        stub[0x200:0x200 + len(i8)] = i8
        stub[0x240:0x240 + len(i9)] = i9
        stub[0x3f0] = 0xf4  # HLT: return sentinel for call_far
        self.wb(BIOSSEG, 0, stub)
        for n in range(256):
            self.w16(0, n * 4, n)
            self.w16(0, n * 4 + 2, BIOSSEG)
        self.w16(0, 8 * 4, 0x200)
        self.w16(0, 9 * 4, 0x240)
        # BDA
        self.w16(0x40, 0x10, 0x0021)     # equipment
        self.w16(0x40, 0x13, 640)
        self.w8(0x40, 0x49, 3)
        self.w16(0x40, 0x4a, 80)
        self.w8(0x40, 0x84, 24)
        # DOS list of lists at 0060:0010, first MCB word at -2
        self.w16(0x60, 0x0e, ENVSEG - 1)
        # MCBs: environment, program (PSP), then free to A000
        env = b'PATH=C:\\\0COMSPEC=C:\\COMMAND.COM\0\0\x01\0C:\\SU25\\SU25.EXE\0'
        self._mcb(ENVSEG - 1, 0x4d, PSPSEG, PSPSEG - 1 - ENVSEG)
        self.wb(ENVSEG, 0, env)
        self._mcb(PSPSEG - 1, 0x5a, PSPSEG, TOPSEG - PSPSEG)
        psp = bytearray(256)
        psp[0:2] = b'\xcd\x20'
        struct.pack_into('<H', psp, 2, TOPSEG)
        struct.pack_into('<H', psp, 0x2c, ENVSEG)
        for i in range(20): psp[0x18 + i] = 0xff
        psp[0x18:0x1d] = bytes([1, 1, 1, 0, 2])
        struct.pack_into('<HI', psp, 0x32, 20, PSPSEG << 16 | 0x18)
        a = args if isinstance(args, bytes) else args.encode()
        psp[0x80] = len(a)
        psp[0x81:0x81 + len(a)] = a
        psp[0x81 + len(a)] = 0x0d
        self.wb(PSPSEG, 0, psp)
        u = self.u
        u.reg_write(UC_X86_REG_DS, PSPSEG)
        u.reg_write(UC_X86_REG_ES, PSPSEG)
        u.reg_write(UC_X86_REG_SS, (hdr[7] + LOADSEG) & 0xffff)
        u.reg_write(UC_X86_REG_SP, hdr[8])
        u.reg_write(UC_X86_REG_CS, (hdr[11] + LOADSEG) & 0xffff)
        u.reg_write(UC_X86_REG_IP, hdr[10])
        u.reg_write(UC_X86_REG_EFLAGS, 0x202)

    # ------------------------------------------------------------------ MCB allocator
    def _chain(self):
        seg = ENVSEG - 1
        while True:
            k = self.r8(seg, 0)
            yield seg, k, self.r16(seg, 1), self.r16(seg, 3)
            if k == 0x5a or seg >= TOPSEG: return
            seg += self.r16(seg, 3) + 1

    def _merge(self):
        segs = list(self._chain())
        i = 0
        while i < len(segs) - 1:
            s, k, o, n = segs[i]
            s2, k2, o2, n2 = segs[i + 1]
            if o == 0 and o2 == 0:
                self._mcb(s, k2, 0, n + n2 + 1)
                segs[i] = (s, k2, 0, n + n2 + 1)
                del segs[i + 1]
            else:
                i += 1

    def dos_alloc(self, paras):
        self._merge()
        best = 0
        for s, k, o, n in self._chain():
            if o == 0:
                if n >= paras:
                    if n > paras:
                        self._mcb(s + paras + 1, k, 0, n - paras - 1)
                        k = 0x4d
                    self._mcb(s, k, PSPSEG, paras)
                    return s + 1, 0
                best = max(best, n)
        return None, best

    def dos_free(self, seg):
        self.w16(seg - 1, 1, 0)
        self._merge()

    def dos_resize(self, seg, paras):
        m = seg - 1
        k, n = self.r8(m, 0), self.r16(m, 3)
        if paras <= n:
            if paras < n:
                self._mcb(m + paras + 1, k, 0, n - paras - 1)
                self._mcb(m, 0x4d, self.r16(m, 1), paras)
            self._merge()
            return True, paras
        # grow into a following free block
        if k != 0x5a:
            nx = m + n + 1
            if self.r16(nx, 1) == 0:
                tot = n + 1 + self.r16(nx, 3)
                k2 = self.r8(nx, 0)
                if tot >= paras:
                    self._mcb(m, k2, self.r16(m, 1), tot)
                    return self.dos_resize(seg, paras)
                return False, tot
        return False, n

    # ------------------------------------------------------------------ interrupts
    def push16(self, v):
        sp = (self.reg(UC_X86_REG_SP) - 2) & 0xffff
        self.setreg(UC_X86_REG_SP, sp)
        self.w16(self.reg(UC_X86_REG_SS), sp, v)

    def vector(self, n, ret_cs, ret_ip, flags=None):
        """enter the handler of vector n as the CPU would (flags, cs, ip pushed)."""
        if flags is None: flags = self.reg(UC_X86_REG_EFLAGS)
        self.push16(flags & 0xffff)
        self.push16(ret_cs)
        self.push16(ret_ip)
        self.setreg(UC_X86_REG_EFLAGS, flags & ~0x300)
        self.setreg(UC_X86_REG_CS, self.r16(0, n * 4 + 2))
        self.setreg(UC_X86_REG_IP, self.r16(0, n * 4))

    def _cf(self, on):
        f = self.reg(UC_X86_REG_EFLAGS)
        self.setreg(UC_X86_REG_EFLAGS, (f | 1) if on else (f & ~1))

    def _intr(self, u, intno, ud):
        cs, ip = self.reg(UC_X86_REG_CS), self.reg(UC_X86_REG_IP)
        op = self.rb(cs, ip, 2)
        isdiv = op[0] in (0xf6, 0xf7) and (op[1] >> 3) & 7 in (6, 7)
        if intno == 0 or (intno == 8 and isdiv and self.r8(cs, ip - 2) != 0xcd):
            # divide error (unicorn reports a repeated #DE as #DF): IP is on the DIV/IDIV,
            # which is what a 286+ pushes
            if not isdiv:
                raise RuntimeError('#DE with IP not on a DIV at %04x:%04x' % (cs, ip))
            # register writes made here do not survive an exception: enter the handler from run()
            self.pending_div = (cs, ip)
            u.emu_stop()
            return
        if intno in (1, 3, 4, 5, 6, 7) or intno == 8 and self.r8(cs, ip - 2) != 0xcd:
            raise RuntimeError('cpu exception %d at %04x:%04x' % (intno, cs, ip))
        # software INT n: IP is past the instruction. Game-installed vectors are entered,
        # BIOS/DOS ones are emulated here.
        vseg = self.r16(0, intno * 4 + 2)
        if vseg != BIOSSEG:
            self.vector(intno, cs, ip)
            return
        h = getattr(self, 'int%02x' % intno, None)
        if h is None:
            raise RuntimeError('INT %02xh AX=%04x at %04x:%04x' % (intno, self.reg(UC_X86_REG_AX), cs, ip - 2))
        h()

    # BIOS
    def int10(self):
        ax = self.reg(UC_X86_REG_AX); ah = ax >> 8
        if ah == 0x00:
            self.w8(0x40, 0x49, ax & 0x7f)
        elif ah == 0x0f:
            self.setreg(UC_X86_REG_AX, 0x2800 | self.r8(0x40, 0x49))
            self.setreg(UC_X86_REG_BX, self.reg(UC_X86_REG_BX) & 0xff)
        elif ah == 0x1a:
            self.setreg(UC_X86_REG_AX, 0x001a)
            self.setreg(UC_X86_REG_BX, 0x0008)
        elif ah == 0x12:
            self.setreg(UC_X86_REG_BX, 0x0003)
            self.setreg(UC_X86_REG_CX, 0x0009)
        elif ah == 0x10:
            al = ax & 0xff
            if al == 0x12:  # set block of DAC registers ES:DX
                es, dx = self.reg(UC_X86_REG_ES), self.reg(UC_X86_REG_DX)
                bx, cx = self.reg(UC_X86_REG_BX), self.reg(UC_X86_REG_CX)
                d = self.rb(es, dx, cx * 3)
                self.palette[bx * 3:bx * 3 + cx * 3] = d
        elif ah in (0x01, 0x02, 0x03, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0e, 0x11, 0x13):
            pass
        else:
            raise RuntimeError('INT 10h AX=%04x' % ax)

    def int11(self): self.setreg(UC_X86_REG_AX, 0x0021)
    def int12(self): self.setreg(UC_X86_REG_AX, 640)

    def int15(self):
        self._cf(True)
        self.setreg(UC_X86_REG_AX, (self.reg(UC_X86_REG_AX) & 0xff) | 0x8600)

    def int16(self):
        ah = self.reg(UC_X86_REG_AX) >> 8
        k = self.key_hook('bios') if self.key_hook else 0
        if ah in (0, 0x10):
            self.setreg(UC_X86_REG_AX, k or 0x1c0d)
        elif ah in (1, 0x11):
            f = self.reg(UC_X86_REG_EFLAGS)
            self.setreg(UC_X86_REG_EFLAGS, (f & ~0x40) if k else (f | 0x40))
            self.setreg(UC_X86_REG_AX, k)
        elif ah in (2, 0x12):
            self.setreg(UC_X86_REG_AX, 0)
        else:
            raise RuntimeError('INT 16h AH=%02x' % ah)

    def int1a(self):
        ah = self.reg(UC_X86_REG_AX) >> 8
        if ah == 0:
            t = self.r32(0x40, 0x6c)
            self.setreg(UC_X86_REG_CX, t >> 16)
            self.setreg(UC_X86_REG_DX, t & 0xffff)
            self.setreg(UC_X86_REG_AX, 0)
        elif ah in (2, 4):
            self.setreg(UC_X86_REG_CX, 0x1200 if ah == 2 else 0x1991)
            self.setreg(UC_X86_REG_DX, 0x0000 if ah == 2 else 0x0101)
            self._cf(False)
        else:
            raise RuntimeError('INT 1Ah AH=%02x' % ah)

    def int33(self): self.setreg(UC_X86_REG_AX, 0)

    # DOS
    def _str(self, seg, off):
        s = b''
        while True:
            c = self.r8(seg, off)
            if not c: return s.decode('latin-1')
            s += bytes([c]); off += 1

    def _path(self, name):
        name = name.replace('\\', '/').split('/')[-1]
        if ':' in name: name = name.split(':')[-1]
        for f in os.listdir(self.dir):
            if f.lower() == name.lower():
                return os.path.join(self.dir, f)
        return os.path.join(self.dir, name.upper())

    def _ok(self, ax=None):
        if ax is not None: self.setreg(UC_X86_REG_AX, ax)
        self._cf(False)

    def _err(self, code):
        self.setreg(UC_X86_REG_AX, code)
        self._cf(True)

    def int20(self): raise DosExit(0)

    def int21(self):
        ax = self.reg(UC_X86_REG_AX); ah = ax >> 8; al = ax & 0xff
        bx, cx, dx = self.reg(UC_X86_REG_BX), self.reg(UC_X86_REG_CX), self.reg(UC_X86_REG_DX)
        ds, es = self.reg(UC_X86_REG_DS), self.reg(UC_X86_REG_ES)
        if ah == 0x30:
            self.setreg(UC_X86_REG_AX, 0x0005); self.setreg(UC_X86_REG_BX, 0); self.setreg(UC_X86_REG_CX, 0)
        elif ah == 0x4a:
            ok, n = self.dos_resize(es, bx)
            if ok: self._ok()
            else: self.setreg(UC_X86_REG_BX, n); self._err(8)
        elif ah == 0x48:
            s, best = self.dos_alloc(bx)
            if s: self._ok(s)
            else: self.setreg(UC_X86_REG_BX, best); self._err(8)
        elif ah == 0x49:
            self.dos_free(es); self._ok()
        elif ah == 0x35:
            self.setreg(UC_X86_REG_BX, self.r16(0, al * 4))
            self.setreg(UC_X86_REG_ES, self.r16(0, al * 4 + 2))
        elif ah == 0x25:
            self.w16(0, al * 4, dx); self.w16(0, al * 4 + 2, ds)
        elif ah == 0x52:
            self.setreg(UC_X86_REG_ES, 0x60); self.setreg(UC_X86_REG_BX, 0x10)
        elif ah == 0x19:
            self.setreg(UC_X86_REG_AX, (ax & 0xff00) | 2)
        elif ah == 0x0e:
            self.setreg(UC_X86_REG_AX, (ax & 0xff00) | 5)
        elif ah == 0x47:
            self.wb(ds, self.reg(UC_X86_REG_SI), b'SU25\0'); self._ok()
        elif ah == 0x3b:
            self._ok()
        elif ah == 0x1a:
            self.dta = (ds, dx)
        elif ah == 0x2f:
            self.setreg(UC_X86_REG_ES, self.dta[0]); self.setreg(UC_X86_REG_BX, self.dta[1])
        elif ah in (0x3d, 0x3c):
            name = self._str(ds, dx)
            p = self._path(name)
            try:
                if ah == 0x3c: f = open(p, 'w+b')
                elif (al & 3) == 0: f = open(p, 'rb')
                else: f = open(p, 'r+b')
            except OSError:
                self.log.append('open fail ' + name)
                return self._err(2)
            h = self.next_handle; self.next_handle += 1
            self.files[h] = f
            self.log.append('open %s -> %d' % (name, h))
            self._ok(h)
        elif ah == 0x3e:
            f = self.files.pop(bx, None)
            if f: f.close()
            self._ok()
        elif ah == 0x3f:
            f = self.files.get(bx)
            if not f:
                if bx == 0: return self._ok(0)
                return self._err(6)
            d = f.read(cx)
            self.wb(ds, dx, d)
            self._ok(len(d))
        elif ah == 0x40:
            d = self.rb(ds, dx, cx)
            if bx in (1, 2):
                self.log.append('con: %r' % d)
                return self._ok(cx)
            f = self.files.get(bx)
            if not f: return self._err(6)
            f.write(d)
            self._ok(cx)
        elif ah == 0x42:
            f = self.files.get(bx)
            if not f: return self._err(6)
            off = (cx << 16) | dx
            if off & 0x80000000: off -= 1 << 32
            f.seek(off, al)
            p = f.tell()
            self.setreg(UC_X86_REG_DX, p >> 16)
            self._ok(p & 0xffff)
        elif ah == 0x41:
            try: os.unlink(self._path(self._str(ds, dx)))
            except OSError: pass
            self._ok()
        elif ah == 0x44:
            if al == 0:
                self.setreg(UC_X86_REG_DX, 0x80d3 if bx < 5 else 0x0002)
                self._ok()
            else:
                self._ok(0)
        elif ah == 0x4e or ah == 0x4f:
            if ah == 0x4e:
                pat = self._str(ds, dx).replace('\\', '/').split('/')[-1].lower()
                import fnmatch
                names = sorted(f for f in os.listdir(self.dir) if fnmatch.fnmatch(f.lower(), pat))
                self.find = names
            if not self.find: return self._err(18)
            n = self.find.pop(0)
            sz = os.path.getsize(os.path.join(self.dir, n))
            rec = bytearray(43)
            rec[0x15] = 0x20
            struct.pack_into('<I', rec, 0x1a, sz)
            nb = n.upper().encode()[:12]
            rec[0x1e:0x1e + len(nb)] = nb
            self.wb(self.dta[0], self.dta[1], rec)
            self._ok(0)
        elif ah == 0x2c:
            self.setreg(UC_X86_REG_CX, 0x0c00); self.setreg(UC_X86_REG_DX, 0)
        elif ah == 0x2a:
            self.setreg(UC_X86_REG_CX, 1991); self.setreg(UC_X86_REG_DX, 0x0101)
        elif ah == 0x4c:
            raise DosExit(al)
        elif ah in (0x06, 0x07, 0x08, 0x0b, 0x0c):
            self.setreg(UC_X86_REG_AX, ax & 0xff00)
        elif ah == 0x09 or ah == 0x02:
            pass
        elif ah == 0x0d:
            pass
        else:
            raise RuntimeError('INT 21h AX=%04x' % ax)

    # ------------------------------------------------------------------ ports
    def _in(self, u, port, size, ud):
        if port == 0x3da:
            self.retrace ^= 9
            return self.retrace
        if port == 0x3c9:
            v = self.palette[self.dac_r] if self.dac_r < 768 else 0
            self.dac_r += 1
            return v
        if port == 0x60: return self.port60
        if port == 0x61: return 0
        if port == 0x64: return 0
        if port == 0x201: return 0
        if port in (0x388, 0x389): return 0xff
        if port in (0x40, 0x42):
            self.pit_latch = (self.pit_latch - 37) & 0xffff
            return self.pit_latch & 0xff
        if port in (0x20, 0x21, 0xa0, 0xa1): return 0
        if port in (0x3c4, 0x3c5, 0x3ce, 0x3cf, 0x3d4, 0x3d5, 0x3cc, 0x3c7, 0x3c8): return 0
        self.log.append('in %x' % port)
        return 0xff

    def _out(self, u, port, size, value, ud):
        if port == 0x3c8:
            self.dac_w = (value & 0xff) * 3
            if size == 2:
                self.palette[self.dac_w % 768] = (value >> 8) & 0x3f; self.dac_w += 1
        elif port == 0x3c7:
            self.dac_r = (value & 0xff) * 3
        elif port == 0x3c9:
            if self.dac_w < 768: self.palette[self.dac_w] = value & 0x3f
            self.dac_w += 1
        elif port == 0x43:
            self.pit_lohi = 0
        elif port == 0x40:
            if self.pit_lohi == 0:
                self.pit_lo = value & 0xff; self.pit_lohi = 1
            else:
                d = self.pit_lo | (value & 0xff) << 8
                self.pit_div = d or 0x10000
                self.pit_lohi = 0

    # ------------------------------------------------------------------ run loop
    def _block(self, u, addr, size, ud):
        self.blocks += 1
        if self.timer_on and self.blocks >= self.next_irq:
            self.pending_stop = 'irq'
            u.emu_stop()

    def tick_interval(self):
        return max(1, self.blocks_per_tick * self.pit_div // 0x10000)

    def hook(self, seg, off, fn):
        """fn(machine) at seg:off; returning True stops the emulation (resumes at that address
        on the next run; the hook is then skipped once)."""
        a = lin(seg, off)
        self.code_hooks[a] = fn
        self.u.hook_add(UC_HOOK_CODE, self._code, a, a, a)

    def _code(self, u, addr, size, a):
        if self.skip_once == a:
            self.skip_once = None
            return
        if self.code_hooks[a](self):
            self.pending_stop = ('hook', a)
            u.emu_stop()

    skip_once = None
    pending_div = None
    _oe_off = None

    def _ctx_raw(self, c):
        return ctypes.string_at(c.context, c.size)

    def _reset_old_exception(self):
        """Unicorn hands exceptions to the hook instead of delivering them, so QEMU's
        env->old_exception is never reset: the 2nd #DE becomes a #DF and the 3rd a silent triple
        fault. Find the field (-1 at boot, 0 after a #DE) once and put -1 back after each #DE."""
        c = self.u.context_save()
        raw = bytearray(self._ctx_raw(c))
        if self._oe_off is None:
            cand = [o for o in range(0, len(raw) - 3, 4)
                    if struct.unpack_from('<i', self._ctx0, o)[0] == -1 and struct.unpack_from('<i', raw, o)[0] in (0, 8)]
            if not cand: raise RuntimeError('old_exception not found')
            self._oe_off = cand[-1] if 5536 not in cand else 5536
        struct.pack_into('<i', raw, self._oe_off, -1)
        ctypes.memmove(c.context, bytes(raw), len(raw))
        self.u.context_restore(c)

    def run(self, until=None, max_blocks=None):
        """run until a hook asks to stop. Returns the stop reason."""
        u = self.u
        limit = self.blocks + max_blocks if max_blocks else None
        while True:
            self.pending_stop = None
            cs, ip = self.reg(UC_X86_REG_CS), self.reg(UC_X86_REG_IP)
            try:
                u.emu_start(lin(cs, ip), 0x200000)
            except UcError as e:
                cs, ip = self.reg(UC_X86_REG_CS), self.reg(UC_X86_REG_IP)
                raise RuntimeError('%s at %04x:%04x' % (e, cs, ip))
            except DosExit as e:
                self.exited = e.args[0]
                return 'exit'
            if limit and self.blocks >= limit:
                return 'limit'
            if self.pending_stop == 'irq':
                self.next_irq = self.blocks + self.tick_interval()
                if self.reg(UC_X86_REG_EFLAGS) & 0x200:
                    cs, ip = self.reg(UC_X86_REG_CS), self.reg(UC_X86_REG_IP)
                    self.vector(8, cs, ip)
                continue
            if self.pending_div:
                cs, ip = self.pending_div
                self.pending_div = None
                self._reset_old_exception()
                self.setreg(UC_X86_REG_CS, cs)
                self.setreg(UC_X86_REG_IP, ip)
                self.vector(0, cs, ip)
                continue
            if isinstance(self.pending_stop, tuple):
                self.skip_once = self.pending_stop[1]
                return self.pending_stop
            if self.exited is not None:
                return 'exit'
            cs, ip = self.reg(UC_X86_REG_CS), self.reg(UC_X86_REG_IP)
            if lin(cs, ip) == lin(BIOSSEG, 0x3f0):
                return 'ret'
            if limit and self.blocks >= limit:
                return 'limit'
            # unicorn returns early after some self-modifying code writes (project_vertex is
            # generated into the code segment): resume where it stopped
            if (cs, ip) == getattr(self, '_last_spurious', None):
                self._nspur += 1
                if self._nspur > 100:
                    raise RuntimeError('emulation stuck at %04x:%04x' % (cs, ip))
            else:
                self._last_spurious, self._nspur = (cs, ip), 0

    def screen(self):
        return self.rb(0xa000, 0, 64000)

    pal8 = None  # the 8-bit palette last given to the DAC (vga_set_palette256 2cc5:0205)

    def rgb(self, pix=None, pal=None):
        pix = self.screen() if pix is None else pix
        pal = self.palette if pal is None else pal
        p8 = self.pal8
        if p8 and all(p8[i] >> 2 == pal[i] for i in range(768)):
            # the same 8-bit values the port writes (palette.2), for exact comparisons
            lut = [bytes(p8[i * 3:i * 3 + 3]) for i in range(256)]
        else:
            lut = [bytes((min(255, pal[i * 3] * 255 // 63), min(255, pal[i * 3 + 1] * 255 // 63),
                          min(255, pal[i * 3 + 2] * 255 // 63))) for i in range(256)]
        return b''.join(lut[p] for p in pix)

    def save_ppm(self, path, pix=None, pal=None):
        with open(path, 'wb') as f:
            f.write(b'P6\n320 200\n255\n' + self.rgb(pix, pal))
