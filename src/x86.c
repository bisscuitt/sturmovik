/* Minimal 16-bit real-mode x86 interpreter: see x86.h. */
#include "x86.h"

#include <stdlib.h>
#include <string.h>

#define CF 0x0001
#define PF 0x0004
#define AF 0x0010
#define ZF 0x0040
#define SF 0x0080
#define TF 0x0100
#define IF 0x0200
#define DF 0x0400
#define OF 0x0800

#define STOP_CS 0xf000
#define STOP_IP 0xfff0

bool x86_init(x86 *c)
{
    memset(c, 0, sizeof *c);
    c->mem = calloc(1, X86_MEM_SIZE);
    c->flags = 0x0002;
    return c->mem != NULL;
}

void x86_free(x86 *c)
{
    free(c->mem);
    c->mem = NULL;
}

/* ---- memory ---- */
static inline bool chk(x86 *c, uint32_t a, bool wr)
{
    if (c->memchk && !c->memchk(c->user, a, wr)) {
        c->error = 5;
        return false;
    }
    return true;
}
static inline uint8_t rb(x86 *c, uint32_t a)
{
    a &= 0xfffff;
    return chk(c, a, false) ? c->mem[a] : 0;
}
static inline void wb(x86 *c, uint32_t a, uint8_t v)
{
    a &= 0xfffff;
    if (chk(c, a, true)) c->mem[a] = v;
}
static inline uint16_t rw(x86 *c, uint16_t seg, uint16_t off)
{
    return (uint16_t)(rb(c, x86_lin(seg, off)) | rb(c, x86_lin(seg, (uint16_t)(off + 1))) << 8);
}
static inline void ww(x86 *c, uint16_t seg, uint16_t off, uint16_t v)
{
    wb(c, x86_lin(seg, off), (uint8_t)v);
    wb(c, x86_lin(seg, (uint16_t)(off + 1)), (uint8_t)(v >> 8));
}

static inline uint8_t fetch8(x86 *c) { return rb(c, x86_lin(c->s[X86_CS], c->ip++)); }
static inline uint16_t fetch16(x86 *c)
{
    uint16_t lo = fetch8(c);
    return (uint16_t)(lo | fetch8(c) << 8);
}

static inline void push(x86 *c, uint16_t v)
{
    c->r[X86_SP] -= 2;
    ww(c, c->s[X86_SS], c->r[X86_SP], v);
}
static inline uint16_t pop(x86 *c)
{
    uint16_t v = rw(c, c->s[X86_SS], c->r[X86_SP]);
    c->r[X86_SP] += 2;
    return v;
}

/* ---- registers ---- */
static inline uint8_t getr8(x86 *c, int r) { return r < 4 ? (uint8_t)c->r[r] : (uint8_t)(c->r[r - 4] >> 8); }
static inline void setr8(x86 *c, int r, uint8_t v)
{
    if (r < 4) c->r[r] = (uint16_t)((c->r[r] & 0xff00) | v);
    else c->r[r - 4] = (uint16_t)((c->r[r - 4] & 0x00ff) | v << 8);
}

/* ---- flags ---- */
static inline int parity(uint8_t v)
{
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return !(v & 1);
}
static inline void setf(x86 *c, uint16_t f, int on) { c->flags = on ? (c->flags | f) : (c->flags & ~f); }
static void szp(x86 *c, uint32_t res, int w)
{
    uint32_t m = w ? 0xffff : 0xff;
    setf(c, ZF, (res & m) == 0);
    setf(c, SF, (res & (w ? 0x8000 : 0x80)) != 0);
    setf(c, PF, parity((uint8_t)res));
}

