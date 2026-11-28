/* Collision and surface queries: port of seg 32e6 and 1068:78ce/7c52/7cdb/7d7e (collide.h).
 *
 * DGROUP state of the original, by address:
 *   DS:e696 / e698  quadtree segments (0x1000 / 0x100 objects), DS:e69a/e69c build seg/top
 *   DS:e69e         flag mask (build: 0x1000/0x100 "any bit"; query: mask|1 "all bits")
 *   DS:248c / 2498  p0 / p1 (raw), DS:e6a0 radius, DS:e6be out pointer, DS:e6a4 exclude
 *   DS:e6c0..e6d6   p0, p1 >> 8 (s32), DS:e6a6..e6bc hi16(p0 -+ r), hi16(p1 -+ r) per axis
 *   DS:24a6..24b0   object position >> 8, DS:24b2..24bc p0, p1 relative to the object (s16)
 *   DS:24be..24c8   descriptor box -+ radius (s16 units), DS:24ca/24cb outcodes of p0 / p1
 *
 * Quirks reproduced (all verified against the original under emulation, tests/collide):
 *   - bbox_overlap_test 009e rejects "below z" with hi16(p0.x + r) instead of hi16(p0.z + r);
 *   - the clip loop of 0547 only ever clips p0: with p0 inside the box it spins until its
 *     15-pass counter runs out and accepts, so a segment hits when its (clipped) start point is
 *     inside the box; p1 matters only for the trivial reject and the height map;
 *   - only headings 0 / 90 / 180 / 270 deg rotate the box (by swapping axes); others rotate only
 *     targetable objects whose class has +0x16 & 0x20, and 270 deg does both;
 *   - the height map uses its x offset (+8) for z as well;
 *   - un-rotating a 270-degree hit point rotates it by its own swapped x value, not the heading;
 *   - the quadtree compares x / z unsigned (negative positions go to the high children). */
#include "collide.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exe.h"
#include "mission.h"

#ifndef COLLIDE_TEST
typedef struct {
    uint16_t desc, flags, next, child, cls;
    int32_t x, y, z;
    int16_t yaw;
    int16_t group;
} collide_obj;
#endif

#define GDESC_SIZE 0x4a
#define GRID_POOL 0x2710 /* far_alloc(0x2710) in maybe_collision_alloc_grid */
#define RUNWAY_DESC 0x941c

typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
typedef int32_t s32;

static inline s16 w16(s32 v) { return (s16)(u16)(u32)v; }
static inline s16 hi16(s32 v) { return (s16)(u16)((u32)v >> 16); }
static inline s32 add32(s32 a, s32 b) { return (s32)((u32)a + (u32)b); }
static inline s32 sub32(s32 a, s32 b) { return (s32)((u32)a - (u32)b); }
static inline s32 sar8(s32 v) { return v >> 8; } /* DL=DH, DH=AL, AL=AH, CBW */
/* "MOV AL,AH; MOV AH,DL": bits 8..23 of a long */
static inline s16 mid16(s32 v) { return (s16)(u16)((u32)v >> 8); }
/* "DH=DL, DL=AH, AH=AL, AL=0": long << 8 */
static inline s32 shl8(s32 v) { return (s32)((u32)v << 8); }

static u16 ds16(u16 a) { return exe_u16(exe_dsa(a)); }
static u32 ds32(u16 a) { return exe_u32(exe_dsa(a)); }
static uint8_t ds8(u16 a) { return exe_u8(exe_dsa(a)); }

/* ------------------------------------------------------------------ world */

typedef struct {
    uint8_t *b;
    int top; /* DS:e69c */
} qgrid;

static struct {
    bool ok;
    collide_obj *o; /* [handle - 1] */
    int n;
    uint8_t (*gd)[GDESC_SIZE];
    int ngd;
    int gw, gh;       /* world +4 / +6 (DS:00e6 / 00e8) */
    u16 *cell;        /* world +8: first object of each cell */
    u16 global;       /* DS:00ee */
    qgrid grid[2];    /* DS:e696 (0x1000), DS:e698 (0x100) */
    bool fatal;
} W;

static collide_obj *obj(u16 h) { return h && h <= W.n ? &W.o[h - 1] : NULL; }

/* descriptor reads (EXE DGROUP, or the near_alloc'd group descriptor) */
static s32 dl(const collide_obj *o, int off)
{
    if (o->group >= 0) {
        const uint8_t *p = W.gd[o->group] + off;
        return (s32)(p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24);
    }
    return (s32)ds32((u16)(o->desc + off));
}
static u16 dw(const collide_obj *o, int off)
{
    if (o->group >= 0) {
        const uint8_t *p = W.gd[o->group] + off;
        return (u16)(p[0] | p[1] << 8);
    }
    return ds16((u16)(o->desc + off));
}
static int8_t dsb(const collide_obj *o, int off)
{
    if (o->group >= 0) return (int8_t)W.gd[o->group][off];
    return (int8_t)ds8((u16)(o->desc + off));
}

