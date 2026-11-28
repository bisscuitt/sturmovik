/* Su-25 flight model, exact port of seg 34b6 (see fm.h, docs/formats/fmd.md).
 *
 * Every routine below names its original offset. The block, the player object and the FM
 * globals are kept as the original memory image and every operation uses the same 16/32-bit
 * helper the original calls (MSC __aFlmul/__aFldiv/__aFlshr, EA lmul 2cc5:009c, fixdiv 00fe,
 * muldiv 01b6, imul_long 019c), including their truncation and overflow behaviour. */
#include "fm.h"

#include <string.h>

#include "exe.h"
#include "fixmath.h"
#include "rng.h"

/* ------------------------------------------------------------------ memory image */
#define U32(x) ((uint32_t)(x))

static inline int8_t B(const fm_t *f, int o) { return (int8_t)f->b[o]; }
static inline void SB(fm_t *f, int o, int v) { f->b[o] = (uint8_t)v; }
static inline int16_t W(const fm_t *f, int o) { return (int16_t)(f->b[o] | f->b[o + 1] << 8); }
static inline void SW(fm_t *f, int o, int v)
{
    f->b[o] = (uint8_t)v;
    f->b[o + 1] = (uint8_t)(v >> 8);
}
static inline int32_t L(const fm_t *f, int o) { return (int32_t)(f->b[o] | f->b[o + 1] << 8 | f->b[o + 2] << 16 | U32(f->b[o + 3]) << 24); }
static inline void SL(fm_t *f, int o, int32_t v)
{
    SW(f, o, (int)(v & 0xffff));
    SW(f, o + 2, (int)(U32(v) >> 16));
}
static inline void AL(fm_t *f, int o, int32_t v) { SL(f, o, (int32_t)(U32(L(f, o)) + U32(v))); }

/* player object */
enum { OX = 6, OY = 0xa, OZ = 0xe, OHEAD = 0x12, OPITCH = 0x14, OROLL = 0x16 };
static inline int32_t OL(const fm_t *f, int o) { return (int32_t)(f->obj[o] | f->obj[o + 1] << 8 | f->obj[o + 2] << 16 | U32(f->obj[o + 3]) << 24); }
static inline void OSL(fm_t *f, int o, int32_t v)
{
    for (int i = 0; i < 4; i++) f->obj[o + i] = (uint8_t)(U32(v) >> (8 * i));
}
static inline int16_t OW(const fm_t *f, int o) { return (int16_t)(f->obj[o] | f->obj[o + 1] << 8); }
static inline void OSW(fm_t *f, int o, int v)
{
    f->obj[o] = (uint8_t)v;
    f->obj[o + 1] = (uint8_t)(v >> 8);
}

/* curves */
static inline int8_t CB(const fm_t *f, int c, int o) { return (int8_t)f->fme[c + o]; }
static inline int16_t CW(const fm_t *f, int c, int o) { return (int16_t)(f->fme[c + o] | f->fme[c + o + 1] << 8); }

/* ------------------------------------------------------------------ arithmetic helpers */
static inline int32_t neg32(int32_t v) { return (int32_t)(0u - U32(v)); }
static inline int32_t add32(int32_t a, int32_t b) { return (int32_t)(U32(a) + U32(b)); }
static inline int32_t sub32(int32_t a, int32_t b) { return (int32_t)(U32(a) - U32(b)); }
/* __aFlshr 1000:0240 */
static inline int32_t sar(int32_t v, int n) { return v >> n; }
/* CWD; MOV DH,DL; MOV DL,AH; MOV AH,AL; SUB AL,AL : int16 -> long << 8 */
static inline int32_t w8(int16_t v) { return (int32_t)(U32((int32_t)v) << 8); }
/* the same on a long (top byte lost) */
static inline int32_t l8(int32_t v) { return (int32_t)(U32(v) << 8); }
/* __aFlmul 1000:0564 */
static inline int32_t lmul(int32_t a, int32_t b) { return (int32_t)(U32(a) * U32(b)); }
/* __aFldiv 1000:04c8 (truncating) */
static inline int32_t ldiv32(int32_t a, int32_t b)
{
    if (b == 0) return 0; /* the original traps; never reached in practice */
    if (a == INT32_MIN && b == -1) return a;
    return a / b;
}
/* lmul_signed 2cc5:009c: sign * ((|a|*|b|) >> 16) mod 2^32 */
static int32_t fmul(int32_t a, int32_t b)
{
    int neg = 0;
    uint32_t ua = U32(a), ub = U32(b);
    if (a < 0) ua = 0u - ua, neg ^= 1;
    if (b < 0) ub = 0u - ub, neg ^= 1;
    uint32_t r = (uint32_t)(((uint64_t)ua * ub) >> 16);
    return (int32_t)(neg ? 0u - r : r);
}
/* fixdiv_16_16 2cc5:00fe: (num << 16) / den with the original's quirks: a divisor >= 2^16 is
 * shifted down together with the numerator, and an overflowing quotient yields 0 (or 0x10000
 * when the signs differ) because the saturation jumps past its own value. */
static int32_t fdiv(int32_t num, int32_t den)
{
    int neg = 0;
    uint32_t n = U32(num), d = U32(den);
    if (num < 0) n = 0u - n, neg ^= 1;
    if (den < 0) d = 0u - d, neg ^= 1;
    while (d >> 16) {
        n = U32((int32_t)n >> 1);
        d = U32((int32_t)d >> 1);
    }
    uint32_t dl = d & 0xffff, nh = n >> 16, nl = n & 0xffff, r;
    if (dl == 0) return 0; /* DIV by zero in the original */
    if (nh >= dl) {
        r = (uint32_t)(neg ? 0xffffu : 0u) << 16; /* DX = sign mask, AX = 0 */
    } else {
        uint32_t q1 = ((nh << 16) | nl) / dl, rem = ((nh << 16) | nl) % dl;
        uint32_t q0 = (rem << 16) / dl;
        r = (q1 << 16) | (q0 & 0xffff);
    }
    return (int32_t)(neg ? 0u - r : r);
}
/* muldiv 2cc5:01b6: (int16)((long)a*b / c) */
static inline int16_t muldiv(int16_t a, int16_t b, int16_t c)
{
    if (c == 0) return 0;
    return (int16_t)(((int32_t)a * b) / c);
}
static inline int16_t abs16(int16_t v) { return (int16_t)((v ^ (v >> 15)) - (v >> 15)); }
/* angle_norm 1ec0:49c0 on the 16-bit value */
static inline int nrm(int32_t v) { return fx_angle_norm((int16_t)v); }
/* sin_q14 1ec0:788e / cos_q14 78db for any 16-bit argument: out-of-range angles (only the
 * uninitialised locals of 1666 produce them) index the table segment 3af9 out of bounds, so
 * read the EXE image the same way */
static int16_t qtab(int i) { return exe_s16(exe_lin(0x3af9, 0) + (uint16_t)(2 * i + 5)); }
static int16_t qsin(int16_t b)
{
    if (b < 0x2d0) return qtab(b);
    if (b < 0x5a0) return qtab(0x5a0 - b);
    if (b < 0x870) return (int16_t)-qtab(b - 0x5a0);
    return (int16_t)-qtab(0xb40 - b);
}
static int16_t qcos(int16_t a)
{
    int16_t b = (int16_t)(a + 0x2d0);
    if (!(b < 0xb40)) b = (int16_t)(b - 0xb40);
    return qsin(b);
}
/* sin_fixed 1ec0:7936 / cos_fixed 794c: Q14 << 2 as a long */
static inline int32_t fsin(int a) { return (int32_t)qsin((int16_t)a) * 4; }
static inline int32_t fcos(int a) { return (int32_t)qcos((int16_t)a) * 4; }
static inline int32_t sx16(int32_t v) { return (int16_t)(U32(v) >> 16); }

