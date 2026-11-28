/* 8086 interpreter for the mission overlays (see overlay.h).
 *
 * The decoder is a straightforward real-mode 8086 core restricted to what the 31 shipped overlays
 * execute (sturmovik --overlay-test runs every entry of every mission over all argument values and
 * prints the opcode coverage). Anything else stops the run loudly: the overlays are supposed to be
 * self-contained, so an unknown opcode means the interpreter, not the data, is wrong. */
#include "overlay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SEG_BLOB = 0x1000, SEG_GAME = 0x2000, SEG_DST = 0x3000, SEG_STACK = 0x4000, SEG_RET = 0xf000 };
enum { R_AX, R_CX, R_DX, R_BX, R_SP, R_BP, R_SI, R_DI };
enum { S_ES, S_CS, S_SS, S_DS };
#define MAX_STEPS 2000000

struct overlay {
    uint8_t blob[0x10000];
    uint8_t game[0x10000];
    uint8_t dst[0x10000];
    uint8_t stack[0x10000];
    size_t len;
};

static unsigned long g_opcount[256];
static bool g_trace;

const unsigned long *overlay_opcode_counts(void) { return g_opcount; }
void overlay_set_trace(bool on) { g_trace = on; }

typedef struct {
    overlay *o;
    uint16_t r[8];
    uint16_t s[4];
    uint16_t ip;
    bool cf, zf, sf, of, df, af, pf;
    bool err;
    uint16_t op_ip; /* start of the current instruction */
    /* decode state */
    int seg_ovr;    /* -1 none */
    int rep;        /* 0, 0xf2, 0xf3 */
} cpu;

static void fail(cpu *c, const char *msg, unsigned v)
{
    if (!c->err) fprintf(stderr, "overlay: %s %#x at cs:%04x\n", msg, v, c->op_ip);
    c->err = true;
}

static uint8_t *segmem(cpu *c, uint16_t seg, bool write)
{
    switch (seg) {
    case SEG_BLOB: return c->o->blob;
    case SEG_DST: return c->o->dst;
    case SEG_STACK: return c->o->stack;
    case SEG_GAME:
        if (write) fail(c, "write to the game's DS", seg);
        return c->o->game;
    default: fail(c, "access to unknown segment", seg); return NULL;
    }
}
static uint8_t rd8(cpu *c, uint16_t seg, uint16_t off)
{
    uint8_t *m = segmem(c, seg, false);
    return m ? m[off] : 0;
}
static void wr8(cpu *c, uint16_t seg, uint16_t off, uint8_t v)
{
    uint8_t *m = segmem(c, seg, true);
    if (m && !c->err) m[off] = v;
}
static uint16_t rd16(cpu *c, uint16_t seg, uint16_t off) { return (uint16_t)(rd8(c, seg, off) | rd8(c, seg, (uint16_t)(off + 1)) << 8); }
static void wr16(cpu *c, uint16_t seg, uint16_t off, uint16_t v)
{
    wr8(c, seg, off, (uint8_t)v);
    wr8(c, seg, (uint16_t)(off + 1), (uint8_t)(v >> 8));
}
static uint8_t fetch8(cpu *c) { return rd8(c, c->s[S_CS], c->ip++); }
static uint16_t fetch16(cpu *c)
{
    uint16_t v = rd16(c, c->s[S_CS], c->ip);
    c->ip += 2;
    return v;
}
static void push(cpu *c, uint16_t v)
{
    c->r[R_SP] -= 2;
    wr16(c, c->s[S_SS], c->r[R_SP], v);
}
static uint16_t pop(cpu *c)
{
    uint16_t v = rd16(c, c->s[S_SS], c->r[R_SP]);
    c->r[R_SP] += 2;
    return v;
}

/* byte registers: AL CL DL BL AH CH DH BH */
static uint8_t get8(cpu *c, int r) { return r < 4 ? (uint8_t)c->r[r] : (uint8_t)(c->r[r - 4] >> 8); }
static void set8(cpu *c, int r, uint8_t v)
{
    if (r < 4) c->r[r] = (uint16_t)((c->r[r] & 0xff00) | v);
    else c->r[r - 4] = (uint16_t)((c->r[r - 4] & 0x00ff) | v << 8);
}

/* ModRM operand */
typedef struct {
    bool reg;     /* register operand */
    int rm;       /* register number if reg */
    uint16_t seg, off;
    int regf;     /* the reg field */
} modrm;