static void put32(uint8_t *p, s32 v)
{
    u32 u = (u32)v;
    p[0] = (uint8_t)u, p[1] = (uint8_t)(u >> 8), p[2] = (uint8_t)(u >> 16), p[3] = (uint8_t)(u >> 24);
}
static void put16(uint8_t *p, u16 v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }

/* signed long compares as the MSC code does them (high signed, low unsigned) = plain s32 */

/* group_end 1ec0:4efa: bounds, radius and flags of a populated group from its children */
static void group_end(collide_obj *g, uint8_t *d)
{
    s32 minx = 0x7f000000, maxx = (s32)0x81000000, miny = 0x7f000000, maxy = (s32)0x81000000;
    s32 minz = 0x7f000000, maxz = (s32)0x81000000;
    int shift = -1000;
    u16 cull = 0, fl = 0;
    for (u16 h = g->child; h; h = obj(h)->next) {
        const collide_obj *c = obj(h);
        int sh = dsb(c, 0xc);
        if (sh > shift) shift = sh;
        if ((s16)dw(c, 0xe) > (s16)cull) cull = dw(c, 0xe);
        s32 r = dl(c, 8);
        s32 v = sub32(c->x, r);
        if (v < minx) minx = v;
        v = add32(c->x, r);
        if (v > maxx) maxx = v;
        v = sub32(c->y, r);
        if (v < miny) miny = v;
        v = add32(c->y, r);
        if (v > maxy) maxy = v;
        v = sub32(c->z, r);
        if (v < minz) minz = v;
        v = add32(c->z, r);
        if (v > maxz) maxz = v;
        fl |= c->flags & (0x100 | 0x800 | 0x2000 | 0x1000);
    }
    if (shift < 0) shift = 0;
    memset(d, 0, GDESC_SIZE);
    d[1] = 1;
    d[0] = 0;
    s32 span = sub32(maxx, minx), t = sub32(maxy, miny);
    if (t > span) span = t;
    t = sub32(maxz, minz);
    if (t > span) span = t;
    /* __aFlshr(span, 8) then (shift); +2 = low word; +0xc is 0 here, so +8 = (s32)(s16)+2 << 8 */
    s32 rr = (span >> 8);
    rr = shift >= 32 ? (rr < 0 ? -1 : 0) : rr >> shift;
    put16(d + 2, (u16)rr);
    put32(d + 8, shl8((s32)(s16)(u16)rr));
    d[0xc] = (uint8_t)shift;
    put16(d + 0xe, cull);
    /* +0x16 = bit_length(cull << 16) and +0x46 = copy of +0xe..+0x11: not used by collisions */
    {
        int n = 0;
        s32 v = 0x100, lim = (s32)((u32)cull << 16);
        while (!(v >= lim) && n < 32) n++, v = (s32)((u32)v << 1);
        put16(d + 0x16, (u16)n);
    }
    memcpy(d + 0x46, d + 0xe, 4);
    g->flags = (u16)(fl | 0x21);
    g->x = (s32)((int64_t)add32(maxx, minx) / 2); /* __aFldiv: truncates toward 0 */
    g->y = (s32)((int64_t)add32(maxy, miny) / 2);
    g->z = (s32)((int64_t)add32(maxz, minz) / 2);
    g->yaw = 0;
    put32(d + 0x2c, sub32(minx, g->x));
    put32(d + 0x30, sub32(maxx, g->x));
    put32(d + 0x34, sub32(miny, g->y));
    put32(d + 0x38, sub32(maxy, g->y));
    put32(d + 0x3c, sub32(minz, g->z));
    put32(d + 0x40, sub32(maxz, g->z));
}

/* ---- quadtree: FUN_32e6_0d11 (build), FUN_32e6_0ceb (lookup). Node: byte 0 = 0, +1 mid x,
 * +3 mid z (hi16 units), +5.. 4 child offsets (x<, z<), (x>=, z<), (x<, z>=), (x>=, z>=);
 * leaf: byte 1, then object pointers up to a 0 word. Pool 0x2710 bytes. */

static void fatal(const char *what)
{
    if (!W.fatal) fprintf(stderr, "collide: %s (the original stops here)\n", what);
    W.fatal = true;
}

