/* World / mission container loader (load_scenario_file 1068:81d2), see docs/formats/world.md
 * and tools/world.py. */
#include "world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ealib.h"
#include "exe.h"

typedef struct {
    const uint8_t *d;
    size_t n, p;
    bool err;
} rd;

static int u8(rd *r)
{
    if (r->p >= r->n) { r->err = true; return 0xff; }
    return r->d[r->p++];
}
static int u16(rd *r) { int a = u8(r); return a | u8(r) << 8; }
static int32_t s24(rd *r)
{
    int32_t v = u8(r);
    v |= u8(r) << 8;
    v |= u8(r) << 16;
    return v & 0x800000 ? v - 0x1000000 : v;
}
static const char *cstr(rd *r)
{
    const char *s = (const char *)r->d + r->p;
    while (r->p < r->n && r->d[r->p]) r->p++;
    if (r->p >= r->n) { r->err = true; return ""; }
    r->p++;
    return s;
}

int wfile_load(const char *name, wfile *w)
{
    memset(w, 0, sizeof *w);
    size_t n;
    w->data = ea_load(name, &n);
    if (!w->data) return -1;
    rd r = {w->data, n, 0, false};
    if (u16(&r) != 0x6319 || u16(&r) != 0x0620) goto bad;
    int nloc = u16(&r);
    w->loc = calloc((size_t)nloc + 1, sizeof *w->loc);
    for (;;) {
        int t = u8(&r);
        if (t == 0xff || r.err) break;
        if (t > 8 || w->nloc >= nloc) goto bad;
        wloc *l = &w->loc[w->nloc++];
        l->type = (uint8_t)t;
        l->x = s24(&r);
        l->z = s24(&r);
        l->name = (t >= 1 && t <= 7) ? (uint8_t)u8(&r) : 0xff;
    }
    w->nnames = u16(&r);
    u16(&r); /* bytes */
    w->names = calloc((size_t)w->nnames + 1, sizeof *w->names);
    for (int i = 0; i < w->nnames; i++) w->names[i] = (char *)cstr(&r);
    if (u8(&r) != 0xff) goto bad;
    int cap = 64;
    w->rec = malloc(cap * sizeof *w->rec);
    for (;;) {
        int op = u8(&r);
        if (r.err) goto bad;
        if (op == 0xff) break;
        if (op >= 0x80) {
            switch (op) {
            case 0x80: { /* path record, skipped by the loader (1068:8dac) */
                u8(&r); u8(&r);
                int nseg = u8(&r), npts = u8(&r);
                u16(&r);
                r.p += (size_t)npts * 6;
                for (int i = 0; i < nseg; i++) {
                    u16(&r);
                    int k = (int8_t)u8(&r);
                    r.p += (size_t)(k < 0 ? -k : k);
                }
                break;
            }
            case 0x81: case 0x82: case 0x83: case 0x86: u8(&r); break;
            case 0x84: w->variant_count = u8(&r); break;
            case 0x85: w->populate = true; break;
            case 0x87: w->title = cstr(&r); break;
            case 0x88: for (int i = 0; i < 4; i++) s24(&r); break;
            case 0x89: case 0x8a: case 0x8b: break;
            default: goto bad;
            }
            continue;
        }
        if (w->nrec == cap) w->rec = realloc(w->rec, (cap *= 2) * sizeof *w->rec);
        wrec *o = &w->rec[w->nrec++];
        memset(o, 0, sizeof *o);
        o->type = (uint8_t)op;
        o->variant = o->slot = o->name = -1;
        if (op == 0x43) { u8(&r); o->text = cstr(&r); }
        else if (op == 0x28) o->text = cstr(&r);
        for (;;) {
            int a = u8(&r);
            if (r.err) goto bad;
            if (a >= 0x80) {
                switch (a) {
                case 0x80: o->heading = (uint16_t)u16(&r); break;
                case 0x82: o->gate |= 1; break;
                case 0x83: o->gate |= 2; break;
                case 0x84: o->variant = (int16_t)u8(&r); break;
                case 0x85: o->target = true; break;
                case 0x86: o->slot = (int16_t)u8(&r); break;
                case 0x88: o->name = (int16_t)u8(&r); break;
                case 0x89: r.p += (size_t)u16(&r); break;
                case 0x87: case 0x8a: case 0x8b: break;
                default: goto bad;
                }
                continue;
            }
            o->mode = (uint8_t)a;
            switch (a) {
            case 0: o->pos[0] = s24(&r); o->pos[1] = s24(&r); o->pos[2] = s24(&r); break;
            case 1: o->pos[0] = s24(&r); o->pos[2] = s24(&r); break;
            case 2: o->loc_type = (uint8_t)u8(&r); break;
            case 3: { /* 3 years x n variants x xyz; unused by the shipped files */
                r.p += (size_t)9 * (size_t)(w->variant_count ? w->variant_count : 1);
                break;
            }
            case 4: case 5: o->pos[0] = s24(&r); o->pos[1] = s24(&r); o->pos[2] = s24(&r); break;
            case 6: o->rel_slot = (uint8_t)u8(&r); o->pos[0] = s24(&r); o->pos[1] = s24(&r); o->pos[2] = s24(&r); break;
            default: goto bad;
            }
            break;
        }
    }
    /* trailer blobs */
    while (r.p < n) {
        int c = u8(&r);
        if (c == 0xff) break;
        if (c == 0) {
            int len = u16(&r);
            if (!w->blob) { w->blob = w->data + r.p; w->blob_len = len; }
            r.p += (size_t)len;
        }
    }
    if (r.err) goto bad;
    return 0;
bad:
    fprintf(stderr, "%s: parse error at %#zx\n", name, r.p);
    wfile_free(w);
    return -1;
}