/* ALU op 0..7: add or adc sbb and sub xor cmp */
static uint16_t alu(x86 *c, int op, uint16_t a, uint16_t b, int w)
{
    uint32_t m = w ? 0xffff : 0xff, sb = w ? 0x8000 : 0x80;
    uint32_t r, cin = (c->flags & CF) ? 1 : 0;
    a &= m;
    b &= m;
    switch (op) {
    case 0: /* add */
    case 2: /* adc */
        if (op == 0) cin = 0;
        r = a + b + cin;
        setf(c, CF, r > m);
        setf(c, AF, ((a ^ b ^ r) & 0x10) != 0);
        setf(c, OF, ((a ^ r) & (b ^ r) & sb) != 0);
        szp(c, r, w);
        return (uint16_t)(r & m);
    case 3: /* sbb */
    case 5: /* sub */
    case 7: /* cmp */
        if (op != 3) cin = 0;
        r = a - b - cin;
        setf(c, CF, (uint32_t)b + cin > a);
        setf(c, AF, ((a ^ b ^ r) & 0x10) != 0);
        setf(c, OF, ((a ^ b) & (a ^ r) & sb) != 0);
        szp(c, r, w);
        return op == 7 ? (uint16_t)a : (uint16_t)(r & m);
    case 1: r = a | b; break;
    case 4: r = a & b; break;
    default: r = a ^ b; break;
    }
    setf(c, CF | OF | AF, 0);
    szp(c, r, w);
    return (uint16_t)r;
}

static uint16_t incdec(x86 *c, uint16_t a, int dec, int w)
{
    uint16_t cf = c->flags & CF;
    uint16_t r = alu(c, dec ? 5 : 0, a, 1, w);
    c->flags = (uint16_t)((c->flags & ~CF) | cf);
    return r;
}

/* shift/rotate group: op 0 rol 1 ror 2 rcl 3 rcr 4 shl 5 shr 6 sal 7 sar */
static uint16_t shift(x86 *c, int op, uint16_t v, int cnt, int w)
{
    int bits = w ? 16 : 8;
    uint32_t m = w ? 0xffff : 0xff, sb = w ? 0x8000 : 0x80;
    uint32_t x = v & m;
    cnt &= 0x1f;
    if (!cnt) return (uint16_t)x;
    switch (op) {
    case 0:
        for (int i = 0; i < cnt; i++) x = ((x << 1) | (x >> (bits - 1))) & m;
        setf(c, CF, x & 1);
        setf(c, OF, ((x & sb) != 0) ^ ((x & 1) != 0));
        break;
    case 1:
        for (int i = 0; i < cnt; i++) x = ((x >> 1) | ((x & 1) << (bits - 1))) & m;
        setf(c, CF, (x & sb) != 0);
        setf(c, OF, ((x ^ (x << 1)) & sb) != 0);
        break;
    case 2:
        for (int i = 0; i < cnt; i++) {
            uint32_t cf = (c->flags & CF) ? 1 : 0;
            setf(c, CF, (x & sb) != 0);
            x = ((x << 1) | cf) & m;
        }
        setf(c, OF, ((x & sb) != 0) ^ ((c->flags & CF) != 0));
        break;
    case 3:
        for (int i = 0; i < cnt; i++) {
            uint32_t cf = (c->flags & CF) ? 1 : 0;
            setf(c, OF, ((x & sb) != 0) ^ (cf != 0)); /* defined for cnt 1 */
            setf(c, CF, x & 1);
            x = (x >> 1) | (cf << (bits - 1));
        }
        break;
    case 4:
    case 6:
        if (cnt > bits) x = 0, setf(c, CF, 0);
        else {
            setf(c, CF, (x >> (bits - cnt)) & 1);
            x = (x << cnt) & m;
        }
        setf(c, OF, ((x & sb) != 0) ^ ((c->flags & CF) != 0));
        setf(c, AF, 0);
        szp(c, x, w);
        break;
    case 5:
        setf(c, OF, (x & sb) != 0);
        if (cnt > bits) x = 0, setf(c, CF, 0);
        else {
            setf(c, CF, (x >> (cnt - 1)) & 1);
            x >>= cnt;
        }
        setf(c, AF, 0);
        szp(c, x, w);
        break;
    case 7: {
        int32_t s = w ? (int16_t)x : (int8_t)x;
        if (cnt >= bits) cnt = bits;
        setf(c, CF, (s >> (cnt - 1)) & 1);
        s >>= cnt;
        x = (uint32_t)s & m;
        setf(c, OF, 0);
        setf(c, AF, 0);
        szp(c, x, w);
        break;
    }
    }
    return (uint16_t)x;
}