/* ------------------------------------------------------------------ hooks */
static int hk_collide(fm_t *f, const int32_t pos[3], int32_t gear, fm_hit *h)
{
    return f->hooks.collide ? f->hooks.collide(f->hooks.user, pos, gear, h) : 0;
}
static int32_t hk_runway_a(fm_t *f) { return f->hooks.runway_a ? f->hooks.runway_a(f->hooks.user) : 0x7fffffff; }
static int32_t hk_runway_b(fm_t *f) { return f->hooks.runway_b ? f->hooks.runway_b(f->hooks.user) : 0x7fffffff; }
static int hk_home(fm_t *f) { return f->hooks.near_home ? f->hooks.near_home(f->hooks.user) : 0; }
static void hk_msg(fm_t *f, int off, int sec)
{
    if (f->hooks.message) f->hooks.message(f->hooks.user, off, sec);
}
static void hk_sfx(fm_t *f, int which)
{
    if (f->hooks.sfx) f->hooks.sfx(f->hooks.user, which);
}

/* ------------------------------------------------------------------ block fields */
enum {
    R_ROLLIN = 0x00,   /* roll input / body roll rate p record */
    R_PITCHIN = 0x20,  /* pitch input / body pitch rate q */
    R_YAWIN = 0x40,    /* yaw input / body yaw rate r */
    R_EULER = 0x60,    /* Euler rates: +0 roll, +4 pitch, +8 heading (3 longs) */
    R_TURN = 0x6c,     /* coordinated-turn heading rate (record: +8 max, +0xc min) */
    R_ROLL = 0x8c,     /* roll angle, deg 24.8, wraps +-180 */
    R_PITCH = 0xac,    /* pitch angle, wraps +-90 */
    R_YAW = 0xcc,      /* heading (negated in the object), wraps +-180 */
    R_SPEED = 0xec,    /* forward airspeed */
    R_SIDE = 0x10c,    /* sideways speed */
    R_VERT = 0x12c,    /* vertical (body) speed, + = down */
    V_WORLD = 0x14c,   /* world velocity: +0 z (north), +4 x (east), +8 -y */
    D_WORLD = 0x178,   /* this tick's displacement z, x, -y */
    T_TURB = 0x184,    /* turbulence: +0x184 height band, +0x188 strength, +0x18a gust,
                          +0x18c next gust time, +0x190 gust end time */
    E_THRUST = 0x1a8,  /* engine thrust % (24.8) record: +4 = throttle 0x1ac */
    F_FUEL = 0x1fa,
    R_AOA = 0x21e,     /* angle of attack record */
    R_G = 0x23e,       /* load factor record (G, 24.8) */
    O_GROUND = 0x27c,  /* height of the surface under the aircraft (object top or 0) */
    O_GEAR = 0x284,    /* gear height (model descriptor +0x28) */
    O_STATUS = 0x2a6,
};

static inline int32_t gnd(const fm_t *f) { return add32(L(f, O_GROUND), L(f, O_GEAR)); }

/* ------------------------------------------------------------------ record helpers */
/* 31ac: move value (+0) toward target (+4) by rate*dt/256 */
static void rec_approach(fm_t *f, int32_t rate, int r)
{
    int32_t step = fmul(w8(f->dt), rate);
    int32_t d = sub32(L(f, r), L(f, r + 4)), ad = d < 0 ? neg32(d) : d;
    int16_t ah = (int16_t)(U32(ad) >> 16), sh = (int16_t)(U32(step) >> 16);
    int snap = ah < sh || (ah == sh && (U32(ad) & 0xffff) <= (U32(step) & 0xffff));
    if (snap) SL(f, r, L(f, r + 4));
    else if (d < 0) AL(f, r, step);
    else AL(f, r, neg32(step));
}
/* 26be: target 0 at the return rate +0x14 */
static void rec_center(fm_t *f, int r)
{
    SL(f, r + 4, 0);
    rec_approach(f, L(f, r + 0x14), r);
}
/* 2750: pull the value back inside [min,max] at rate +0x10 (target restored) */
static void rec_limit(fm_t *f, int32_t lo, int32_t hi, int r)
{
    int32_t save = L(f, r + 4), v = L(f, r);
    if (v > hi) {
        SL(f, r + 4, hi);
        rec_approach(f, L(f, r + 0x10), r);
    } else if (v < lo) {
        SL(f, r + 4, lo);
        rec_approach(f, L(f, r + 0x10), r);
    }
    SL(f, r + 4, save);
}
static void rec_limit_self(fm_t *f, int r) { rec_limit(f, L(f, r + 0xc), L(f, r + 8), r); }
/* 27c7: clamp a long into [lo,hi] (upper bound tested first) */
static void clamp_at(fm_t *f, int32_t lo, int32_t hi, int o)
{
    int32_t v = L(f, o);
    if (v > hi) SL(f, o, hi);
    else if (v < lo) SL(f, o, lo);
}
/* 280c / 28ce: stick (+-110 full) times the record rate +0x10, times dt */
static int32_t stick_rate(fm_t *f, int s, int r, int sign)
{
    int32_t rate = L(f, r + 0x10), v;
    if (sign < 0) rate = neg32(rate); /* 280c: positive stick drives the value negative */
    if (s > 0) {
        if (s >= 0x6e) v = rate;
        else v = sar(fdiv(fmul(l8(rate), s), 0x6e), 8);
    } else {
        if (s <= -0x6e) v = neg32(rate);
        else v = sar(fdiv(fmul(l8(neg32(rate)), s), -0x6e), 8);
    }
    return fmul(v, w8(f->dt));
}
/* 2990 == 2a5b: clamp the target (+4) into [min, max*stick/110] or [min*stick/-110, max] */
static void tgt_clamp(fm_t *f, int32_t lo, int32_t hi, int s, int r)
{
    if (s > 0) {
        if (s < 0x6e) hi = sar(fdiv(fmul(l8(hi), s), 0x6e), 8);
    } else if (s > -0x6e) {
        lo = sar(fdiv(fmul(l8(lo), s), -0x6e), 8);
    }
    clamp_at(f, lo, hi, r + 4);
}
/* 26df: scale a rate by sin(speed) below speed 90 (control authority) */
static void speed_scale(fm_t *f, int o)
{
    int32_t spd = L(f, R_SPEED);
    if (spd < 0x5a00) {
        int a = nrm(sar(spd, 5));
        SL(f, o, sar(fmul(l8(L(f, o)), fsin(a)), 8));
    }
}
/* 3239: wrap the value between +8 (max) and +0xc (min); returns 1 if wrapped */
static int rec_wrap(fm_t *f, int r)
{
    int32_t v = L(f, r), hi = L(f, r + 8), lo = L(f, r + 0xc);
    if (!(hi > v)) {
        AL(f, r, sub32(lo, hi));
        return 1;
    }
    if (lo > v) {
        AL(f, r, sub32(hi, lo));
        return 1;
    }
    return 0;
}
/* 1ff2: v += clamp(a, -lim(+0x14), +0x10) * dt, then pull back into [min,max] */
static void rec_integrate(fm_t *f, int32_t a, int r)
{
    if (L(f, r + 0x10) < a) a = L(f, r + 0x10);
    else if (neg32(L(f, r + 0x14)) > a) a = neg32(L(f, r + 0x14));
    AL(f, r, fmul(w8(f->dt), a));
    rec_limit_self(f, r);
}