static modrm decode_modrm(cpu *c)
{
    uint8_t b = fetch8(c);
    modrm m = {0};
    int mod = b >> 6, rm = b & 7;
    m.regf = (b >> 3) & 7;
    if (mod == 3) {
        m.reg = true;
        m.rm = rm;
        return m;
    }
    uint16_t a = 0;
    int defseg = S_DS;
    switch (rm) {
    case 0: a = c->r[R_BX] + c->r[R_SI]; break;
    case 1: a = c->r[R_BX] + c->r[R_DI]; break;
    case 2: a = c->r[R_BP] + c->r[R_SI]; defseg = S_SS; break;
    case 3: a = c->r[R_BP] + c->r[R_DI]; defseg = S_SS; break;
    case 4: a = c->r[R_SI]; break;
    case 5: a = c->r[R_DI]; break;
    case 6:
        if (mod == 0) a = fetch16(c);
        else a = c->r[R_BP], defseg = S_SS;
        break;
    case 7: a = c->r[R_BX]; break;
    }
    if (mod == 1) a += (uint16_t)(int8_t)fetch8(c);
    else if (mod == 2) a += fetch16(c);
    m.seg = c->s[c->seg_ovr >= 0 ? c->seg_ovr : defseg];
    m.off = a;
    return m;
}
static uint8_t mget8(cpu *c, const modrm *m) { return m->reg ? get8(c, m->rm) : rd8(c, m->seg, m->off); }
static uint16_t mget16(cpu *c, const modrm *m) { return m->reg ? c->r[m->rm] : rd16(c, m->seg, m->off); }
static void mset8(cpu *c, const modrm *m, uint8_t v)
{
    if (m->reg) set8(c, m->rm, v);
    else wr8(c, m->seg, m->off, v);
}
static void mset16(cpu *c, const modrm *m, uint16_t v)
{
    if (m->reg) c->r[m->rm] = v;
    else wr16(c, m->seg, m->off, v);
}

static bool parity(unsigned v)
{
    v &= 0xff;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return !(v & 1);
}
static void flags_logic(cpu *c, unsigned v, bool w)
{
    unsigned mask = w ? 0xffff : 0xff;
    v &= mask;
    c->cf = c->of = false;
    c->zf = v == 0;
    c->sf = (v >> (w ? 15 : 7)) & 1;
    c->pf = parity(v);
}

/* ALU op 0..7: add or adc sbb and sub xor cmp */
static unsigned alu(cpu *c, int op, unsigned a, unsigned b, bool w)
{
    unsigned mask = w ? 0xffff : 0xff, sign = w ? 0x8000 : 0x80;
    unsigned r = 0;
    unsigned cin = c->cf;
    switch (op) {
    case 0: case 2:
        if (op == 0) cin = 0;
        r = a + b + cin;
        c->cf = r > mask;
        c->of = ((a ^ r) & (b ^ r) & sign) != 0;
        c->af = ((a ^ b ^ r) & 0x10) != 0;
        break;
    case 3: case 5: case 7:
        if (op != 3) cin = 0;
        r = a - b - cin;
        c->cf = b + cin > a;
        c->of = ((a ^ b) & (a ^ r) & sign) != 0;
        c->af = ((a ^ b ^ r) & 0x10) != 0;
        break;
    case 1: r = a | b; flags_logic(c, r, w); return r & mask;
    case 4: r = a & b; flags_logic(c, r, w); return r & mask;
    case 6: r = a ^ b; flags_logic(c, r, w); return r & mask;
    }
    r &= mask;
    c->zf = r == 0;
    c->sf = (r & sign) != 0;
    c->pf = parity(r);
    return r;
}

static bool cond(cpu *c, int cc)
{
    bool v;
    switch (cc >> 1) {
    case 0: v = c->of; break;
    case 1: v = c->cf; break;
    case 2: v = c->zf; break;
    case 3: v = c->cf || c->zf; break;
    case 4: v = c->sf; break;
    case 5: v = c->pf; break;
    case 6: v = c->sf != c->of; break;
    default: v = c->zf || (c->sf != c->of); break;
    }
    return (cc & 1) ? !v : v;
}