static void grid_node(qgrid *g, u16 mask, u16 a_x0, u16 a_z0, u16 a_x1, u16 a_z1)
{
    /* args: [bp+a] x0, [bp+8] z0, [bp+6] x1, [bp+4] z1 (DS:24ee/24f2/24f0/24f4) */
    if (W.fatal) return;
    u16 wdt = (u16)(a_x1 - a_x0 + 1), hgt = (u16)(a_z1 - a_z0 + 1);
    u16 midx = (u16)((wdt >> 1) + a_x0), midz = (u16)((hgt >> 1) + a_z0);
    int cx0 = (int8_t)(a_x0 >> 8) - 1;
    if (cx0 < 0) cx0 = 0;
    int cx1 = (int8_t)(a_x1 >> 8) + 1;
    if (!(cx1 < W.gw)) cx1 = W.gw - 1;
    int cz0 = (int8_t)(a_z0 >> 8) - 1;
    if (cz0 < 0) cz0 = 0;
    int cz1 = (int8_t)(a_z1 >> 8) + 1;
    if (!(cz1 < W.gh)) cz1 = W.gh - 1;
    int node = g->top; /* DS:2508 */
    if (node >= 0x2703) return fatal("collision grid full");
    u16 cap = 10;
    if ((s16)wdt <= 8 || (s16)hgt <= 8) cap = 0xffff;
    int di = node + 1;
    for (int cx = cx0; cx <= cx1; cx++)
        for (int cz = cz0; cz <= cz1; cz++) {
            for (u16 h = W.cell[cz * W.gw + cx]; h; h = obj(h)->next) {
                const collide_obj *o = obj(h);
                if (!(o->flags & mask)) continue;
                if (hi16(add32(add32(o->x, dl(o, 0x30)), 0xc8)) < (s16)a_x0) continue;
                if (hi16(sub32(add32(o->x, dl(o, 0x2c)), 0xc8)) >= (s16)a_x1) continue;
                if (hi16(add32(add32(o->z, dl(o, 0x40)), 0xc8)) < (s16)a_z0) continue;
                if (hi16(sub32(add32(o->z, dl(o, 0x3c)), 0xc8)) >= (s16)a_z1) continue;
                if (di >= 0x2710) return fatal("collision grid full");
                put16(g->b + di, h);
                di += 2;
                if (--cap == 0) goto split;
            }
        }
    /* leaf */
    if (di > 0x270e) return fatal("collision grid full");
    put16(g->b + di, 0);
    di += 2;
    g->top = di;
    g->b[node] = 1;
    return;
split:
    g->top = node + 0xd;
    if (node >= 0x2703) return fatal("collision grid full");
    g->b[node] = 0;
    put16(g->b + node + 1, midx);
    put16(g->b + node + 3, midz);
    put16(g->b + node + 5, (u16)g->top);
    grid_node(g, mask, a_x0, a_z0, midx, midz);
    put16(g->b + node + 7, (u16)g->top);
    grid_node(g, mask, midx, a_z0, a_x1, midz);
    put16(g->b + node + 9, (u16)g->top);
    grid_node(g, mask, a_x0, midz, midx, a_z1);
    put16(g->b + node + 11, (u16)g->top);
    grid_node(g, mask, midx, midz, a_x1, a_z1);
}

/* maybe_collision_alloc_grid 32e6:001d */
static void grid_build(qgrid *g, u16 mask)
{
    g->b = calloc(GRID_POOL, 1);
    g->top = 0;
    grid_node(g, mask, 0, 0, (u16)(W.gw << 8), (u16)(W.gh << 8));
}

static int grid_leaf(const qgrid *g, u16 x, u16 z)
{
    int n = 0;
    while (g->b[n] == 0) {
        u16 mx = (u16)(g->b[n + 1] | g->b[n + 2] << 8), mz = (u16)(g->b[n + 3] | g->b[n + 4] << 8);
        int i = (z >= mz) << 1 | (x >= mx);
        n = g->b[n + 5 + 2 * i] | g->b[n + 6 + 2 * i] << 8;
    }
    return n;
}

/* ---- building from g_mis */

void collide_free(void)
{
    free(W.o);
    free(W.gd);
    free(W.cell);
    for (int i = 0; i < 2; i++) free(W.grid[i].b);
    memset(&W, 0, sizeof W);
}

static u16 class_flags(u16 cls) { return ds16((u16)(cls + 2)); }