/* ------------------------------------------------------------------ curves (.fme) */
/* 1502: curve with id (byte +0), or -1 */
static int curve(const fm_t *f, int id)
{
    for (int i = 0; i < 16; i++)
        if (CB(f, i * 0x24, 0) == id) return i * 0x24;
    return -1;
}
/* 1564: first speed of curve 1 (1 G stall speed at sea level), 0xa0 without one */
static int32_t curve1_speed(const fm_t *f)
{
    int c = curve(f, 1);
    return c < 0 ? 0xa0 : CW(f, c, 4);
}
/* 1136: linear interpolation (x - xa) * (yb - ya) / (xb - xa) + ya */
static int16_t interp(int16_t x, int16_t yb, int16_t xb, int16_t ya, int16_t xa)
{
    return (int16_t)(muldiv((int16_t)(x - xa), (int16_t)(yb - ya), (int16_t)(xb - xa)) + ya);
}
/* point i of a curve: +4 speed, +6 altitude/8 (raw y >> 11) */
#define PS(c, i) CW(f, c, 4 + 4 * (i))
#define PA(c, i) CW(f, c, 6 + 4 * (i))

/* 1168: below the stall boundary? */
static int env_low(const fm_t *f, int c)
{
    int16_t spd = W(f, 0xed);
    int32_t alt = sar(OL(f, OY), 8);
    if ((int32_t)W(f, 0x260) >= alt) {
        if (!((CW(f, c, 4) >> 1) >= spd)) return 0;
    } else if (CW(f, c, 4) > spd)
        return 1;
    int n = CB(f, c, 2);
    while (n && PS(c, n) > spd) n--;
    int16_t v = interp((int16_t)sar(alt, 3), PS(c, n + 1), PA(c, n + 1), PS(c, n), PA(c, n));
    if (B(f, 0x1a7)) v >>= 1;
    return spd < v;
}
/* 127f: above the ceiling? */
static int env_ceiling(const fm_t *f, int c)
{
    int32_t alt = sar(OL(f, OY), 0xb);
    int i = CB(f, c, 2), m = CB(f, c, 3);
    if ((int32_t)PA(c, i) < alt) return 2;
    if (m != i)
        while (!((int32_t)PA(c, i) <= alt)) {
            i++;
            if (i == m) break;
        }
    int j = i - 1;
    int16_t v = interp(W(f, 0xed), PA(c, i), PS(c, i), PA(c, j), PS(c, j));
    return alt > (int32_t)v ? 2 : 0;
}
/* 138a: beyond the speed boundary? */
static int env_fast(const fm_t *f, int c)
{
    int16_t spd = W(f, 0xed);
    int m = CB(f, c, 3);
    if (PS(c, m) < spd) return 3;
    int i = m, k = CB(f, c, 1) - 1;
    if (k != i)
        while (!(PS(c, i) <= spd)) {
            i++;
            if (i == k) break;
        }
    int j = i - 1;
    int16_t alt = (int16_t)sar(OL(f, OY), 0xb);
    int16_t v = interp(alt, PS(c, j), PA(c, j), PS(c, i), PA(c, i));
    return spd > v ? 3 : 0;
}
/* 1596: flight envelope for the current G: 0 inside, 1 stall, 2 ceiling, 3 overspeed */
static int envelope(const fm_t *f)
{
    int c = curve(f, W(f, 0x23f) + 1);
    if (c < 0) return 0;
    int16_t spd = W(f, 0xed);
    if (PS(c, CB(f, c, 2)) > spd) return env_low(f, c);
    int32_t alt = sar(OL(f, OY), 0xb);
    if (!((int32_t)PA(c, CB(f, c, 3)) > alt)) return env_ceiling(f, c);
    if (CW(f, c, 4 * CB(f, c, 1)) < spd) return env_fast(f, c);
    return 0;
}

/* ------------------------------------------------------------------ state changes */
/* 08ec */
static int set_state(fm_t *f, int32_t y, int st)
{
    if (st < 0 || st > 7) return 0;
    if (st == 1) {
        OSL(f, OY, y);
        SW(f, O_STATUS, 1);
        SL(f, R_VERT, 0);
        SL(f, R_PITCHIN, 0);
        SL(f, R_ROLLIN, 0);
        SL(f, R_TURN, 0);
        SL(f, R_YAWIN, 0);
        SL(f, 0x15c, 0);
        SL(f, R_PITCH, 0);
        SL(f, R_ROLL, 0);
        OSW(f, OPITCH, 0);
        OSW(f, OROLL, 0);
    } else if (st == 2) {
        SW(f, O_STATUS, 2);
        SL(f, 0x1ac, 0);
        if (add32(gnd(f), L(f, 0x1a2)) < OL(f, OY)) {
            SL(f, 0xb0, (int32_t)0xffffc400); /* nose down 60 deg */
        } else {
            if (gnd(f) > OL(f, OY)) OSL(f, OY, gnd(f));
            int32_t roll = L(f, R_ROLL);
            SL(f, 0x90, roll > 0x5a00 ? 0xb400 : roll < -0x5a00 ? (int32_t)0xffff4c00 : 0);
            SL(f, 0xb0, 0);
            SL(f, 0x110, 0);
            SL(f, 0xf0, 0);
            SL(f, 0x130, 0x1400);
            SL(f, R_YAWIN, 0);
            SL(f, R_PITCHIN, 0);
            SL(f, R_ROLLIN, 0);
            SL(f, R_TURN, 0);
        }
    } else if (st == 7) {
        SW(f, O_STATUS, 7);
        SL(f, 0xb0, w8(W(f, 0x272)));
        SW(f, 0x278, W(f, 0x276));
    }
    return 1;
}
/* 02ec: touchdown outside the limits (gear up, bank, pitch, speeds) */
static int landing_bad(const fm_t *f)
{
    if (f->easy_landings) return 0;
    if (!B(f, 0x1a6)) return 1;
    if (B(f, 0x19f) <= abs16(W(f, 0x8d))) return 1;
    if (B(f, 0x19e) <= abs16(W(f, 0xad))) return 1;
    if (abs16(W(f, 0xed)) >= W(f, 0x198)) return 1;
    if (abs16(W(f, 0x10d)) >= W(f, 0x19a)) return 1;
    if (abs16(W(f, 0x12d)) >= W(f, 0x19c)) return 1;
    return 0;
}
/* 036e */
static int on_runway(fm_t *f)
{
    int32_t a = hk_runway_a(f), b = hk_runway_b(f);
    if (a > b) a = b;
    return a <= 0;
}
/* 03b7: ground contact */
static void ground_contact(fm_t *f)
{
    if (!(add32(gnd(f), L(f, 0x1a2)) > OL(f, OY))) return;
    if (W(f, O_STATUS) < 5) {
        if (gnd(f) >= OL(f, OY)) OSL(f, OY, gnd(f));
        if (W(f, O_STATUS) == 2) set_state(f, OL(f, OY), 2);
        SW(f, 0x2a0, -1);
        return;
    }
    if (W(f, O_STATUS) != 2) {
        if (W(f, 0xee) < 0) SL(f, R_SPEED, 0);
        if (!landing_bad(f) && on_runway(f)) {
            SL(f, R_ROLL, 0);
            SB(f, 0x1a1, B(f, 0x2b6));
            SW(f, O_STATUS, 1);
            hk_sfx(f, 0x0378);
        } else {
            OSL(f, OY, gnd(f));
            set_state(f, OL(f, OY), 2);
            SW(f, 0x2a0, -1);
        }
    }
    SL(f, R_TURN, 0);
    SL(f, R_YAWIN, 0);
}
/* 0527 */
static void status_edge(fm_t *f)
{
    int prev = W(f, 0x2a8);
    if (W(f, O_STATUS) == prev) {
        f->b[0x2b4] &= 0xfe;
        SB(f, 0x2b0, 0);
    } else {
        f->b[0x2b4] |= 1;
        SB(f, 0x2b0, 1);
        SW(f, 0x2aa, prev);
        SW(f, 0x2a8, W(f, O_STATUS));
    }
}
/* 0561: on the ground, pitch follows the gear geometry */
static void ground_attitude(fm_t *f)
{
    if (W(f, O_STATUS) != 1) return;
    if (gnd(f) >= OL(f, OY)) OSL(f, OY, gnd(f));
    int32_t lim = 0;
    if (!(add32(gnd(f), L(f, 0x1a2)) < OL(f, OY)) && B(f, 0x1a6)) {
        int32_t dy = add32(add32(sub32(L(f, O_GROUND), OL(f, OY)), L(f, O_GEAR)), L(f, 0x1a2));
        int32_t t = fmul(w8(B(f, 0x1a0)), dy);
        lim = sar(fdiv(t, sar(L(f, 0x1a2), 8)), 8);
    }
    if (f->sy != 0 && L(f, R_PITCH) > lim && gnd(f) != OL(f, OY)) return;
    if (L(f, R_PITCH) > lim) SL(f, R_PITCH, lim);
    OSW(f, OPITCH, nrm(sar(add32(w8(B(f, 0x1a1)), L(f, R_PITCH)), 5)));
}
/* 0716 */
static void ground_init(fm_t *f)
{
    if (B(f, 0x1a0) != 0 && B(f, 0x1a1) != 0) SB(f, 0x1a0, B(f, 0x1a0) - B(f, 0x1a1));
    SW(f, O_STATUS, 1);
    ground_attitude(f);
}