void wfile_free(wfile *w)
{
    free(w->data);
    free(w->loc);
    free(w->rec);
    free(w->names);
    memset(w, 0, sizeof *w);
}

uint16_t wtype_descriptor(uint8_t type, int *kind)
{
    uint32_t a = exe_lin(0x3b78, 2) + 3u * type;
    int k = exe_u8(a);
    uint16_t p = exe_u16(a + 1);
    if (kind) *kind = k;
    if (k == 0) {
        if (p >= 0xfff0) return 0;
        return exe_u16(exe_dsa(p)); /* class record +0 = descriptor */
    }
    if (k == 1) return p;
    return 0;
}

/* Game RNG (1ec0:8ed8..8f5e): 16-bit Galois LFSR, seed DS:0796, taps 0xb400. */
static uint16_t g_seed;
static unsigned rand_bits(int n) /* rand_bits 1ec0:8f08 */
{
    unsigned v = 0;
    while (n--) {
        unsigned b = g_seed & 1;
        g_seed >>= 1;
        if (b) g_seed ^= 0xb400;
        v = v << 1 | b;
    }
    return v & 0xffff;
}
static int rnd(int n) /* random 1ec0:8f5e: 0..n-1 by rejection */
{
    if (n <= 0) return 0;
    int bits = 1;
    for (unsigned lim = 2; (unsigned)n > lim; lim <<= 1) bits++;
    unsigned v;
    do v = rand_bits(bits); while (v >= (unsigned)n);
    return (int)v;
}

/* class record (DS): +0 descriptor, +0x12 category, +0x16 flags. world_create_object 1068:4234
 * puts class+0x16&4 objects with category < 4 on the world's global list. */
static bool class_global(uint16_t cls)
{
    return (exe_u8(exe_dsa(cls) + 0x16) & 4) && exe_u8(exe_dsa(cls) + 0x12) < 4;
}

static void push(wscene *sc, wobj o)
{
    if (sc->n == sc->cap) sc->o = realloc(sc->o, (size_t)(sc->cap = sc->cap ? sc->cap * 2 : 256) * sizeof *sc->o);
    sc->o[sc->n++] = o;
}

static void add(wscene *sc, uint8_t type, int32_t x, int32_t y, int32_t z, uint16_t h, bool target)
{
    int kind;
    uint16_t d = wtype_descriptor(type, &kind);
    if (!d) return;
    bool g = false;
    if (kind == 0) g = class_global(exe_u16(exe_lin(0x3b78, 2) + 3u * type + 1));
    push(sc, (wobj){type, x, y, z, h, d, target, g});
}

/* 1068:8ec1: one populated object of class `cls` at (x, z) */
static void add_class(wscene *sc, uint16_t cls, int32_t x, int32_t z, int year)
{
    uint16_t d = exe_u16(exe_dsa(cls));
    if (!d) return;
    uint16_t yaw = exe_u16(exe_dsa(0x0ea0) + 2u * (unsigned)(year & 3));
    if (!(exe_u8(exe_dsa(cls) + 0x16) & 2)) yaw = (uint16_t)((yaw + 0x5a0) % 2880);
    push(sc, (wobj){0xff, x, 0, z, yaw, d, false, class_global(cls)});
}

static bool pick_location(wfile *w, int type, int32_t *x, int32_t *z)
{
    int cand[512], n = 0;
    for (int i = 0; i < w->nloc && n < 512; i++)
        if (w->loc[i].type == type && !w->loc[i].used) cand[n++] = i;
    if (!n) return false;
    wloc *l = &w->loc[cand[rnd(n)]];
    l->used = true;
    *x = l->x;
    *z = l->z;
    return true;
}