bool collide_init(void)
{
    collide_free();
    const mission_state *m = &g_mis;
    int ng = m->ngroups;
    W.n = m->nobj + ng;
    W.o = calloc((size_t)(W.n ? W.n : 1), sizeof *W.o);
    W.gd = calloc((size_t)(ng ? ng : 1), sizeof *W.gd);
    W.ngd = ng;
    W.gw = W.gh = 5; /* world_build_grid(world, list, 0x43080, 0x43080): hi16(0x43080 + 0xffff) */
    W.cell = calloc((size_t)(W.gw * W.gh), sizeof *W.cell);
    for (int i = m->nobj; i < W.n; i++) W.o[i].group = -1; /* not begun yet */
    /* objects with their runtime flags (world_create_object 1068:4234 + world_add_object(_auto)
     * 1ec0:4afe/4c02 / descriptor_add_instance 4c3c: flags |= desc+0x2a) */
    for (int i = 0; i < m->nobj; i++) {
        const mis_obj *s = &m->obj[i];
        collide_obj *o = &W.o[i];
        o->desc = s->desc;
        o->x = s->x, o->y = s->y, o->z = s->z;
        o->yaw = (s16)s->heading;
        o->group = -1;
        o->cls = s->cls;
        u16 f;
        if (s->cls) {
            f = class_flags(s->cls) | 0x801;
            if (ds8((u16)(s->cls + 0x12)) != 5) f &= (u16)~0x10;
            if (!(ds8((u16)(s->cls + 0x16)) & 4) && !s->heading) f |= 2; /* world_add_object_auto */
        } else {
            f = 1;
            if (!s->heading) f |= 2; /* world_add_object_auto keeps the static copy */
        }
        f |= ds16((u16)(s->desc + 0x2a));
        if (s->objective) f |= 0x400;
        o->flags = f;
    }
    /* group objects (handles nobj+1..), top-level chain in creation order (world_add_object
     * appends; group_begin links the group when the first member is created), global list
     * (list_push_front: newest first) */
    u16 head = 0, tail = 0;
    for (int i = 0; i < m->nobj; i++) {
        const mis_obj *s = &m->obj[i];
        u16 h = (u16)(i + 1);
        collide_obj *grp = s->group >= 0 && s->group < ng ? &W.o[m->nobj + s->group] : NULL;
        if (grp && grp->group < 0) { /* first member: group_begin 1ec0:4e6c */
            grp->group = s->group;
            u16 gh = (u16)(m->nobj + s->group + 1);
            if (tail) obj(tail)->next = gh;
            else head = gh;
            tail = gh;
        }
        if (s->global) { /* descriptor_add_instance(world 0xe2): list_push_front */
            W.o[i].next = W.global;
            W.global = h;
        } else if (grp) { /* world_add_object: appended to the open group's children */
            u16 *p = &grp->child;
            while (*p) p = &obj(*p)->next;
            *p = h;
        } else {
            if (tail) obj(tail)->next = h;
            else head = h;
            tail = h;
        }
    }
    for (int g = 0; g < ng; g++) {
        collide_obj *grp = &W.o[m->nobj + g];
        if (grp->group < 0) grp->group = (s16)g; /* unused group index */
        group_end(grp, W.gd[g]);
    }
    /* world_build_grid 1ec0:b80a: cell = (raw >> 8) / 0x10000, clamped; list_push_head */
    for (u16 h = head; h;) {
        collide_obj *o = obj(h);
        u16 nx = o->next;
        int c = (o->x >> 8) / 0x10000, r = (o->z >> 8) / 0x10000;
        if (c < 0) c = 0;
        else if (!(W.gw > c)) c = W.gw - 1;
        if (r < 0) r = 0;
        else if (!(W.gh > r)) r = W.gh - 1;
        o->next = W.cell[r * W.gw + c];
        W.cell[r * W.gw + c] = h;
        h = nx;
    }
    /* maybe_collision_init 32e6:0008 */
    grid_build(&W.grid[0], 0x1000);
    grid_build(&W.grid[1], 0x100);
    W.ok = !W.fatal;
    return W.ok;
}

void collide_set_dead(uint16_t id, bool dead)
{
    collide_obj *o = obj(id);
    if (o) o->flags = dead ? (u16)(o->flags & ~1u) : (u16)(o->flags | 1u);
}
void collide_set_flags(uint16_t id, uint16_t flags)
{
    collide_obj *o = obj(id);
    if (o) o->flags = flags;
}
uint16_t collide_flags(uint16_t id)
{
    collide_obj *o = obj(id);
    return o ? o->flags : 0;
}
void collide_set_desc(uint16_t id, uint16_t desc)
{
    collide_obj *o = obj(id);
    if (o && o->group < 0) o->desc = desc;
}
void collide_set_class(uint16_t id, uint16_t cls)
{
    collide_obj *o = obj(id);
    if (o && o->group < 0) o->cls = cls;
}
void collide_set_pos(uint16_t id, int32_t x, int32_t y, int32_t z, int heading)
{
    collide_obj *o = obj(id);
    if (o) o->x = x, o->y = y, o->z = z, o->yaw = (s16)heading;
}

/* ------------------------------------------------------------------ query */

static struct {
    s32 p0[3], p1[3];   /* DS:248c / 2498 */
    s32 r;              /* DS:e6a0 */
    s32 *out;           /* DS:e6be */
    u16 mask;           /* DS:e69e */
    bool all;           /* DS:e6d8 */
    u16 exclude;        /* DS:e6a4 */
    s32 u0[3], u1[3];   /* DS:e6c0.. / e6cc.. */
    s16 lo0[3], hi0[3]; /* DS:e6a6/a8, e6aa/ac, e6ae/b0 */
    s16 lo1[3], hi1[3]; /* DS:e6b2/b4, e6b6/b8, e6ba/bc */
    s32 op[3];          /* DS:24a6.. */
    s16 a[3], b[3];     /* DS:24b2.. / 24b8.. */
    s16 bx0[3], bx1[3]; /* DS:24be/c0, c2/c4, c6/c8 (x, y, z) */
    uint8_t oc0, oc1;   /* DS:24ca / 24cb */
    s16 ang;            /* DS:24cd */
    uint8_t rot;        /* DS:24d3 */
} Q;