/* ---- ModR/M ---- */
typedef struct {
    int mod, reg, rm;
    uint16_t seg, off;
} modrm;

static int g_seg_override; /* -1 none */

static void decode_modrm(x86 *c, modrm *m)
{
    uint8_t b = fetch8(c);
    m->mod = b >> 6;
    m->reg = (b >> 3) & 7;
    m->rm = b & 7;
    if (m->mod == 3) return;
    uint16_t off = 0;
    int ss = 0;
    switch (m->rm) {
    case 0: off = c->r[X86_BX] + c->r[X86_SI]; break;
    case 1: off = c->r[X86_BX] + c->r[X86_DI]; break;
    case 2: off = c->r[X86_BP] + c->r[X86_SI], ss = 1; break;
    case 3: off = c->r[X86_BP] + c->r[X86_DI], ss = 1; break;
    case 4: off = c->r[X86_SI]; break;
    case 5: off = c->r[X86_DI]; break;
    case 6:
        if (m->mod == 0) off = fetch16(c);
        else off = c->r[X86_BP], ss = 1;
        break;
    case 7: off = c->r[X86_BX]; break;
    }
    if (m->mod == 1) off = (uint16_t)(off + (int8_t)fetch8(c));
    else if (m->mod == 2) off = (uint16_t)(off + fetch16(c));
    m->off = off;
    m->seg = g_seg_override >= 0 ? c->s[g_seg_override] : c->s[ss ? X86_SS : X86_DS];
}

static uint16_t rm_get(x86 *c, modrm *m, int w)
{
    if (m->mod == 3) return w ? c->r[m->rm] : getr8(c, m->rm);
    return w ? rw(c, m->seg, m->off) : rb(c, x86_lin(m->seg, m->off));
}
static void rm_set(x86 *c, modrm *m, int w, uint16_t v)
{
    if (m->mod == 3) {
        if (w) c->r[m->rm] = v;
        else setr8(c, m->rm, (uint8_t)v);
    } else if (w) ww(c, m->seg, m->off, v);
    else wb(c, x86_lin(m->seg, m->off), (uint8_t)v);
}
static uint16_t reg_get(x86 *c, int r, int w) { return w ? c->r[r] : getr8(c, r); }
static void reg_set(x86 *c, int r, int w, uint16_t v)
{
    if (w) c->r[r] = v;
    else setr8(c, r, (uint8_t)v);
}

static bool cond(x86 *c, int cc)
{
    uint16_t f = c->flags;
    bool r;
    switch (cc >> 1) {
    case 0: r = f & OF; break;
    case 1: r = f & CF; break;
    case 2: r = f & ZF; break;
    case 3: r = (f & CF) || (f & ZF); break;
    case 4: r = f & SF; break;
    case 5: r = f & PF; break;
    case 6: r = !!(f & SF) != !!(f & OF); break;
    default: r = (f & ZF) || (!!(f & SF) != !!(f & OF)); break;
    }
    return (cc & 1) ? !r : r;
}

static void do_int(x86 *c, uint8_t n)
{
    if (c->intr && c->intr(c->user, c, n)) return;
    c->error = 4;
}

/* string op element step */
static inline uint16_t dstep(x86 *c, int w) { return (uint16_t)((c->flags & DF) ? -(1 + w) : (1 + w)); }