/* shift/rotate group D0..D3: op 0 rol 1 ror 2 rcl 3 rcr 4 shl 5 shr 7 sar */
static unsigned shift(cpu *c, int op, unsigned v, unsigned n, bool w)
{
    unsigned bits = w ? 16 : 8, mask = w ? 0xffff : 0xff, sign = w ? 0x8000 : 0x80;
    n &= 0x1f;
    if (!n) return v;
    for (unsigned i = 0; i < n; i++) {
        unsigned out;
        switch (op) {
        case 0: out = (v & sign) != 0; v = ((v << 1) | out) & mask; c->cf = out; break;
        case 1: out = v & 1; v = (v >> 1) | (out ? sign : 0); c->cf = out; break;
        case 2: out = (v & sign) != 0; v = ((v << 1) | c->cf) & mask; c->cf = out; break;
        case 3: out = v & 1; v = (v >> 1) | (c->cf ? sign : 0); c->cf = out; break;
        case 4: case 6: c->cf = (v & sign) != 0; v = (v << 1) & mask; break;
        case 5: c->cf = v & 1; v >>= 1; break;
        case 7: c->cf = v & 1; v = (v >> 1) | (v & sign); break;
        }
    }
    (void)bits;
    if (op >= 4) {
        c->zf = v == 0;
        c->sf = (v & sign) != 0;
        c->pf = parity(v);
    }
    c->of = op == 4 || op == 6 || op == 0 || op == 2 ? (((v & sign) != 0) != c->cf) : false;
    return v;
}

static uint16_t flags_word(cpu *c)
{
    return (uint16_t)(0xf002 | c->cf | c->pf << 2 | c->af << 4 | c->zf << 6 | c->sf << 7 | c->df << 10 | c->of << 11);
}
static void set_flags_word(cpu *c, uint16_t f)
{
    c->cf = f & 1, c->pf = f >> 2 & 1, c->af = f >> 4 & 1, c->zf = f >> 6 & 1, c->sf = f >> 7 & 1;
    c->df = f >> 10 & 1, c->of = f >> 11 & 1;
}

/* string instructions A4..AF */
static void string_op(cpu *c, uint8_t op)
{
    bool w = op & 1;
    int d = (c->df ? -1 : 1) * (w ? 2 : 1);
    uint16_t srcseg = c->s[c->seg_ovr >= 0 ? c->seg_ovr : S_DS];
    for (;;) {
        if (c->rep && c->r[R_CX] == 0) break;
        switch (op & ~1) {
        case 0xa4: /* movs */
            if (w) wr16(c, c->s[S_ES], c->r[R_DI], rd16(c, srcseg, c->r[R_SI]));
            else wr8(c, c->s[S_ES], c->r[R_DI], rd8(c, srcseg, c->r[R_SI]));
            c->r[R_SI] += d, c->r[R_DI] += d;
            break;
        case 0xa6: /* cmps */
            if (w) alu(c, 7, rd16(c, srcseg, c->r[R_SI]), rd16(c, c->s[S_ES], c->r[R_DI]), true);
            else alu(c, 7, rd8(c, srcseg, c->r[R_SI]), rd8(c, c->s[S_ES], c->r[R_DI]), false);
            c->r[R_SI] += d, c->r[R_DI] += d;
            break;
        case 0xaa: /* stos */
            if (w) wr16(c, c->s[S_ES], c->r[R_DI], c->r[R_AX]);
            else wr8(c, c->s[S_ES], c->r[R_DI], (uint8_t)c->r[R_AX]);
            c->r[R_DI] += d;
            break;
        case 0xac: /* lods */
            if (w) c->r[R_AX] = rd16(c, srcseg, c->r[R_SI]);
            else set8(c, 0, rd8(c, srcseg, c->r[R_SI]));
            c->r[R_SI] += d;
            break;
        case 0xae: /* scas */
            if (w) alu(c, 7, c->r[R_AX], rd16(c, c->s[S_ES], c->r[R_DI]), true);
            else alu(c, 7, (uint8_t)c->r[R_AX], rd8(c, c->s[S_ES], c->r[R_DI]), false);
            c->r[R_DI] += d;
            break;
        default: fail(c, "string op", op); return;
        }
        if (!c->rep) break;
        c->r[R_CX]--;
        if (c->err) break;
        if ((op & ~1) == 0xa6 || (op & ~1) == 0xae) {
            if (c->rep == 0xf3 && !c->zf) break;
            if (c->rep == 0xf2 && c->zf) break;
        }
    }
}