/* maybe_bbox_overlap_test 32e6:009e */
static bool bbox_overlap(const collide_obj *o)
{
    s32 R = dl(o, 8);
    s16 v = hi16(sub32(o->x, R));
    if (Q.hi0[0] < v && Q.hi1[0] < v) return false;
    v = hi16(add32(o->x, R));
    if (Q.lo0[0] > v && Q.lo1[0] > v) return false;
    v = hi16(sub32(o->y, R));
    if (Q.hi0[1] < v && Q.hi1[1] < v) return false;
    v = hi16(add32(o->y, R));
    if (Q.lo0[1] > v && Q.lo1[1] > v) return false;
    v = hi16(sub32(o->z, R));
    if (Q.hi0[0] < v && Q.hi1[2] < v) return false; /* sic: e6a8 (p0.x + r) */
    v = hi16(add32(o->z, R));
    if (Q.lo0[2] > v && Q.lo1[2] > v) return false;
    return true;
}

static uint8_t outcode(const s16 *p)
{
    uint8_t c = 0;
    if (p[0] < Q.bx0[0]) c = 4;
    if (p[0] > Q.bx1[0]) c |= 8;
    if (p[1] < Q.bx0[1]) c |= 2;
    if (p[1] > Q.bx1[1]) c |= 1;
    if (p[2] < Q.bx0[2]) c |= 0x10;
    if (p[2] > Q.bx1[2]) c |= 0x20;
    return c;
}

/* sin_q14 1ec0:788e / cos_q14 78db exactly, including out-of-range arguments (they index the
 * quarter-wave table at 3af9:0005 with 16-bit wrap) */
static s16 qtab(s16 i) { return exe_s16(exe_lin(0x3af9, (u16)((u16)i * 2u + 5u))); }
static s16 sin_q14(s16 a)
{
    if (a < 0x2d0) return qtab(a);
    if (a < 0x5a0) return qtab(w16(0x5a0 - a));
    if (a < 0x870) return w16(-qtab(w16(a - 0x5a0)));
    return w16(-qtab(w16(0xb40 - a)));
}
static s16 cos_q14(s16 a)
{
    a = w16(a + 0x2d0);
    if (a >= 0xb40) a = w16(a - 0xb40);
    return sin_q14(a);
}

/* rotate2d 1ec0:79f5 about DS:0106 (= 0, 0): products rounded (a*b*2 + 0x8000) >> 16 */
static s16 rot_mul(s16 a, s16 b)
{
    s32 p = (s32)((u32)((s32)a * (s32)b) << 1);
    s16 h = hi16(p);
    if ((u16)p & 0x8000) h = w16(h + 1);
    return h;
}
static void rotate2d(int angle, s16 *px, s16 *pz)
{
    s16 a = w16(angle);
    if (a < 0) a = w16(a + 0xb40);
    if (a >= 0xb40) a = w16(a - 0xb40);
    s16 s = w16(sin_q14(a) * 2), c = w16(cos_q14(a) * 2);
    s16 dx = *px, dy = *pz;
    s16 nx = w16(rot_mul(dx, c) - rot_mul(s, dy));
    s16 ny = w16(rot_mul(s, dx) + rot_mul(dy, c));
    *px = nx, *pz = ny;
}

/* maybe_heightmap_sample 32e6:044c */
static bool hm_sample(const collide_obj *o, s16 x, s16 y, s16 z)
{
    u16 hm = dw(o, 0x44);
    int sh = ds8((u16)(hm + 0xc)) & 0x1f, hs = ds8((u16)(hm + 0xe)) & 0x1f;
    s16 off = (s16)ds16((u16)(hm + 8));
    s16 w = (s16)ds16((u16)(hm + 4)), h = (s16)ds16((u16)(hm + 6));
    s16 col = w16((x >> sh) + off), row = w16((z >> sh) + off); /* sic: +8 for both */
    if (col < 0 || col >= w || row < 0 || row >= h) return false;
    u16 idx = (u16)((u16)(row * w) + (u16)col);
    u16 doff = ds16(hm), dseg = ds16((u16)(hm + 2)); /* LES BX,[hm]: far pointer into the image */
    u16 v = (u16)((u16)exe_u8((u32)dseg * 16u + (u16)(doff + idx)) << hs);
    if (y > (s16)v) return false;
    Q.a[1] = (s16)v;
    Q.a[0] = x;
    Q.a[2] = z;
    return true;
}