/* group 3 (F6/F7) */
static void grp3(x86 *c, modrm *m, int w)
{
    uint16_t v = rm_get(c, m, w);
    switch (m->reg) {
    case 0:
    case 1: alu(c, 4, v, w ? fetch16(c) : fetch8(c), w); break;
    case 2: rm_set(c, m, w, (uint16_t)~v); break;
    case 3: {
        uint16_t r = alu(c, 5, 0, v, w);
        rm_set(c, m, w, r);
        setf(c, CF, (v & (w ? 0xffff : 0xff)) != 0);
        break;
    }
    case 4: /* mul */
        if (w) {
            uint32_t r = (uint32_t)c->r[X86_AX] * v;
            c->r[X86_AX] = (uint16_t)r;
            c->r[X86_DX] = (uint16_t)(r >> 16);
            setf(c, CF | OF, c->r[X86_DX] != 0);
            szp(c, (uint16_t)r, 1);
        } else {
            uint16_t r = (uint16_t)((uint8_t)c->r[X86_AX] * (uint8_t)v);
            c->r[X86_AX] = r;
            setf(c, CF | OF, (r & 0xff00) != 0);
            szp(c, r & 0xff, 0);
        }
        break;
    case 5: /* imul */
        if (w) {
            int32_t r = (int32_t)(int16_t)c->r[X86_AX] * (int16_t)v;
            c->r[X86_AX] = (uint16_t)r;
            c->r[X86_DX] = (uint16_t)((uint32_t)r >> 16);
            setf(c, CF | OF, r != (int16_t)r);
            szp(c, (uint16_t)r, 1);
        } else {
            int16_t r = (int16_t)((int8_t)c->r[X86_AX] * (int8_t)v);
            c->r[X86_AX] = (uint16_t)r;
            setf(c, CF | OF, r != (int8_t)r);
            szp(c, (uint8_t)r, 0);
        }
        break;
    case 6: /* div */
        if (w) {
            uint32_t n = (uint32_t)c->r[X86_DX] << 16 | c->r[X86_AX];
            if (!v || n / v > 0xffff) { do_int(c, 0); return; }
            c->r[X86_AX] = (uint16_t)(n / v);
            c->r[X86_DX] = (uint16_t)(n % v);
        } else {
            uint16_t n = c->r[X86_AX];
            uint8_t d = (uint8_t)v;
            if (!d || n / d > 0xff) { do_int(c, 0); return; }
            c->r[X86_AX] = (uint16_t)((n / d) | (n % d) << 8);
        }
        break;
    case 7: /* idiv */
        if (w) {
            int32_t n = (int32_t)((uint32_t)c->r[X86_DX] << 16 | c->r[X86_AX]);
            int16_t d = (int16_t)v;
            if (!d) { do_int(c, 0); return; }
            int32_t q = n / d;
            if (q != (int16_t)q) { do_int(c, 0); return; }
            c->r[X86_AX] = (uint16_t)q;
            c->r[X86_DX] = (uint16_t)(n % d);
        } else {
            int16_t n = (int16_t)c->r[X86_AX];
            int8_t d = (int8_t)v;
            if (!d) { do_int(c, 0); return; }
            int16_t q = (int16_t)(n / d);
            if (q != (int8_t)q) { do_int(c, 0); return; }
            c->r[X86_AX] = (uint16_t)((uint8_t)q | (uint8_t)(n % d) << 8);
        }
        break;
    }
}