/* ------------------------------------------------------------------ engine (0e54) */
static void engine(fm_t *f)
{
    int was_empty = L(f, F_FUEL) == 0;
    if (L(f, E_THRUST) != L(f, 0x1ac) && W(f, O_STATUS) != 8) {
        AL(f, 0x1d2, f->dt);
        if (L(f, 0x1d2) >= L(f, 0x1d6))
            rec_approach(f, L(f, E_THRUST) >= L(f, 0x1ac) ? L(f, 0x1bc) : L(f, 0x1b8), E_THRUST);
    }
    if (L(f, 0x1ac) > 0) {
        AL(f, 0x1fe, f->dt);
        if (L(f, 0x1fe) >= 0x100) {
            int32_t burn = ldiv32(lmul(ldiv32(lmul(sar(L(f, 0x20a), 8), L(f, 0x1fe)), 0x100), L(f, E_THRUST)), 100);
            int32_t fuel = sub32(L(f, F_FUEL), burn);
            SL(f, F_FUEL, fuel < 0 ? 0 : fuel);
            SL(f, 0x1fe, 0);
        }
    }
    if (L(f, F_FUEL) == 0 && !was_empty) {
        hk_msg(f, 0x1ce, 4);
        SL(f, 0x1ac, 0);
    }
}

/* ------------------------------------------------------------------ forces (2082) */
/* 1854: thrust minus ram drag */
static void f_thrust(fm_t *f)
{
    if (L(f, F_FUEL) == 0 || !(L(f, E_THRUST) > 0)) return;
    int32_t t = L(f, E_THRUST);
    if (f->b[0x2b4] & 8) t = ldiv32(lmul(sar(L(f, 0x1c0), 8), t), sar(L(f, 0x1b0), 8));
    int32_t t2 = lmul(ldiv32(lmul(sar(L(f, 0x1e2), 8), sar(t, 8)), sar(L(f, 0x1b0), 8)), W(f, 0x21a));
    int32_t t3 = lmul(sar(t2, 8), W(f, 0x26a));
    int32_t d = sar(fdiv(fmul(l8(sar(t3, 1)), L(f, R_SPEED)), L(f, 0xf4)), 8);
    f->force[0] = add32(f->force[0], sub32(t3, d));
}
/* 19b8: drag, induced drag, gear/airbrake/wheel-brake drag, side force */
static void f_drag(fm_t *f)
{
    int32_t a = l8((int32_t)W(f, 0x1e4) * W(f, 0x21a));
    int32_t b = l8(ldiv32(lmul(sar(L(f, R_SPEED), 8), sar(a, 9)), sar(L(f, 0xf4), 8)));
    b = lmul(sar(b, 8), L(f, 0x266));
    if (L(f, R_SPEED) > 0) {
        int32_t m = sar(L(f, 0x1e2), 3);
        if (m >= b) b = m;
    }
    f->force[0] = sub32(f->force[0], b);
    if (L(f, R_SPEED) > 0 && L(f, R_AOA) != 0) {
        int32_t c = ldiv32(L(f, 0x1e2), W(f, 0x25e));
        c = lmul(lmul(W(f, 0x260), W(f, 0x260)), c);
        int ang = nrm(sar(L(f, R_AOA), 5));
        c = sar(lmul(sar(c, 8), fsin(ang)), 8);
        c = lmul(c, sar(L(f, R_G), 8));
        if (c < 0) c = neg32(c);
        f->force[0] = sub32(f->force[0], c);
    }
    int32_t d = l8(ldiv32(lmul(sar(L(f, R_SPEED), 8), sar(L(f, 0x1e2), 8)), sar(L(f, 0xf4), 8)));
    if (B(f, 0x1a6)) f->force[0] = sub32(f->force[0], sar(d, 3));
    if (B(f, 0x1a7)) f->force[0] = sub32(f->force[0], sar(d, 1));
    if (f->b[0x2b4] & 0x10) {
        f->force[0] = sub32(f->force[0], lmul(W(f, 0x27a), sar(d, 8)));
        if (W(f, O_STATUS) == 1) f->force[0] = sub32(f->force[0], d);
    }
    if (L(f, R_SPEED) == 0) return;
    int32_t e = l8(ldiv32(lmul(sar((int32_t)(U32(L(f, 0x1e2)) << 1), 8), sar(L(f, R_SIDE), 8)), sar(L(f, 0x114), 8)));
    if (L(f, R_SIDE) > 0) {
        int32_t m = sar(L(f, 0x1e2), 3);
        if (m >= e) e = m;
    } else if (L(f, R_SIDE) < 0) {
        int32_t m = sar(neg32(L(f, 0x1e2)), 3);
        if (m <= e) e = m;
    }
    f->force[1] = sub32(f->force[1], e);
}
/* 1d93: lift and vertical damping */
static void f_lift(fm_t *f)
{
    int32_t c1 = curve1_speed(f);
    if (!(sar(L(f, R_SPEED), 8) < c1) || c1 == 0) {
        int32_t w = sar(L(f, 0x1e2), 8);
        w = lmul(sar(w, 8), W(f, 0x26a));
        w = lmul(sar(w, 8), L(f, 0x262));
        f->force[2] = sub32(f->force[2], l8(w));
    }
    f->force[2] = add32(f->force[2], sar(fdiv(fmul(l8(L(f, 0x1e2)), L(f, R_VERT)), L(f, 0x138)), 8));
}
/* 1e8e: gravity in body axes */
static void f_gravity(fm_t *f)
{
    int roll = nrm(sar(add32(L(f, R_ROLL), 0x10), 5));
    int pitch = nrm(sar(add32(L(f, R_PITCH), 0x10), 5));
    int32_t m = W(f, 0x21c), g = L(f, 0x16c);
    int32_t t = neg32(sar(lmul(sar(g, 8), fsin(pitch)), 8));
    f->force[0] = add32(f->force[0], lmul(m, t));
    int32_t g2 = sar(lmul(sar(g, 8), fcos(pitch)), 8);
    t = sar(lmul(sar(g2, 8), fsin(roll)), 8);
    f->force[1] = add32(f->force[1], lmul(m, t));
    t = sar(lmul(sar(g2, 8), fcos(roll)), 8);
    f->force[2] = add32(f->force[2], lmul(m, t));
}
static void forces(fm_t *f)
{
    f->force[0] = f->force[1] = f->force[2] = 0;
    f_thrust(f);
    f_drag(f);
    f_lift(f);
    f_gravity(f);
    int32_t m = W(f, 0x21c);
    f->accel[0] = ldiv32(f->force[0], m);
    rec_integrate(f, f->accel[0], R_SPEED);
    f->accel[1] = ldiv32(f->force[1], m);
    rec_integrate(f, f->accel[1], R_SIDE);
    f->accel[2] = ldiv32(f->force[2], m);
    rec_integrate(f, f->accel[2], R_VERT);
}