/* one instruction; returns false when the far return to the caller happened */
static bool step(cpu *c)
{
    c->seg_ovr = -1;
    c->rep = 0;
    c->op_ip = c->ip;
    uint8_t op;
    for (;;) {
        op = fetch8(c);
        if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) c->seg_ovr = (op >> 3) & 3;
        else if (op == 0xf2 || op == 0xf3) c->rep = op;
        else break;
        g_opcount[op]++;
    }
    g_opcount[op]++;
    if (g_trace)
        fprintf(stderr, "%04x:%04x %02x  ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x sp=%04x bp=%04x\n", c->s[S_CS],
                c->op_ip, op, c->r[0], c->r[3], c->r[1], c->r[2], c->r[6], c->r[7], c->r[4], c->r[5]);
    if (op < 0x40 && (op & 7) < 6) { /* ALU r/m, r / r, r/m / acc, imm */
        int alu_op = op >> 3;
        bool w = op & 1;
        int form = (op >> 1) & 3;
        if (form == 2) { /* acc, imm */
            unsigned b = w ? fetch16(c) : fetch8(c);
            unsigned a = w ? c->r[R_AX] : get8(c, 0);
            unsigned r = alu(c, alu_op, a, b, w);
            if (alu_op != 7) {
                if (w) c->r[R_AX] = (uint16_t)r;
                else set8(c, 0, (uint8_t)r);
            }
            return true;
        }
        modrm m = decode_modrm(c);
        bool to_reg = op & 2;
        unsigned a, b;
        if (w) {
            a = to_reg ? c->r[m.regf] : mget16(c, &m);
            b = to_reg ? mget16(c, &m) : c->r[m.regf];
        } else {
            a = to_reg ? get8(c, m.regf) : mget8(c, &m);
            b = to_reg ? mget8(c, &m) : get8(c, m.regf);
        }
        unsigned r = alu(c, alu_op, a, b, w);
        if (alu_op == 7) return true;
        if (to_reg) {
            if (w) c->r[m.regf] = (uint16_t)r;
            else set8(c, m.regf, (uint8_t)r);
        } else {
            if (w) mset16(c, &m, (uint16_t)r);
            else mset8(c, &m, (uint8_t)r);
        }
        return true;
    }
    switch (op) {
    case 0x06: case 0x0e: case 0x16: case 0x1e: push(c, c->s[op >> 3]); return true;
    case 0x07: case 0x17: case 0x1f: c->s[op >> 3] = pop(c); return true;
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47: {
        bool cf = c->cf;
        c->r[op & 7] = (uint16_t)alu(c, 0, c->r[op & 7], 1, true);
        c->cf = cf;
        return true;
    }
    case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f: {
        bool cf = c->cf;
        c->r[op & 7] = (uint16_t)alu(c, 5, c->r[op & 7], 1, true);
        c->cf = cf;
        return true;
    }
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: {
        uint16_t v = c->r[op & 7];
        push(c, op == 0x54 ? (uint16_t)(v - 2) : v);
        return true;
    }
    case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f:
        c->r[op & 7] = pop(c);
        return true;
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f: {
        int8_t d = (int8_t)fetch8(c);
        if (cond(c, op & 15)) c->ip = (uint16_t)(c->ip + d);
        return true;
    }
    case 0x80: case 0x81: case 0x82: case 0x83: {
        bool w = op & 1;
        modrm m = decode_modrm(c);
        unsigned b = op == 0x81 ? fetch16(c) : op == 0x83 ? (uint16_t)(int8_t)fetch8(c) : fetch8(c);
        unsigned a = w ? mget16(c, &m) : mget8(c, &m);
        unsigned r = alu(c, m.regf, a, b, w);
        if (m.regf != 7) {
            if (w) mset16(c, &m, (uint16_t)r);
            else mset8(c, &m, (uint8_t)r);
        }
        return true;
    }
    case 0x84: case 0x85: {
        modrm m = decode_modrm(c);
        if (op & 1) flags_logic(c, mget16(c, &m) & c->r[m.regf], true);
        else flags_logic(c, mget8(c, &m) & get8(c, m.regf), false);
        return true;
    }
    case 0x86: case 0x87: {
        modrm m = decode_modrm(c);
        if (op & 1) {
            uint16_t t = mget16(c, &m);
            mset16(c, &m, c->r[m.regf]);
            c->r[m.regf] = t;
        } else {
            uint8_t t = mget8(c, &m);
            mset8(c, &m, get8(c, m.regf));
            set8(c, m.regf, t);
        }
        return true;
    }
    case 0x88: { modrm m = decode_modrm(c); mset8(c, &m, get8(c, m.regf)); return true; }
    case 0x89: { modrm m = decode_modrm(c); mset16(c, &m, c->r[m.regf]); return true; }
    case 0x8a: { modrm m = decode_modrm(c); set8(c, m.regf, mget8(c, &m)); return true; }
    case 0x8b: { modrm m = decode_modrm(c); c->r[m.regf] = mget16(c, &m); return true; }
    case 0x8c: { modrm m = decode_modrm(c); mset16(c, &m, c->s[m.regf & 3]); return true; }
    case 0x8e: { modrm m = decode_modrm(c); c->s[m.regf & 3] = mget16(c, &m); return true; }
    case 0x8d: {
        modrm m = decode_modrm(c);
        if (m.reg) { fail(c, "lea with register operand", op); return true; }
        c->r[m.regf] = m.off;
        return true;
    }
    case 0x8f: { modrm m = decode_modrm(c); mset16(c, &m, pop(c)); return true; }
    case 0x90: return true;
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
        uint16_t t = c->r[R_AX];
        c->r[R_AX] = c->r[op & 7];
        c->r[op & 7] = t;
        return true;
    }
    case 0x98: c->r[R_AX] = (uint16_t)(int8_t)c->r[R_AX]; return true;
    case 0x99: c->r[R_DX] = (c->r[R_AX] & 0x8000) ? 0xffff : 0; return true;
    case 0x9c: push(c, flags_word(c)); return true;
    case 0x9d: set_flags_word(c, pop(c)); return true;
    case 0xa0: case 0xa1: case 0xa2: case 0xa3: {
        uint16_t a = fetch16(c), seg = c->s[c->seg_ovr >= 0 ? c->seg_ovr : S_DS];
        if (op == 0xa0) set8(c, 0, rd8(c, seg, a));
        else if (op == 0xa1) c->r[R_AX] = rd16(c, seg, a);
        else if (op == 0xa2) wr8(c, seg, a, (uint8_t)c->r[R_AX]);
        else wr16(c, seg, a, c->r[R_AX]);
        return true;
    }
    case 0xa4: case 0xa5: case 0xa6: case 0xa7: case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:
        string_op(c, op);
        return true;
    case 0xa8: flags_logic(c, get8(c, 0) & fetch8(c), false); return true;
    case 0xa9: flags_logic(c, c->r[R_AX] & fetch16(c), true); return true;
    case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
        set8(c, op & 7, fetch8(c));
        return true;
    case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
        c->r[op & 7] = fetch16(c);
        return true;
    case 0xc2: case 0xc3: {
        uint16_t n = op == 0xc2 ? fetch16(c) : 0;
        c->ip = pop(c);
        c->r[R_SP] += n;
        return true;
    }
    case 0xc4: case 0xc5: {
        modrm m = decode_modrm(c);
        if (m.reg) { fail(c, "les/lds with register operand", op); return true; }
        c->r[m.regf] = rd16(c, m.seg, m.off);
        c->s[op == 0xc4 ? S_ES : S_DS] = rd16(c, m.seg, (uint16_t)(m.off + 2));
        return true;
    }
    case 0xc6: { modrm m = decode_modrm(c); mset8(c, &m, fetch8(c)); return true; }
    case 0xc7: { modrm m = decode_modrm(c); mset16(c, &m, fetch16(c)); return true; }
    case 0xca: case 0xcb: {
        uint16_t n = op == 0xca ? fetch16(c) : 0;
        c->ip = pop(c);
        c->s[S_CS] = pop(c);
        c->r[R_SP] += n;
        return c->s[S_CS] != SEG_RET;
    }
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        bool w = op & 1;
        modrm m = decode_modrm(c);
        unsigned n = op >= 0xd2 ? get8(c, 1) : 1;
        if (w) mset16(c, &m, (uint16_t)shift(c, m.regf, mget16(c, &m), n, true));
        else mset8(c, &m, (uint8_t)shift(c, m.regf, mget8(c, &m), n, false));
        return true;
    }
    case 0xe2: {
        int8_t d = (int8_t)fetch8(c);
        if (--c->r[R_CX]) c->ip = (uint16_t)(c->ip + d);
        return true;
    }
    case 0xe3: {
        int8_t d = (int8_t)fetch8(c);
        if (!c->r[R_CX]) c->ip = (uint16_t)(c->ip + d);
        return true;
    }
    case 0xe8: {
        uint16_t d = fetch16(c);
        push(c, c->ip);
        c->ip = (uint16_t)(c->ip + d);
        return true;
    }
    case 0xe9: { uint16_t d = fetch16(c); c->ip = (uint16_t)(c->ip + d); return true; }
    case 0xeb: { int8_t d = (int8_t)fetch8(c); c->ip = (uint16_t)(c->ip + d); return true; }
    case 0xf6: case 0xf7: {
        bool w = op & 1;
        modrm m = decode_modrm(c);
        unsigned v = w ? mget16(c, &m) : mget8(c, &m);
        switch (m.regf) {
        case 0: case 1: flags_logic(c, v & (w ? fetch16(c) : fetch8(c)), w); break;
        case 2: if (w) mset16(c, &m, (uint16_t)~v); else mset8(c, &m, (uint8_t)~v); break;
        case 3: {
            unsigned r = alu(c, 5, 0, v, w);
            c->cf = v != 0;
            if (w) mset16(c, &m, (uint16_t)r); else mset8(c, &m, (uint8_t)r);
            break;
        }
        case 4: /* mul */
            if (w) {
                uint32_t r = (uint32_t)c->r[R_AX] * v;
                c->r[R_AX] = (uint16_t)r, c->r[R_DX] = (uint16_t)(r >> 16);
                c->cf = c->of = c->r[R_DX] != 0;
            } else {
                unsigned r = get8(c, 0) * v;
                c->r[R_AX] = (uint16_t)r;
                c->cf = c->of = (r >> 8) != 0;
            }
            break;
        case 5: /* imul */
            if (w) {
                int32_t r = (int32_t)(int16_t)c->r[R_AX] * (int16_t)v;
                c->r[R_AX] = (uint16_t)r, c->r[R_DX] = (uint16_t)((uint32_t)r >> 16);
                c->cf = c->of = r != (int16_t)r;
            } else {
                int r = (int8_t)get8(c, 0) * (int8_t)v;
                c->r[R_AX] = (uint16_t)r;
                c->cf = c->of = r != (int8_t)r;
            }
            break;
        case 6: /* div */
            if (!v) { fail(c, "divide by zero", op); break; }
            if (w) {
                uint32_t n = (uint32_t)c->r[R_DX] << 16 | c->r[R_AX];
                if (n / v > 0xffff) { fail(c, "divide overflow", op); break; }
                c->r[R_AX] = (uint16_t)(n / v), c->r[R_DX] = (uint16_t)(n % v);
            } else {
                unsigned n = c->r[R_AX];
                if (n / v > 0xff) { fail(c, "divide overflow", op); break; }
                c->r[R_AX] = (uint16_t)((n % v) << 8 | (n / v));
            }
            break;
        case 7: /* idiv */
            if (!v) { fail(c, "divide by zero", op); break; }
            if (w) {
                int32_t n = (int32_t)((uint32_t)c->r[R_DX] << 16 | c->r[R_AX]);
                int32_t q = n / (int16_t)v, r = n % (int16_t)v;
                if (q != (int16_t)q) { fail(c, "divide overflow", op); break; }
                c->r[R_AX] = (uint16_t)q, c->r[R_DX] = (uint16_t)r;
            } else {
                int n = (int16_t)c->r[R_AX];
                int q = n / (int8_t)v, r = n % (int8_t)v;
                if (q != (int8_t)q) { fail(c, "divide overflow", op); break; }
                c->r[R_AX] = (uint16_t)((uint8_t)r << 8 | (uint8_t)q);
            }
            break;
        }
        return true;
    }
    case 0xf8: c->cf = false; return true;
    case 0xf9: c->cf = true; return true;
    case 0xfc: c->df = false; return true;
    case 0xfd: c->df = true; return true;
    case 0xfe: case 0xff: {
        bool w = op & 1;
        modrm m = decode_modrm(c);
        switch (m.regf) {
        case 0: case 1: {
            bool cf = c->cf;
            if (w) mset16(c, &m, (uint16_t)alu(c, m.regf ? 5 : 0, mget16(c, &m), 1, true));
            else mset8(c, &m, (uint8_t)alu(c, m.regf ? 5 : 0, mget8(c, &m), 1, false));
            c->cf = cf;
            return true;
        }
        case 2: if (!w) break; { uint16_t t = mget16(c, &m); push(c, c->ip); c->ip = t; } return true;
        case 4: if (!w) break; c->ip = mget16(c, &m); return true;
        case 6: if (!w) break; push(c, mget16(c, &m)); return true;
        default: break;
        }
        fail(c, "unsupported group FE/FF form", (unsigned)(op << 8 | m.regf));
        return true;
    }
    default:
        fail(c, "unknown opcode", op);
        return true;
    }
}