/* maybe_collide_object 32e6:0547 */
static bool collide_object(const collide_obj *o)
{
    if (!bbox_overlap(o)) return false;
    Q.op[0] = sar8(o->x), Q.op[1] = sar8(o->y), Q.op[2] = sar8(o->z);
    for (int k = 0; k < 3; k++) {
        s32 d = sub32(Q.u0[k], Q.op[k]);
        if (d != (s32)w16(d)) return false;
        Q.a[k] = w16(d);
    }
    for (int k = 0; k < 3; k++) {
        s32 d = sub32(Q.u1[k], Q.op[k]);
        if (d != (s32)w16(d)) return false;
        Q.b[k] = w16(d);
    }
    s16 ang = 0;
    if (!(o->flags & 2) && (ang = o->yaw) != 0) {
        if (ang == 0x2d0) {
            s16 t = Q.a[0];
            Q.a[0] = Q.a[2], Q.a[2] = w16(-t);
            t = Q.b[0];
            Q.b[0] = Q.b[2], Q.b[2] = w16(-t);
        } else if (ang == 0x5a0) {
            Q.a[0] = w16(-Q.a[0]), Q.a[2] = w16(-Q.a[2]);
            Q.b[0] = w16(-Q.b[0]), Q.b[2] = w16(-Q.b[2]);
        } else {
            if (ang == 0x870) {
                s16 t = Q.a[0];
                Q.a[0] = w16(-Q.a[2]), Q.a[2] = t;
                t = Q.b[0];
                Q.b[0] = w16(-Q.b[2]), Q.b[2] = t;
            }
            Q.rot = 0;
            if ((o->flags & 0x800) && (ds8((u16)(o->cls + 0x16)) & 0x20)) { /* [obj+0x18] */
                Q.rot = 1;
                rotate2d(-ang, &Q.a[0], &Q.a[2]); /* FUN_32e6_04f8 */
                rotate2d(-ang, &Q.b[0], &Q.b[2]);
            }
        }
    }
    Q.ang = ang;
    s32 r = Q.r;
    Q.bx0[0] = mid16(sub32(dl(o, 0x2c), r));
    Q.bx1[0] = mid16(add32(dl(o, 0x30), r));
    Q.bx0[1] = mid16(sub32(dl(o, 0x34), r));
    Q.bx1[1] = mid16(add32(dl(o, 0x38), r));
    Q.bx0[2] = mid16(sub32(dl(o, 0x3c), r));
    Q.bx1[2] = mid16(add32(dl(o, 0x40), r));
    Q.oc0 = outcode(Q.a);
    Q.oc1 = outcode(Q.b);
    int cnt = 0xf;
    for (;;) {
        if (!(Q.oc0 | Q.oc1)) break;
        if (--cnt == 0) break;
        if (Q.oc0 & Q.oc1) return false;
        s16 dx = w16(Q.b[0] - Q.a[0]), dy = w16(Q.b[1] - Q.a[1]), dz = w16(Q.b[2] - Q.a[2]);
        uint8_t c = Q.oc0;
        if (!c) { /* the p1 branch tests p0's (zero) outcode: nothing moves */
            Q.oc1 = outcode(Q.b);
            continue;
        }
        /* clip p0 against the first plane: t = plane - p0[k]; p0[j] += t * d[j] / d[k] (IMUL/IDIV) */
        int k;
        s16 plane;
        if (c & 4) k = 0, plane = Q.bx0[0];
        else if (c & 8) k = 0, plane = Q.bx1[0];
        else if (c & 1) k = 1, plane = Q.bx1[1];
        else if (c & 2) k = 1, plane = Q.bx0[1];
        else if (c & 0x10) k = 2, plane = Q.bx0[2];
        else k = 2, plane = Q.bx1[2];
        s16 d[3] = {dx, dy, dz};
        s16 t = w16(plane - Q.a[k]);
        for (int j = 0; j < 3; j++) {
            if (j == k) continue;
            s32 num = (s32)t * d[j];
            s32 q = d[k] ? num / d[k] : 0; /* d[k] = 0 cannot clip (both outcodes would share it) */
            Q.a[j] = w16(Q.a[j] + w16(q));
        }
        Q.a[k] = plane;
        Q.oc0 = outcode(Q.a);
    }
    /* accept */
    if (dw(o, 0x44)) { /* FUN_32e6_04b4: p0, the midpoint, p1 */
        if (!hm_sample(o, Q.a[0], Q.a[1], Q.a[2]) &&
            !hm_sample(o, w16(Q.a[0] + Q.b[0]) >> 1, w16(Q.a[1] + Q.b[1]) >> 1, w16(Q.a[2] + Q.b[2]) >> 1) &&
            !hm_sample(o, Q.b[0], Q.b[1], Q.b[2]))
            return false;
    }
    ang = Q.ang;
    if (ang) {
        if (ang == 0x2d0) {
            s16 x = Q.a[0];
            Q.a[0] = w16(-Q.a[2]), Q.a[2] = x;
        } else if (ang == 0x5a0) {
            Q.a[0] = w16(-Q.a[0]), Q.a[2] = w16(-Q.a[2]);
        } else {
            if (ang == 0x870) {
                s16 x = Q.a[0];
                Q.a[0] = Q.a[2], Q.a[2] = w16(-x);
                ang = Q.a[0]; /* sic: AX now holds the swapped value, not the heading */
            }
            if (Q.rot) rotate2d(ang, &Q.a[0], &Q.a[2]);
        }
    }
    if (Q.out) {
        for (int k = 0; k < 3; k++) Q.out[k] = shl8(add32((s32)Q.a[k], Q.op[k]));
    }
    return true;
}