/* ------------------------------------------------------------------ 1666: turn coordination */
static void turn_rates(fm_t *f)
{
    int roll = f->last_roll, pitch = f->last_pitch; /* uninitialised locals in the original */
    if (L(f, R_SPEED) > 0) {
        int32_t h = sar(L(f, R_TURN + 8), 1);
        roll = nrm(sar(add32(L(f, R_ROLL), 0x10), 5));
        pitch = nrm(sar(add32(L(f, R_PITCH), 0x10), 5));
        int32_t t = sar(fmul(l8(L(f, R_SPEED)), fcos(roll)), 8), r;
        if (t == 0) r = lmul(fsin(roll), h);
        else r = ldiv32(lmul(fsin(roll), h), t);
        if (roll > 0x2d0 && roll < 0x870) r = neg32(r);
        SL(f, R_TURN, r);
        clamp_at(f, L(f, R_TURN + 0xc), L(f, R_TURN + 8), R_TURN);
        SL(f, R_TURN, sx16(add32(lmul(L(f, R_TURN), fcos(pitch)), 0x8000)));
        speed_scale(f, R_TURN);
    } else {
        SL(f, R_TURN, 0);
    }
    SL(f, R_YAWIN, sx16(add32(lmul(fsin(nrm(roll)), L(f, 0x48)), 0x8000)));
    SL(f, R_YAWIN, sx16(add32(lmul(fcos(pitch), L(f, R_YAWIN)), 0x8000)));
}

/* ------------------------------------------------------------------ per-status steps */
static void trim_slew(fm_t *f)
{
    int8_t c = B(f, 0x2b7);
    if (B(f, 0x1a1) != c) {
        SW(f, 0x2b8, W(f, 0x2b8) + 1);
        if (W(f, 0x2b8) > 0) {
            SW(f, 0x2b8, 0);
            SB(f, 0x1a1, B(f, 0x1a1) > c ? B(f, 0x1a1) - 4 : B(f, 0x1a1) + 4);
        }
    }
}
/* roll/yaw input records (shared by 0b5b and 2331) */
static void roll_input(fm_t *f)
{
    /* The stack slots 1666 later reads as roll/pitch when the speed is <= 0 hold what the
     * last call made here left behind: rec_limit 2750's saved target (high word) and its
     * pushed BP (the step routine's frame pointer), or 26be's return address 0x26db and the
     * low word of 31ac's step. */
    if (f->sx != 0) {
        AL(f, R_ROLLIN + 4, stick_rate(f, f->sx, R_ROLLIN, 1));
        tgt_clamp(f, L(f, R_ROLLIN + 0xc), L(f, R_ROLLIN + 8), f->sx, R_ROLLIN);
        rec_approach(f, L(f, R_ROLLIN + 0x10), R_ROLLIN);
        speed_scale(f, R_ROLLIN);
        AL(f, R_YAWIN, stick_rate(f, (int16_t)-f->sx, R_YAWIN, 1));
        f->last_roll = (int16_t)(U32(L(f, R_YAWIN + 4)) >> 16);
        f->last_pitch = (int16_t)f->stack_bp;
        rec_limit_self(f, R_YAWIN);
    } else {
        rec_center(f, R_ROLLIN);
        f->last_roll = 0x26db;
        f->last_pitch = (int16_t)fmul(w8(f->dt), L(f, R_YAWIN + 0x14));
        rec_center(f, R_YAWIN);
    }
}
/* 214f (via 0b4c): on the ground */
static void step_ground(fm_t *f)
{
    SL(f, R_PITCH, 0); /* 0778 */
    SL(f, R_ROLLIN, 0);
    if (W(f, 0xed) < 5) f->sy = 0;
    if (f->sy != 0) {
        AL(f, R_PITCHIN, stick_rate(f, (int16_t)-f->sy, R_PITCHIN, -1));
        rec_limit_self(f, R_PITCHIN);
    } else
        rec_center(f, R_PITCHIN);
    if (W(f, 0xed) < 5) f->sx = 0;
    if (f->sx != 0) {
        AL(f, R_YAWIN, stick_rate(f, f->sx, R_YAWIN, 1));
        rec_limit_self(f, R_YAWIN);
    } else
        rec_center(f, R_YAWIN);
    SL(f, R_TURN, 0);
    rec_center(f, R_G);
    rec_center(f, R_AOA);
    forces(f);
    if ((f->b[0x2b4] & 0x10) && L(f, R_SPEED) < 0) SL(f, R_SPEED, 0);
    if (L(f, R_SPEED) == 0 && f->mission_end == -1 && hk_home(f)) f->mission_end = (int16_t)(f->clock_sec + 4);
    SL(f, R_SIDE, 0);
    if (W(f, 0x12e) < 0) {
        if (!(add32(gnd(f), L(f, 0x1a2)) > OL(f, OY))) SW(f, O_STATUS, 6);
    } else if (gnd(f) >= OL(f, OY))
        SL(f, R_VERT, 0);
}
/* 0b5b: stalled */
static void step_stall(fm_t *f)
{
    trim_slew(f);
    int k = 0;
    int c = curve(f, W(f, 0x23f) + 1);
    if (c >= 0) {
        int16_t spd = W(f, 0xed);
        int32_t alt = sar(OL(f, OY), 8);
        if (B(f, 0x1a7)) spd = (int16_t)(spd + (spd >> 1));
        int n = CB(f, c, 2);
        while (n && PS(c, n) > spd) n--;
        int16_t v = interp((int16_t)sar(alt, 3), PS(c, n + 1), PA(c, n + 1), PS(c, n), PA(c, n));
        k = (int16_t)((v - spd) * 4);
        if (k < 0) k = 0;
        if (k > 0x32) k = 0x32;
        k += 0x28;
    }
    if (W(f, 0x8d) > 0x5a || W(f, 0x8d) < -0x5a) f->sy = (int16_t)(f->sy + k);
    else f->sy = (int16_t)(f->sy - k);
    if (f->sy != 0) {
        AL(f, R_PITCHIN + 4, stick_rate(f, (int16_t)-f->sy, R_PITCHIN, -1));
        tgt_clamp(f, L(f, R_PITCHIN + 0xc), L(f, R_PITCHIN + 8), f->sy, R_PITCHIN);
        rec_approach(f, L(f, R_PITCHIN + 0x10), R_PITCHIN);
    } else
        rec_center(f, R_PITCHIN);
    f->sx = (int16_t)(f->sx >> 3);
    roll_input(f);
    rec_center(f, R_AOA);
    rec_center(f, R_G);
    f->last_roll = 0x26db; /* stack residue of the 26be call above (see roll_input) */
    f->last_pitch = (int16_t)fmul(w8(f->dt), L(f, R_G + 0x14));
    turn_rates(f);
    forces(f);
    SW(f, 0x278, W(f, 0x278) - f->dt);
    if (W(f, 0x278) < 0) SW(f, 0x278, 0);
    if (W(f, 0x278) <= 0 && envelope(f) != 1) SW(f, O_STATUS, 6);
}
/* 2331: flying */
static void step_fly(fm_t *f)
{
    trim_slew(f);
    if (f->sy != 0) {
        AL(f, R_G + 4, stick_rate(f, (int16_t)-f->sy, R_G, -1));
        tgt_clamp(f, L(f, R_G + 0xc), L(f, R_G + 8), f->sy, R_G);
        rec_approach(f, L(f, R_G + 0x10), R_G);
        AL(f, R_PITCHIN + 4, stick_rate(f, (int16_t)-f->sy, R_PITCHIN, -1));
        tgt_clamp(f, L(f, R_PITCHIN + 0xc), L(f, R_PITCHIN + 8), f->sy, R_PITCHIN);
        rec_approach(f, L(f, R_PITCHIN + 0x10), R_PITCHIN);
        speed_scale(f, R_PITCHIN);
    } else {
        rec_center(f, R_G);
        rec_center(f, R_PITCHIN);
    }
    if (L(f, R_G) != 0) {
        int32_t lim, cc;
        if (L(f, R_G) > 0) lim = L(f, R_G + 8), cc = 0x6e;
        else lim = L(f, R_G + 0xc), cc = -0x6e;
        int16_t s = (int16_t)ldiv32(lmul(L(f, R_G), cc), lim);
        AL(f, R_AOA, stick_rate(f, s, R_AOA, -1));
        rec_limit_self(f, R_AOA);
    } else
        rec_center(f, R_AOA);
    roll_input(f);
    turn_rates(f);
    forces(f);
    int r = envelope(f);
    if (r == 1) set_state(f, 0, 7);
    else if (r == 2) {
        hk_msg(f, 0x246, 1);
        if (W(f, 0x26a) != 0) {
            SW(f, 0x270, W(f, 0x26a));
            SW(f, 0x26a, 0);
        }
    } else if (r == 3 && L(f, 0x26c) == 0) {
        SL(f, 0x26c, L(f, 0x266));
        SL(f, 0x266, (int32_t)(U32(L(f, 0x266)) << 1));
    }
    if (W(f, 0x26a) == 0 && r != 2) SW(f, 0x26a, W(f, 0x270));
    else if (L(f, 0x26c) != 0 && r != 3) {
        SL(f, 0x266, L(f, 0x26c));
        SL(f, 0x26c, 0);
    }
}