static void step(x86 *c)
{
    uint32_t start = x86_lin(c->s[X86_CS], c->ip);
    uint16_t ip0 = c->ip;
    int rep = 0; /* 0 none, 1 repz/rep, 2 repnz */
    g_seg_override = -1;
    uint8_t op;
    for (;;) {
        op = fetch8(c);
        if (c->opcount) c->opcount[op]++; /* prefixes count too */
        if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) g_seg_override = (op >> 3) & 3;
        else if (op == 0xf3) rep = 1;
        else if (op == 0xf2) rep = 2;
        else if (op == 0xf0) continue; /* lock */
        else break;
    }
    if (c->trace) c->trace(c->user, c, c->s[X86_CS], ip0, op);
    modrm m;
    int w = op & 1;
    if (op < 0x40 && (op & 7) < 6) { /* ALU r/m,reg ; reg,r/m ; acc,imm */
        int aop = op >> 3;
        switch (op & 7) {
        case 0:
        case 1: {
            decode_modrm(c, &m);
            uint16_t r = alu(c, aop, rm_get(c, &m, w), reg_get(c, m.reg, w), w);
            if (aop != 7) rm_set(c, &m, w, r);
            break;
        }
        case 2:
        case 3: {
            decode_modrm(c, &m);
            uint16_t r = alu(c, aop, reg_get(c, m.reg, w), rm_get(c, &m, w), w);
            if (aop != 7) reg_set(c, m.reg, w, r);
            break;
        }
        case 4: {
            uint16_t r = alu(c, aop, (uint8_t)c->r[X86_AX], fetch8(c), 0);
            if (aop != 7) setr8(c, 0, (uint8_t)r);
            break;
        }
        case 5: {
            uint16_t r = alu(c, aop, c->r[X86_AX], fetch16(c), 1);
            if (aop != 7) c->r[X86_AX] = r;
            break;
        }
        }
        goto done;
    }
    switch (op) {
    case 0x06: case 0x0e: case 0x16: case 0x1e: push(c, c->s[(op >> 3) & 3]); break;
    case 0x07: case 0x17: case 0x1f: c->s[(op >> 3) & 3] = pop(c); break;
    case 0x27: { /* daa */
        uint8_t al = (uint8_t)c->r[X86_AX], oal = al;
        int ocf = c->flags & CF;
        if ((al & 0xf) > 9 || (c->flags & AF)) al += 6, setf(c, AF, 1);
        else setf(c, AF, 0);
        if (oal > 0x99 || ocf) al += 0x60, setf(c, CF, 1);
        else setf(c, CF, 0);
        setr8(c, 0, al);
        szp(c, al, 0);
        break;
    }
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        c->r[op & 7] = incdec(c, c->r[op & 7], 0, 1);
        break;
    case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
        c->r[op & 7] = incdec(c, c->r[op & 7], 1, 1);
        break;
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x55: case 0x56: case 0x57:
        push(c, c->r[op & 7]);
        break;
    case 0x54: { /* push sp (286+ semantics: the old value) */
        uint16_t v = c->r[X86_SP];
        push(c, v);
        break;
    }
    case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f:
        c->r[op & 7] = pop(c);
        break;
    case 0x60: { /* pusha */
        uint16_t sp = c->r[X86_SP];
        for (int i = 0; i < 8; i++) push(c, i == X86_SP ? sp : c->r[i]);
        break;
    }
    case 0x61:
        for (int i = 7; i >= 0; i--) {
            uint16_t v = pop(c);
            if (i != X86_SP) c->r[i] = v;
        }
        break;
    case 0x68: push(c, fetch16(c)); break;
    case 0x6a: push(c, (uint16_t)(int8_t)fetch8(c)); break;
    case 0x69:
    case 0x6b: {
        decode_modrm(c, &m);
        int16_t a = (int16_t)rm_get(c, &m, 1);
        int16_t b = op == 0x69 ? (int16_t)fetch16(c) : (int8_t)fetch8(c);
        int32_t r = (int32_t)a * b;
        c->r[m.reg] = (uint16_t)r;
        setf(c, CF | OF, r != (int16_t)r);
        break;
    }
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f: {
        int8_t d = (int8_t)fetch8(c);
        if (cond(c, op & 0xf)) c->ip = (uint16_t)(c->ip + d);
        break;
    }
    case 0x80: case 0x81: case 0x82: case 0x83: {
        decode_modrm(c, &m);
        uint16_t a = rm_get(c, &m, w);
        uint16_t b = op == 0x81 ? fetch16(c) : op == 0x83 ? (uint16_t)(int8_t)fetch8(c) : fetch8(c);
        uint16_t r = alu(c, m.reg, a, b, w);
        if (m.reg != 7) rm_set(c, &m, w, r);
        break;
    }
    case 0x84: case 0x85:
        decode_modrm(c, &m);
        alu(c, 4, rm_get(c, &m, w), reg_get(c, m.reg, w), w);
        break;
    case 0x86: case 0x87: {
        decode_modrm(c, &m);
        uint16_t a = rm_get(c, &m, w), b = reg_get(c, m.reg, w);
        rm_set(c, &m, w, b);
        reg_set(c, m.reg, w, a);
        break;
    }
    case 0x88: case 0x89: decode_modrm(c, &m); rm_set(c, &m, w, reg_get(c, m.reg, w)); break;
    case 0x8a: case 0x8b: decode_modrm(c, &m); reg_set(c, m.reg, w, rm_get(c, &m, w)); break;
    case 0x8c: decode_modrm(c, &m); rm_set(c, &m, 1, c->s[m.reg & 3]); break;
    case 0x8d: decode_modrm(c, &m); c->r[m.reg] = m.off; break;
    case 0x8e: decode_modrm(c, &m); c->s[m.reg & 3] = rm_get(c, &m, 1); break;
    case 0x8f: decode_modrm(c, &m); rm_set(c, &m, 1, pop(c)); break;
    case 0x90: break;
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
        uint16_t t = c->r[X86_AX];
        c->r[X86_AX] = c->r[op & 7];
        c->r[op & 7] = t;
        break;
    }
    case 0x98: c->r[X86_AX] = (uint16_t)(int8_t)c->r[X86_AX]; break;
    case 0x99: c->r[X86_DX] = (c->r[X86_AX] & 0x8000) ? 0xffff : 0; break;
    case 0x9a: {
        uint16_t ip = fetch16(c), cs = fetch16(c);
        push(c, c->s[X86_CS]);
        push(c, c->ip);
        c->s[X86_CS] = cs;
        c->ip = ip;
        break;
    }
    case 0x9c: push(c, (uint16_t)((c->flags & 0x0fd5) | 0x0002)); break;
    case 0x9d: c->flags = (uint16_t)((pop(c) & 0x0fd5) | 0x0002); break;
    case 0x9e: c->flags = (uint16_t)((c->flags & 0xff00) | ((c->r[X86_AX] >> 8) & 0xd5) | 2); break;
    case 0x9f: setr8(c, 4, (uint8_t)((c->flags & 0xd5) | 2)); break;
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: {
        uint16_t off = fetch16(c);
        uint16_t seg = g_seg_override >= 0 ? c->s[g_seg_override] : c->s[X86_DS];
        m.mod = 0;
        m.seg = seg;
        m.off = off;
        if (op < 0xa2) reg_set(c, X86_AX, w, rm_get(c, &m, w));
        else rm_set(c, &m, w, reg_get(c, X86_AX, w));
        break;
    }
    case 0xa4: case 0xa5: case 0xa6: case 0xa7: case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf: {
        uint16_t sseg = g_seg_override >= 0 ? c->s[g_seg_override] : c->s[X86_DS];
        int kind = (op - 0xa4) >> 1; /* 0 movs 1 cmps 3 stos 4 lods 5 scas */
        for (;;) {
            if (rep && c->r[X86_CX] == 0) break;
            modrm src = {0, 0, 0, sseg, c->r[X86_SI]}, dst = {0, 0, 0, c->s[X86_ES], c->r[X86_DI]};
            switch (kind) {
            case 0:
                rm_set(c, &dst, w, rm_get(c, &src, w));
                c->r[X86_SI] += dstep(c, w);
                c->r[X86_DI] += dstep(c, w);
                break;
            case 1:
                alu(c, 7, rm_get(c, &src, w), rm_get(c, &dst, w), w);
                c->r[X86_SI] += dstep(c, w);
                c->r[X86_DI] += dstep(c, w);
                break;
            case 3:
                rm_set(c, &dst, w, reg_get(c, X86_AX, w));
                c->r[X86_DI] += dstep(c, w);
                break;
            case 4:
                reg_set(c, X86_AX, w, rm_get(c, &src, w));
                c->r[X86_SI] += dstep(c, w);
                break;
            case 5:
                alu(c, 7, reg_get(c, X86_AX, w), rm_get(c, &dst, w), w);
                c->r[X86_DI] += dstep(c, w);
                break;
            }
            if (!rep) break;
            c->r[X86_CX]--;
            if (kind == 1 || kind == 5) {
                if (rep == 1 && !(c->flags & ZF)) break;
                if (rep == 2 && (c->flags & ZF)) break;
            }
        }
        break;
    }
    case 0xa8: alu(c, 4, (uint8_t)c->r[X86_AX], fetch8(c), 0); break;
    case 0xa9: alu(c, 4, c->r[X86_AX], fetch16(c), 1); break;
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
        setr8(c, op & 7, fetch8(c));
        break;
    case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
        c->r[op & 7] = fetch16(c);
        break;
    case 0xc0: case 0xc1: {
        decode_modrm(c, &m);
        uint16_t v = rm_get(c, &m, w);
        rm_set(c, &m, w, shift(c, m.reg, v, fetch8(c), w));
        break;
    }
    case 0xc2: {
        uint16_t n = fetch16(c);
        c->ip = pop(c);
        c->r[X86_SP] += n;
        break;
    }
    case 0xc3: c->ip = pop(c); break;
    case 0xc4: case 0xc5:
        decode_modrm(c, &m);
        c->r[m.reg] = rw(c, m.seg, m.off);
        c->s[op == 0xc4 ? X86_ES : X86_DS] = rw(c, m.seg, (uint16_t)(m.off + 2));
        break;
    case 0xc6: case 0xc7:
        decode_modrm(c, &m);
        rm_set(c, &m, w, w ? fetch16(c) : fetch8(c));
        break;
    case 0xc9: c->r[X86_SP] = c->r[X86_BP]; c->r[X86_BP] = pop(c); break;
    case 0xca: case 0xcb: {
        uint16_t n = op == 0xca ? fetch16(c) : 0;
        c->ip = pop(c);
        c->s[X86_CS] = pop(c);
        c->r[X86_SP] += n;
        break;
    }
    case 0xcc: do_int(c, 3); break;
    case 0xcd: do_int(c, fetch8(c)); break;
    case 0xcf:
        c->ip = pop(c);
        c->s[X86_CS] = pop(c);
        c->flags = (uint16_t)((pop(c) & 0x0fd5) | 2);
        break;
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        decode_modrm(c, &m);
        uint16_t v = rm_get(c, &m, w);
        int cnt = op >= 0xd2 ? (uint8_t)c->r[X86_CX] : 1;
        rm_set(c, &m, w, shift(c, m.reg, v, cnt, w));
        break;
    }
    case 0xd7: {
        uint16_t seg = g_seg_override >= 0 ? c->s[g_seg_override] : c->s[X86_DS];
        setr8(c, 0, rb(c, x86_lin(seg, (uint16_t)(c->r[X86_BX] + (uint8_t)c->r[X86_AX]))));
        break;
    }
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: {
        int8_t d = (int8_t)fetch8(c);
        bool j;
        if (op == 0xe3) j = c->r[X86_CX] == 0;
        else {
            /* fast path: "loop $" busy-wait (the AdLib register-write delay) */
            if (op == 0xe2 && d == -2) {
                c->insns += c->r[X86_CX];
                c->r[X86_CX] = 0;
                break;
            }
            c->r[X86_CX]--;
            j = c->r[X86_CX] != 0;
            if (op == 0xe1) j = j && (c->flags & ZF);
            if (op == 0xe0) j = j && !(c->flags & ZF);
        }
        if (j) c->ip = (uint16_t)(c->ip + d);
        break;
    }
    case 0xe4: setr8(c, 0, c->in ? c->in(c->user, fetch8(c)) : 0xff); break;
    case 0xe5: {
        uint8_t p = fetch8(c);
        c->r[X86_AX] = c->in ? (uint16_t)(c->in(c->user, p) | c->in(c->user, (uint16_t)(p + 1)) << 8) : 0xffff;
        break;
    }
    case 0xe6: {
        uint8_t p = fetch8(c);
        if (c->out) c->out(c->user, p, (uint8_t)c->r[X86_AX]);
        break;
    }
    case 0xe7: {
        uint8_t p = fetch8(c);
        if (c->out) c->out(c->user, p, (uint8_t)c->r[X86_AX]), c->out(c->user, (uint16_t)(p + 1), (uint8_t)(c->r[X86_AX] >> 8));
        break;
    }
    case 0xe8: {
        int16_t d = (int16_t)fetch16(c);
        push(c, c->ip);
        c->ip = (uint16_t)(c->ip + d);
        break;
    }
    case 0xe9: { int16_t d = (int16_t)fetch16(c); c->ip = (uint16_t)(c->ip + d); break; }
    case 0xea: {
        uint16_t ip = fetch16(c), cs = fetch16(c);
        c->ip = ip;
        c->s[X86_CS] = cs;
        break;
    }
    case 0xeb: { int8_t d = (int8_t)fetch8(c); c->ip = (uint16_t)(c->ip + d); break; }
    case 0xec: setr8(c, 0, c->in ? c->in(c->user, c->r[X86_DX]) : 0xff); break;
    case 0xed: c->r[X86_AX] = c->in ? (uint16_t)(c->in(c->user, c->r[X86_DX]) | c->in(c->user, (uint16_t)(c->r[X86_DX] + 1)) << 8) : 0xffff; break;
    case 0xee: if (c->out) c->out(c->user, c->r[X86_DX], (uint8_t)c->r[X86_AX]); break;
    case 0xef:
        if (c->out) c->out(c->user, c->r[X86_DX], (uint8_t)c->r[X86_AX]), c->out(c->user, (uint16_t)(c->r[X86_DX] + 1), (uint8_t)(c->r[X86_AX] >> 8));
        break;
    case 0xf4: c->error = 2; break;
    case 0xf5: c->flags ^= CF; break;
    case 0xf6: case 0xf7: decode_modrm(c, &m); grp3(c, &m, w); break;
    case 0xf8: setf(c, CF, 0); break;
    case 0xf9: setf(c, CF, 1); break;
    case 0xfa: setf(c, IF, 0); break;
    case 0xfb: setf(c, IF, 1); break;
    case 0xfc: setf(c, DF, 0); break;
    case 0xfd: setf(c, DF, 1); break;
    case 0xfe:
        decode_modrm(c, &m);
        if (m.reg > 1) { c->error = 1; break; }
        rm_set(c, &m, 0, incdec(c, rm_get(c, &m, 0), m.reg, 0));
        break;
    case 0xff:
        decode_modrm(c, &m);
        switch (m.reg) {
        case 0:
        case 1: rm_set(c, &m, 1, incdec(c, rm_get(c, &m, 1), m.reg, 1)); break;
        case 2: { uint16_t t = rm_get(c, &m, 1); push(c, c->ip); c->ip = t; break; }
        case 3: {
            uint16_t ip = rw(c, m.seg, m.off), cs = rw(c, m.seg, (uint16_t)(m.off + 2));
            push(c, c->s[X86_CS]);
            push(c, c->ip);
            c->ip = ip;
            c->s[X86_CS] = cs;
            break;
        }
        case 4: c->ip = rm_get(c, &m, 1); break;
        case 5:
            c->ip = rw(c, m.seg, m.off);
            c->s[X86_CS] = rw(c, m.seg, (uint16_t)(m.off + 2));
            break;
        case 6: push(c, rm_get(c, &m, 1)); break;
        default: c->error = 1; break;
        }
        break;
    default: c->error = 1; break;
    }
done:
    c->insns++;
    if (c->error) c->error_at = start;
}

int32_t x86_farcall(x86 *c, uint16_t cs, uint16_t ip, const uint16_t *args, int nargs, uint64_t max_insns)
{
    c->error = 0;
    for (int i = nargs - 1; i >= 0; i--) push(c, args[i]);
    push(c, STOP_CS);
    push(c, STOP_IP);
    c->s[X86_CS] = cs;
    c->ip = ip;
    uint64_t lim = c->insns + max_insns;
    while (!(c->s[X86_CS] == STOP_CS && c->ip == STOP_IP)) {
        step(c);
        if (c->error) return -1;
        if (c->insns > lim) {
            c->error = 3;
            return -1;
        }
    }
    c->r[X86_SP] += (uint16_t)(2 * nargs); /* caller cleans up (cdecl) */
    return c->r[X86_AX];
}
