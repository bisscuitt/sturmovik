/* World / mission container: a static parse of the file (for tools), and the renderer's view of
 * the objects placed by the mission loader (mission.c), see docs/formats/world.md. */
#include "world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ealib.h"
#include "exe.h"
#include "mission.h"
#include "rng.h"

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
    snprintf(w->name, sizeof w->name, "%s", name);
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

static void push(wscene *sc, wobj o)
{
    if (sc->n == sc->cap) sc->o = realloc(sc->o, (size_t)(sc->cap = sc->cap ? sc->cap * 2 : 256) * sizeof *sc->o);
    sc->o[sc->n++] = o;
}

/* The placement itself is the mission loader's (load_scenario_file 1068:81d2 in mission.c):
 * this only converts its object list for the renderer. The player and its shadow (objects 1, 2)
 * are left to the caller. */
int wscene_build(wscene *sc, wfile *world, wfile *mission, int variant, int tier, int year, unsigned seed)
{
    memset(sc, 0, sizeof *sc);
    (void)world;
    rng_seed((uint16_t)(seed ? seed : 1));
    g_mission_force_variant = mission ? variant : -1;
    bool ok = mission_load(mission ? mission->name : NULL, year, tier);
    g_mission_force_variant = -1;
    if (!ok) return -1;
    for (int i = 2; i < g_mis.nobj; i++) {
        const mis_obj *o = &g_mis.obj[i];
        if (!o->desc) continue;
        /* the renderer adds the descriptor's ground offset itself */
        int32_t y = o->y - (int32_t)exe_u16(exe_dsa(o->desc) + 0x28);
        push(sc, (wobj){o->type, o->x >> 8, y >> 8, o->z >> 8, o->heading, o->desc, o->objective, o->global});
    }
    if (mission) {
        sc->have_start = true;
        sc->start[0] = g_mis.start[0] >> 8;
        sc->start[1] = g_mis.start[1] >> 8;
        sc->start[2] = (g_mis.start[2] + 0x5dc00) >> 8; /* the file position; the caller moves it back */
        sc->start_heading = g_mis.start_heading;
        for (int k = 0; k < 3; k++) sc->landing[k] = g_mis.landing[k] >> 8;
    }
    return 0;
}

void wscene_free(wscene *sc)
{
    free(sc->o);
    memset(sc, 0, sizeof *sc);
}