/* ------------------------------------------------------------------ kinematics */
/* 3364: body rates (+0 p, +0x20 q, +0x40 r) -> Euler rates at +0x60 */
static void body_to_euler(fm_t *f, int pitch, int roll)
{
    if (pitch > 600) {
        if (pitch < 0x870) pitch = 600;
        else if (pitch < 0x8e8) pitch = 0x8e8;
    }
    int32_t r8 = l8(L(f, R_YAWIN)), q8 = l8(L(f, R_PITCHIN));
    int32_t a = fdiv(fmul(fcos(roll), r8), fcos(pitch));
    int32_t b = fdiv(fmul(fsin(roll), q8), fcos(pitch));
    AL(f, R_EULER + 8, sar(b, 8));
    AL(f, R_EULER + 8, sar(a, 8));
    SL(f, R_EULER, sar(fmul(fsin(pitch), a), 8));
    AL(f, R_EULER, sar(fmul(fsin(pitch), b), 8));
    AL(f, R_EULER, L(f, R_ROLLIN));
    SL(f, R_EULER + 4, neg32(sar(fmul(fsin(roll), r8), 8)));
    AL(f, R_EULER + 4, sar(fmul(fcos(roll), q8), 8));
}
/* matrix_from_angles 1ec0:453a (rz(roll), then rx(pitch), ry(heading) premultiplied by
 * 1ec0:adbe: m = t * m, each element hi16(sum << 2)) */