overlay *overlay_create(const uint8_t *blob, size_t len)
{
    if (!blob || len < 10 || len > 0x10000) return NULL;
    overlay *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    memcpy(o->blob, blob, len);
    o->len = len;
    return o;
}

void overlay_destroy(overlay *o) { free(o); }

const uint8_t *overlay_state(const overlay *o, size_t *len)
{
    if (len) *len = o->len > 10 ? o->len - 10 : 0;
    return o->blob + 10;
}

/* far call entry k with the given cdecl word arguments (left to right) */
static bool call_entry(overlay *o, int k, const uint16_t *args, int nargs, uint16_t *ax)
{
    cpu c;
    memset(&c, 0, sizeof c);
    c.o = o;
    c.s[S_CS] = SEG_BLOB;
    c.s[S_DS] = SEG_GAME; /* the entries save DS (game DGROUP) to cs:[8] and then set DS = CS */
    c.s[S_ES] = SEG_GAME;
    c.s[S_SS] = SEG_STACK;
    c.r[R_SP] = 0xfff0;
    c.r[R_BP] = 0xfff0;
    for (int i = nargs - 1; i >= 0; i--) push(&c, args[i]);
    push(&c, SEG_RET); /* far return address */
    push(&c, 0);
    c.ip = (uint16_t)(o->blob[2 * k] | o->blob[2 * k + 1] << 8);
    if (c.ip < 8 || c.ip >= o->len) {
        fprintf(stderr, "overlay: entry %d offset %#x outside the blob\n", k, c.ip);
        return false;
    }
    uint16_t sp0 = (uint16_t)(c.r[R_SP] + 4);
    long n = 0;
    while (step(&c) && !c.err) {
        if (++n > MAX_STEPS) {
            fprintf(stderr, "overlay: entry %d does not return\n", k);
            return false;
        }
    }
    if (c.err) return false;
    if (c.r[R_SP] != sp0 || c.s[S_DS] != SEG_GAME) {
        fprintf(stderr, "overlay: entry %d returned with SP %#x (want %#x), DS %#x\n", k, c.r[R_SP], sp0, c.s[S_DS]);
        return false;
    }
    if (ax) *ax = c.r[R_AX];
    return true;
}