/* targetable (0x800, not a group) object whose class has a brain (+0x16 & 4) */
static bool brain_object(const collide_obj *o)
{
    return (o->flags & 0x820) == 0x800 && (ds8((u16)(o->cls + 0x16)) & 4);
}

/* FUN_32e6_0c3a: object chain (+4) */
static u16 test_chain(u16 h)
{
    for (; h; h = obj(h)->next) {
        const collide_obj *o = obj(h);
        if ((o->flags & Q.mask) != Q.mask) continue;
        if (h == Q.exclude) continue;
        if (!Q.all && brain_object(o)) continue;
        if (!collide_object(o)) continue;
        if (o->flags & 0x20) {
            u16 r = test_chain(o->child);
            if (r) return r;
            continue;
        }
        if (!Q.all && (o->flags & 0x800) && (ds8((u16)(o->cls + 0x16)) & 4)) continue;
        return h;
    }
    return 0;
}

/* FUN_32e6_0b7d: a quadtree leaf */
static u16 test_leaf(const qgrid *g, int leaf)
{
    for (int p = leaf + 1;; p += 2) {
        u16 h = (u16)(g->b[p] | g->b[p + 1] << 8);
        if (!h) return 0;
        const collide_obj *o = obj(h);
        if ((o->flags & Q.mask) != Q.mask) continue;
        if (h == Q.exclude) continue;
        if (!Q.all && brain_object(o)) continue;
        if (!collide_object(o)) continue;
        if (o->flags & 0x20) {
            u16 r = test_chain(o->child);
            if (r) return r;
            continue;
        }
        if (!Q.all && (o->flags & 0x800) && (ds8((u16)(o->cls + 0x16)) & 4)) continue;
        return h;
    }
}

/* FUN_32e6_0a73: the ground plane */
static bool test_terrain(void)
{
    if (Q.u1[1] >= 0) { /* byte e6d3 >= 0 */
        if (Q.u0[1] >= 0) return false;
        if (Q.out) memcpy(Q.out, Q.p0, sizeof Q.p0);
        return true;
    }
    s32 mx = Q.u0[0] <= Q.u1[0] ? Q.u0[0] : Q.u1[0]; /* signed high, unsigned low = s32 */
    s32 mz = Q.u0[2] <= Q.u1[2] ? Q.u0[2] : Q.u1[2];
    s16 ax = w16(w16(Q.u0[0]) - w16(mx)), bx = w16(w16(Q.u1[0]) - w16(mx));
    s16 az = w16(w16(Q.u0[2]) - w16(mz)), bz = w16(w16(Q.u1[2]) - w16(mz));
    s16 dx = w16(bx - ax), dy = w16(w16(Q.u1[1]) - w16(Q.u0[1])), dz = w16(bz - az);
    s16 y0 = w16(Q.u0[1]);
    /* dy = 0 (both ends at the same negative height) is a divide error in the original */
    if (dy) {
        ax = w16(ax - w16(((s32)dx * y0) / dy));
        az = w16(az - w16(((s32)dz * y0) / dy));
    }
    if (Q.out) {
        Q.out[0] = shl8(add32((s32)ax, mx));
        Q.out[1] = 0;
        Q.out[2] = shl8(add32((s32)az, mz));
    }
    return true;
}

int collide_segment(const int32_t p0[3], const int32_t p1[3], int32_t radius, int32_t hit[3], const collide_opts *op)
{
    if (!W.ok) return 0;
    Q.exclude = op->exclude;
    memcpy(Q.p0, p0, sizeof Q.p0);
    memcpy(Q.p1, p1, sizeof Q.p1);
    Q.r = radius;
    Q.out = hit;
    Q.mask = op->mask | 1;
    Q.all = op->all;
    for (int k = 0; k < 3; k++) {
        Q.u0[k] = sar8(p0[k]);
        Q.u1[k] = sar8(p1[k]);
        Q.lo0[k] = hi16(sub32(p0[k], radius));
        Q.hi0[k] = hi16(add32(p0[k], radius));
        Q.lo1[k] = hi16(sub32(p1[k], radius));
        Q.hi1[k] = hi16(add32(p1[k], radius));
    }
    const qgrid *g;
    if (Q.mask == 0x1001) g = &W.grid[0];
    else if (Q.mask == 0x101) g = &W.grid[1];
    else return 0; /* fatal_error_code(0x31) */
    int l0 = grid_leaf(g, (u16)hi16(p0[0]), (u16)hi16(p0[2]));
    int l1 = grid_leaf(g, (u16)hi16(p1[0]), (u16)hi16(p1[2]));
    u16 r = test_leaf(g, l0);
    if (r) return r;
    if (l0 != l1 && (r = test_leaf(g, l1)) != 0) return r;
    if (op->global && (r = test_chain(W.global)) != 0) return r;
    if (op->friends) {
        int n = g_mis.nfriends < MIS_FRIENDS ? g_mis.nfriends : MIS_FRIENDS;
        for (int i = n - 1; i >= 0; i--) {
            u16 h = g_mis.friends[i]; /* brain +2 -> its object */
            if (!h || !obj(h)) continue;
            if (collide_object(obj(h))) return h;
        }
    }
    if (op->terrain && test_terrain()) return -1;
    return 0;
}