static void mat_mul(const int16_t t[9], int16_t m[9])
{
    int16_t r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int32_t s = (int32_t)(U32((int32_t)t[i * 3] * m[j]) + U32((int32_t)t[i * 3 + 1] * m[3 + j]) + U32((int32_t)t[i * 3 + 2] * m[6 + j]));
            r[i * 3 + j] = (int16_t)(U32(s) << 2 >> 16);
        }
    memcpy(m, r, sizeof r);
}
static void mat_from_angles(int16_t m[9], int head, int pitch, int roll)
{
    int16_t c = qcos((int16_t)roll), s = qsin((int16_t)roll);
    int16_t rz[9] = {c, s, 0, (int16_t)-s, c, 0, 0, 0, 0x4000};
    memcpy(m, rz, sizeof rz);
    c = qcos((int16_t)pitch), s = qsin((int16_t)pitch);
    int16_t rx[9] = {0x4000, 0, 0, 0, c, s, 0, (int16_t)-s, c};
    mat_mul(rx, m);
    c = qcos((int16_t)head), s = qsin((int16_t)head);
    int16_t ry[9] = {c, 0, (int16_t)-s, 0, 0x4000, 0, s, 0, c};
    mat_mul(ry, m);
}
/* 329d: body speeds (+0xec fwd, +0x10c side, +0x12c down) -> world velocity at +0x14c */
static void body_to_world(fm_t *f, int head, int pitch, int roll)
{
    int16_t m[9];
    mat_from_angles(m, head, pitch, roll);
    int16_t v[3] = {(int16_t)(U32(l8(L(f, R_SIDE))) >> 16), (int16_t)(U32(neg32(l8(L(f, R_VERT)))) >> 16),
                    (int16_t)(U32(l8(L(f, R_SPEED))) >> 16)};
    int32_t o[3];
    for (int i = 0; i < 3; i++) {
        int32_t s = (int32_t)(U32((int32_t)m[i * 3] * v[0]) + U32((int32_t)m[i * 3 + 1] * v[1]) + U32((int32_t)m[i * 3 + 2] * v[2]));
        o[i] = (int32_t)(U32(s) << 2);
    }
    SL(f, V_WORLD, sar(o[2], 8));
    SL(f, V_WORLD + 4, sar(o[0], 8));
    SL(f, V_WORLD + 8, neg32(sar(o[1], 8)));
}
/* 350a */
static void kinematics(fm_t *f)
{
    int roll = nrm(sar(L(f, R_ROLL), 5)), pitch = nrm(sar(L(f, R_PITCH), 5));
    body_to_world(f, nrm(sar(neg32(L(f, R_YAW)), 5)), pitch, roll);
    SL(f, R_EULER + 8, L(f, R_TURN));
    body_to_euler(f, nrm(sar(L(f, R_PITCH), 5)), nrm(sar(L(f, R_ROLL), 5)));
}
/* 35cf: integrate displacement and attitude */
static void integrate(fm_t *f)
{
    int32_t t = w8(f->dt);
    SL(f, D_WORLD, fmul(t, L(f, V_WORLD)));
    SL(f, D_WORLD + 4, fmul(t, L(f, V_WORLD + 4)));
    SL(f, D_WORLD + 8, fmul(t, L(f, V_WORLD + 8)));
    AL(f, R_ROLL, fmul(t, L(f, R_EULER)));
    rec_wrap(f, R_ROLL);
    AL(f, R_PITCH, fmul(t, L(f, R_EULER + 4)));
    if (rec_wrap(f, R_PITCH)) { /* over the top: mirror pitch, flip roll and heading */
        SL(f, R_PITCH, neg32(L(f, R_PITCH)));
        AL(f, R_ROLL, L(f, R_ROLL + 0xc));
        rec_wrap(f, R_ROLL);
        AL(f, R_YAW, L(f, R_YAW + 0xc));
        rec_wrap(f, R_YAW);
    }
    AL(f, R_YAW, fmul(t, L(f, R_EULER + 8)));
    rec_wrap(f, R_YAW);
}
/* 2b26: move the object, keep it above the surface and inside the world */
static void move_object(fm_t *f)
{
    OSL(f, OZ, add32(OL(f, OZ), L(f, D_WORLD)));
    OSL(f, OX, add32(OL(f, OX), L(f, D_WORLD + 4)));
    OSL(f, OY, sub32(OL(f, OY), L(f, D_WORLD + 8)));
    if (gnd(f) >= OL(f, OY)) OSL(f, OY, gnd(f));
    int32_t x = OL(f, OX), z = OL(f, OZ);
    if (x < f->world_min_x) x = f->world_min_x;
    if (x > f->world_max_x) x = f->world_max_x;
    if (z < f->world_min_z) z = f->world_min_z;
    if (z > f->world_max_z) z = f->world_max_z;
    OSL(f, OX, x);
    OSL(f, OZ, z);
    OSW(f, OROLL, nrm(sar(L(f, R_ROLL), 5)));
    OSW(f, OPITCH, nrm(sar(add32(w8(B(f, 0x1a1)), L(f, R_PITCH)), 5)));
    OSW(f, OHEAD, nrm(sar(neg32(L(f, R_YAW)), 5)));
}
/* 2cfa: turbulence (random gusts on the vertical speed record's value +0x158) */
static void turbulence(fm_t *f)
{
    int32_t h = add32(gnd(f), L(f, T_TURB));
    if (W(f, O_STATUS) <= 2 && gnd(f) >= OL(f, OY)) return;
    if (L(f, 0x18c) > f->clock) return;
    if (L(f, 0x190) > f->clock) {
        SL(f, 0x158, sub32(L(f, 0x158), l8(sar((int32_t)f->dt * W(f, 0x18a), 8))));
        return;
    }
    SL(f, 0x18c, add32(f->clock, (int16_t)rng_random(0x200)));
    SL(f, 0x190, add32(L(f, 0x18c), (int16_t)rng_random(0x100)));
    int16_t a = abs16(W(f, 0xed)), b = abs16(W(f, 0x10d));
    if (a < b) a = b;
    if (a > 0x96) a = 0x96;
    if (!(OL(f, OY) > h)) {
        a = muldiv(W(f, 0x188), a, 0x96);
        a = muldiv(a, (int16_t)((int16_t)(U32(h) >> 8) - OW(f, OY + 1)), 100);
    } else {
        a = muldiv((int16_t)(W(f, 0x188) >> 2), a, 0x96);
        a = muldiv(a, W(f, 0x185), 100);
    }
    SW(f, 0x18a, a ? (int16_t)(rng_random((uint16_t)a) - (a >> 1)) : 0);
}
/* 2edf: what is under / around the aircraft */
static void surface(fm_t *f)
{
    int32_t pos[3] = {OL(f, OX), OL(f, OY), OL(f, OZ)};
    SW(f, 0x2a0, 0);
    if (OW(f, OY + 2) < 0) return;
    fm_hit h;
    memset(&h, 0, sizeof h);
    int id = hk_collide(f, pos, L(f, O_GEAR), &h);
    int32_t top = 0;
    if (id == 0 || id == -1 || (int16_t)id == -1) {
        SL(f, O_GROUND, 0);
        return;
    }
    top = add32(h.top, h.y);
    if (!(add32(add32(L(f, O_GEAR), L(f, 0x1a2)), top) < OL(f, OY)) && (h.flags & 0x8000)) {
        int32_t x = OL(f, OX), z = OL(f, OZ);
        if (landing_bad(f) || add32(add32(h.x, h.x0), 0xa00) > x || sub32(add32(h.x, h.x1), 0xa00) < x ||
            add32(add32(h.z, h.z0), 0xa00) > z || sub32(add32(h.z, h.z1), 0xa00) < z) {
            /* crash below */
        } else {
            int32_t v = add32(L(f, O_GEAR), top);
            if (v >= OL(f, OY)) OSL(f, OY, v);
            if (W(f, O_STATUS) != 1) set_state(f, OL(f, OY), 1);
            SL(f, O_GROUND, top);
            return;
        }
        top = 0;
        if (L(f, O_GEAR) >= OL(f, OY)) OSL(f, OY, L(f, O_GEAR));
        set_state(f, OL(f, OY), 2);
        SW(f, 0x2a0, id);
        SL(f, O_GROUND, 0);
        return;
    }
    if (!(sub32(top, 0x100) > h.hit[1]) && (h.flags & 0x8000)) {
        SL(f, O_GROUND, top);
        return;
    }
    SW(f, 0x2a0, id);
    SL(f, O_GROUND, 0);
}

/* ------------------------------------------------------------------ 1005 */
static int fm_update_raw(fm_t *f)
{
    f->alt = f->alt_key ? 1 : 0;
    f->sx = f->stick_x;
    f->sy = f->stick_y;
    f->dt = (int16_t)((int16_t)f->clock - W(f, 0x298));
    if (f->dt <= 0) f->dt = 1;
    SL(f, 0x298, f->clock);
    engine(f);
    switch (W(f, O_STATUS)) {
    case 6: step_fly(f); break;
    case 1: step_ground(f); break;
    case 7: step_stall(f); break;
    default: break;
    }
    if (W(f, O_STATUS) != 0) {
        kinematics(f);
        turbulence(f);
        integrate(f);
        move_object(f);
        surface(f);
        ground_contact(f);
        ground_attitude(f);
        ground_contact(f);
    }
    status_edge(f);
    f->brain_speed = L(f, R_SPEED);
    f->climb = neg32(L(f, V_WORLD + 8));
    return W(f, 0x2a0);
}

/* ------------------------------------------------------------------ API */
int fm_init(fm_t *f, const uint8_t *fmd, int fmd_len, const uint8_t *fme, int fme_len, uint16_t gear, int16_t extra_fuel)
{
    fm_hooks hk = f->hooks;
    uint8_t obj[FM_OBJ_SIZE];
    memcpy(obj, f->obj, sizeof obj);
    memset(f, 0, sizeof *f);
    f->hooks = hk;
    memcpy(f->obj, obj, sizeof obj);
    if (!fmd || fmd_len < FM_BLOCK_SIZE) return -1;
    memcpy(f->b, fmd, FM_BLOCK_SIZE);
    if (fme) memcpy(f->fme, fme, (size_t)(fme_len < FM_FME_SIZE ? fme_len : FM_FME_SIZE));
    f->stick_lim[0] = -0x6e;
    f->stick_lim[1] = 0x6e;
    f->stick_lim[2] = -0x6e;
    f->stick_lim[3] = 0x6e;
    f->mission_end = -1;
    f->world_min_x = f->world_min_z = INT32_MIN;
    f->world_max_x = f->world_max_z = INT32_MAX;
    /* fm_create 0042 */
    SL(f, O_GEAR, gear);
    SL(f, F_FUEL, add32(L(f, 0x202), w8(extra_fuel)));
    SL(f, 0x26c, 0);
    SL(f, 0x154, 0);
    SB(f, 0x2b6, B(f, 0x1a1));
    SB(f, 0x2b7, B(f, 0x1a1));
    ground_init(f);
    return 0;
}

void fm_place(fm_t *f, int32_t x, int32_t y, int32_t z, int heading)
{
    OSL(f, OX, x);
    OSL(f, OY, y);
    OSL(f, OZ, z);
    OSW(f, OHEAD, heading);
}