/* Resolve one file's records. `locs` is the world (locations live there). */
static void place_file(wscene *sc, wfile *f, wfile *locs, int variant, int tier)
{
    int32_t prev[3] = {0, 0, 0}, slot[16][3];
    memset(slot, 0, sizeof slot);
    for (int i = 0; i < f->nrec; i++) {
        wrec *o = &f->rec[i];
        int32_t p[3] = {0, 0, 0};
        switch (o->mode) {
        case 0: case 1: memcpy(p, o->pos, sizeof p); break;
        case 2:
            if (!locs || !pick_location(locs, o->loc_type, &p[0], &p[2])) continue;
            break;
        case 4: for (int k = 0; k < 3; k++) p[k] = prev[k] + o->pos[k]; break;
        case 5: for (int k = 0; k < 3; k++) p[k] = sc->start[k] + o->pos[k]; break;
        case 6: for (int k = 0; k < 3; k++) p[k] = slot[o->rel_slot & 15][k] + o->pos[k]; break;
        default: continue;
        }
        /* variant / difficulty gates */
        if (o->variant >= 0 && o->variant != variant) continue;
        if ((o->gate & 1) && tier != 0) continue;
        if ((o->gate & 2) && tier >= 3) continue;
        memcpy(prev, p, sizeof p);
        if (o->slot >= 0) memcpy(slot[o->slot & 15], p, sizeof p);
        if (o->type == 0x00) {
            memcpy(sc->start, p, sizeof p);
            sc->start_heading = o->heading;
            sc->have_start = true;
            continue;
        }
        if (o->type == 0x01) { memcpy(sc->landing, p, sizeof p); continue; }
        add(sc, o->type, p[0], p[1], p[2], o->heading, o->target);
    }
}

/* 0x85 populate_locations 1068:904b: random objects at every location the mission did not use */
static void populate(wscene *sc, wfile *w, int tier, int year)
{
    for (int i = 0; i < w->nloc; i++) {
        wloc *l = &w->loc[i];
        if (l->used || rnd(10) < 1) continue;
        l->used = true;
        uint32_t tp = exe_dsa((uint16_t)(0x1024 + 4 * l->type));
        uint16_t off = exe_u16(tp), seg = exe_u16(tp + 2);
        if (!off && !seg) continue;
        uint32_t e = (uint32_t)seg * 16u + off;
        int r = rnd(100), acc = 0;
        for (;; e += 4) {
            acc += exe_u8(e + (unsigned)(tier >> 1));
            if (acc > r) break;
            if (acc >= 100 && !exe_u8(e + 3)) break;
        }
        int type = exe_u8(e + 3);
        uint16_t grp = 0;
        if (type >= 0x44 && type <= 0x49) grp = exe_u16(exe_dsa((uint16_t)(0xf86 + 2 * type)));
        else if (type >= 0x52 && type <= 0x56) grp = exe_u16(exe_dsa((uint16_t)(0xf6a + 2 * type)));
        if (grp) { /* 8fa5: group members spread by random(200) - 100 */
            for (uint32_t m = exe_dsa(grp); exe_u16(m); m += 6) {
                int32_t dx = rnd(200) + exe_s16(m + 2) - 100;
                int32_t dz = rnd(200) + exe_s16(m + 4) - 100;
                add_class(sc, exe_u16(m), l->x + dx, l->z + dz, year);
            }
            continue;
        }
        uint32_t a = exe_lin(0x3b78, 2) + 3u * (unsigned)type;
        if (exe_u8(a) == 0 && exe_u16(a + 1) < 0xfff0) add_class(sc, exe_u16(a + 1), l->x, l->z, year);
        else add(sc, (uint8_t)type, l->x, 0, l->z, 0, false);
    }
}

int wscene_build(wscene *sc, wfile *world, wfile *mission, int variant, int tier, int year, unsigned seed)
{
    memset(sc, 0, sizeof *sc);
    g_seed = (uint16_t)(seed ? seed : 1);
    if (world) {
        for (int i = 0; i < world->nloc; i++) world->loc[i].used = false;
        place_file(sc, world, world, variant, tier);
    }
    if (mission) place_file(sc, mission, world, variant, tier);
    if (world && ((mission && mission->populate) || world->populate)) populate(sc, world, tier, year);
    return 0;
}

void wscene_free(wscene *sc)
{
    free(sc->o);
    memset(sc, 0, sizeof *sc);
}