/* ------------------------------------------------------------------ FM hooks */

int collide_fm_point(void *user, const int32_t pos[3], int32_t gear, fm_hit *h)
{
    (void)user;
    collide_opts o = {.exclude = 1, .mask = 0x100, .terrain = true};
    int id = collide_segment(pos, pos, gear, h->hit, &o);
    if (id > 0) {
        const collide_obj *c = obj((u16)id);
        h->id = (int16_t)id;
        h->flags = c->flags;
        h->x = c->x, h->y = c->y, h->z = c->z;
        h->x0 = dl(c, 0x2c), h->x1 = dl(c, 0x30), h->top = dl(c, 0x38);
        h->z0 = dl(c, 0x3c), h->z1 = dl(c, 0x40);
    }
    return id;
}

/* FUN_1068_78ce: XZ distance to RUNWAY's (unrotated) box around (bx, bz), 0 inside */
static s32 box_axis(s32 d, s32 hi, s32 lo)
{
    if (d >= 0) {
        d = sub32(d, hi);
        if (d < 0) d = 0;
    }
    if (d < 0) {
        d = sub32(d, lo);
        d = d > 0 ? 0 : (s32)(0u - (u32)d);
    }
    return d;
}
int32_t collide_runway_box_dist(int32_t bx, int32_t bz, int32_t px, int32_t pz)
{
    s32 dx = box_axis(sub32(px, bx), (s32)ds32(RUNWAY_DESC + 0x30), (s32)ds32(RUNWAY_DESC + 0x2c));
    s32 dz = box_axis(sub32(pz, bz), (s32)ds32(RUNWAY_DESC + 0x40), (s32)ds32(RUNWAY_DESC + 0x3c));
    return add32(dx, dz);
}

int32_t collide_airbase_dist(int32_t px, int32_t pz) /* 1068:7d7e over DS:b4d0[DS:b4ce] */
{
    s32 best = 0x7fffffff;
    for (int i = g_mis.nairbase - 1; i >= 0; i--) {
        s32 d = collide_runway_box_dist(g_mis.airbase[i][0], g_mis.airbase[i][1], px, pz);
        if (d < best) best = d;
    }
    return best;
}

int32_t collide_airfield_dist(int32_t px, int32_t pz) /* 1068:7c52 over DS:e468[DS:b4c8] */
{
    s32 best = 0x7fffffff;
    int n = g_mis.nairfields < MIS_AIRFIELDS ? g_mis.nairfields : MIS_AIRFIELDS;
    for (int i = n - 1; i >= 0; i--) {
        s32 d = collide_runway_box_dist(g_mis.airfield[i].pos[0], g_mis.airfield[i].pos[2], px, pz);
        if (d < best) best = d;
    }
    return best;
}

bool collide_near_landing(int32_t px, int32_t pz) /* 1068:7cdb (dist_xz 97ac) */
{
    s32 dx = sub32(pz, g_mis.landing[2]), dz = sub32(px, g_mis.landing[0]);
    if (dx < 0) dx = (s32)(0u - (u32)dx);
    if (dz < 0) dz = (s32)(0u - (u32)dz);
    u16 d = (u16)hi16(add32(dx, dz));
    u16 r2 = (u16)hi16((s32)(ds32(RUNWAY_DESC + 8) << 1));
    return !(r2 < d);
}

int32_t collide_runway_a(void *user)
{
    const fm_t *f = user;
    return collide_airbase_dist(fm_x(f), fm_z(f));
}
int32_t collide_runway_b(void *user)
{
    const fm_t *f = user;
    return collide_airfield_dist(fm_x(f), fm_z(f));
}
int collide_near_home(void *user)
{
    const fm_t *f = user;
    return collide_near_landing(fm_x(f), fm_z(f));
}

void collide_install_fm_hooks(fm_t *f)
{
    f->hooks.user = f;
    f->hooks.collide = collide_fm_point;
    f->hooks.runway_a = collide_runway_a;
    f->hooks.runway_b = collide_runway_b;
    f->hooks.near_home = collide_near_home;
}

#ifdef COLLIDE_TEST
int collide_test_count(void) { return W.n; }
const collide_obj *collide_test_obj(int h) { return obj((u16)h); }
const uint8_t *collide_test_gdesc(int i) { return i >= 0 && i < W.ngd ? W.gd[i] : NULL; }
uint16_t collide_test_cell(int i) { return i >= 0 && i < W.gw * W.gh ? W.cell[i] : 0; }
uint16_t collide_test_global(void) { return W.global; }
const uint8_t *collide_test_grid(int which, int *len)
{
    *len = W.grid[which & 1].top;
    return W.grid[which & 1].b;
}
#endif