void fm_settle(fm_t *f) { ground_attitude(f); }

void fm_key(fm_t *f, int key)
{
    int fuel = L(f, F_FUEL) != 0;
    if (fuel && key >= 0x31 && key <= 0x35) {
        SL(f, 0x1d2, 0);
        int32_t v = w8(W(f, 0x166 + key * 2)), lim = (f->b[0x2b2] & 1) ? L(f, 0x1c0) : L(f, 0x1b0);
        SL(f, 0x1ac, v > lim ? lim : v);
        return;
    }
    key = (key & 0xff00) | ((key | 0x20) & 0xff);
    if (fuel && key == 0x36) {
        SL(f, 0x1d2, 0);
        AL(f, 0x1ac, 0x500);
        int32_t v = L(f, 0x1ac), lim = (f->b[0x2b2] & 1) ? L(f, 0x1c4) : L(f, 0x1b0);
        SL(f, 0x1ac, v > lim ? lim : v);
    } else if (key == 0x60) {
        SL(f, 0x1d2, 0);
        AL(f, 0x1ac, -0x500);
        int32_t v = L(f, 0x1ac), lim = L(f, 0x1b4);
        SL(f, 0x1ac, v < lim ? lim : v);
    } else if (key == 0x67) {
        if (gnd(f) < OL(f, OY) && !(f->b[0x2b2] & 8)) {
            SB(f, 0x1a6, B(f, 0x1a6) == 0);
            hk_sfx(f, 0x030a);
        }
    }
    if (key == 0x62) {
        f->b[0x2b4] ^= 0x10;
        hk_sfx(f, 0x03b2);
    } else if (key == 0x76 && !(f->b[0x2b2] & 0x10)) {
        SB(f, 0x1a7, B(f, 0x1a7) == 0);
        hk_sfx(f, 0x0341);
    }
}

void fm_set_stick(fm_t *f, int x, int y)
{
    f->stick_x = (int16_t)x;
    f->stick_y = (int16_t)y;
}

int fm_damage(fm_t *f, int what, int pct)
{
    if (pct < 1 || pct > 100) return 0;
    SW(f, 0x2b2, W(f, 0x2b2) | what);
    if (what == 1) {
        int32_t v = sub32(L(f, 0x1c0), w8((int16_t)pct));
        if (v < 0) v = 0;
        SL(f, 0x1c0, v);
        if (L(f, 0x1ac) > v) SL(f, 0x1ac, v);
    } else if (what == 2) {
        AL(f, 0x266, fdiv(fmul(pct, L(f, 0x266)), 100));
    } else if (what == 4) {
        int32_t v = sub32(L(f, 8), fdiv(fmul(pct, L(f, 8)), 100));
        if (v < 0xa00) v = 0xa00;
        SL(f, 8, v);
        SL(f, 0xc, neg32(v));
    } else if (what == 0x20) {
        SL(f, 0x262, sub32(L(f, 0x262), fdiv(fmul(pct, L(f, 0x262)), 100)));
    }
    return 1;
}

int fm_update(fm_t *f)
{
    int16_t sx = f->stick_x, sy = f->stick_y;
    if (f->ejected) f->stick_x = f->stick_y = sx = sy = 0;
    int16_t x = sx, y = sy;
    if (x < f->stick_lim[0]) x = f->stick_lim[0];
    if (x > f->stick_lim[1]) x = f->stick_lim[1];
    if (y < f->stick_lim[2]) y = f->stick_lim[2];
    if (y > f->stick_lim[3]) y = f->stick_lim[3];
    f->stick_x = (int16_t)(x + f->trim_x);
    f->stick_y = (int16_t)(y + f->trim_y);
    int r = fm_update_raw(f);
    f->stick_x = sx;
    f->stick_y = sy;
    return r;
}

int fm_step(fm_t *f, int ticks)
{
    f->clock += ticks;
    f->clock_sec = (int16_t)(f->clock >> 8);
    return fm_update(f);
}

int32_t fm_x(const fm_t *f) { return OL(f, OX); }
int32_t fm_y(const fm_t *f) { return OL(f, OY); }
int32_t fm_z(const fm_t *f) { return OL(f, OZ); }
int fm_heading(const fm_t *f) { return OW(f, OHEAD); }
int fm_pitch(const fm_t *f) { return OW(f, OPITCH); }
int fm_roll(const fm_t *f) { return OW(f, OROLL); }
int fm_status(const fm_t *f) { return W(f, O_STATUS); }
int32_t fm_speed(const fm_t *f) { return L(f, R_SPEED); }
int fm_speed_kts(const fm_t *f) { return (int)((int32_t)W(f, 0xed) * 3281 / 3600); }
int32_t fm_climb(const fm_t *f) { return f->climb; }
int fm_gear_down(const fm_t *f) { return f->b[0x1a6] != 0; }
int fm_airbrake(const fm_t *f) { return f->b[0x1a7] != 0; }
int fm_brakes(const fm_t *f) { return (f->b[0x2b4] & 0x10) != 0; }
int32_t fm_fuel(const fm_t *f) { return L(f, F_FUEL); }
int32_t fm_thrust(const fm_t *f) { return L(f, E_THRUST); }
int32_t fm_throttle(const fm_t *f) { return L(f, 0x1ac); }
int32_t fm_gload(const fm_t *f) { return L(f, R_G); }
int fm_ground_height(const fm_t *f) { return (int)(L(f, O_GROUND) >> 8); }

#ifdef FM_TEST
int32_t fm_test_call(fm_t *f, int off, const int32_t *a)
{
    switch (off) {
    case 0x1005: return fm_update_raw(f);
    case 0x0e54: engine(f); return 0;
    case 0x2331: step_fly(f); return 0;
    case 0x0b4c: step_ground(f); return 0;
    case 0x0b5b: step_stall(f); return 0;
    case 0x350a: kinematics(f); return 0;
    case 0x2cfa: turbulence(f); return 0;
    case 0x35cf: integrate(f); return 0;
    case 0x2b26: move_object(f); return 0;
    case 0x2edf: surface(f); return 0;
    case 0x03b7: ground_contact(f); return 0;
    case 0x0561: ground_attitude(f); return 0;
    case 0x0527: status_edge(f); return 0;
    case 0x2082: forces(f); return 0;
    case 0x1666: turn_rates(f); return 0;
    case 0x1596: return envelope(f);
    case 0x08ec: return set_state(f, a[0], (int)a[1]);
    case 0x078e: return fm_damage(f, (int)a[0], (int)a[1]);
    case 0x00e9: fm_key(f, (int)a[0]); return 0;
    case 0x31ac: rec_approach(f, a[0], (int)a[1]); return 0;
    case 0x2750: rec_limit(f, a[0], a[1], (int)a[2]); return 0;
    case 0x280c: return stick_rate(f, (int)a[0], (int)a[1], -1);
    case 0x28ce: return stick_rate(f, (int)a[0], (int)a[1], 1);
    case 0x2990: tgt_clamp(f, a[0], a[1], (int)a[2], (int)a[3]); return 0;
    case 0x1ff2: rec_integrate(f, a[0], (int)a[1]); return 0;
    case 0x26df: speed_scale(f, (int)a[0]); return 0;
    case 0x3239: return rec_wrap(f, (int)a[0]);
    case 0x3364: body_to_euler(f, (int)a[0], (int)a[1]); return 0;
    case 0x329d: body_to_world(f, (int)a[0], (int)a[1], (int)a[2]); return 0;
    case 0xfd00: return fdiv(a[0], a[1]);
    case 0xfd01: return fmul(a[0], a[1]);
    default: return -0x7777;
    }
}
#endif