#define GAME_SLOTS 0xe3c6
#define GAME_NAMES 0xe3d0

bool overlay_briefing(overlay *o, char dst[OVL_TEXT_SIZE], const uint16_t slots[5], const uint8_t names[5],
                      int variant, int rnd, int year)
{
    for (int i = 0; i < 5; i++) {
        o->game[GAME_SLOTS + 2 * i] = (uint8_t)slots[i];
        o->game[GAME_SLOTS + 2 * i + 1] = (uint8_t)(slots[i] >> 8);
        o->game[GAME_NAMES + i] = names[i];
    }
    memset(o->dst, 0, OVL_TEXT_SIZE);
    uint16_t a[6] = {0, SEG_DST, GAME_SLOTS, (uint16_t)variant, (uint16_t)rnd, (uint16_t)year};
    bool ok = call_entry(o, 0, a, 6, NULL);
    memcpy(dst, o->dst, OVL_TEXT_SIZE);
    return ok;
}

bool overlay_kill(overlay *o, int target_index)
{
    uint16_t a[1] = {(uint16_t)target_index};
    return call_entry(o, 1, a, 1, NULL);
}

bool overlay_event(overlay *o, int code)
{
    uint16_t a[1] = {(uint16_t)code};
    return call_entry(o, 2, a, 1, NULL);
}

bool overlay_debrief(overlay *o, char dst[OVL_TEXT_SIZE], int landing, int year, int16_t *score)
{
    memset(o->dst, 0, OVL_TEXT_SIZE);
    uint16_t a[4] = {0, SEG_DST, (uint16_t)landing, (uint16_t)year}, ax = 0;
    bool ok = call_entry(o, 3, a, 4, &ax);
    memcpy(dst, o->dst, OVL_TEXT_SIZE);
    if (score) *score = (int16_t)ax;
    return ok;
}
