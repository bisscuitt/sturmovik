#include "mission.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ealib.h"
#include "rng.h"

mission_info g_mission;

typedef struct {
    const uint8_t *d;
    size_t n, p;
    bool bad;
} rd;

static unsigned u8(rd *r)
{
    if (r->p >= r->n) { r->bad = true; return 0xff; }
    return r->d[r->p++];
}
static unsigned u16(rd *r) { unsigned a = u8(r); return a | u8(r) << 8; }
static int32_t s24(rd *r)
{
    uint32_t v = u8(r);
    v |= u8(r) << 8;
    v |= (uint32_t)u8(r) << 16;
    return (v & 0x800000) ? (int32_t)v - (1 << 24) : (int32_t)v;
}
static void cstr(rd *r, char *out, size_t cap)
{
    size_t o = 0;
    unsigned c;
    while ((c = u8(r)) != 0 && !r->bad)
        if (o + 1 < cap) out[o++] = (char)c;
    if (cap) out[o] = 0;
}

/* ---- world (.w) locations and names ---- */

typedef struct {
    uint8_t t, name, used;
    int32_t x, z;
} location;

static location g_locs[256];
static int g_nlocs;
static char *g_names[512];
static int g_nnames;
static uint8_t *g_world;

static bool parse_header(rd *r, bool keep)
{
    if (u16(r) != 0x6319 || u16(r) != 0x0620) return false;
    u16(r); /* nloc */
    for (;;) {
        unsigned t = u8(r);
        if (t == 0xff || r->bad) break;
        int32_t x = s24(r), z = s24(r);
        unsigned b = (t >= 1 && t <= 7) ? u8(r) : 0;
        if (keep && g_nlocs < 256) g_locs[g_nlocs++] = (location){(uint8_t)t, (uint8_t)b, 0, x, z};
    }
    unsigned nn = u16(r);
    u16(r);
    for (unsigned i = 0; i < nn && !r->bad; i++) {
        const char *s = (const char *)r->d + r->p;
        while (u8(r) != 0 && !r->bad) {
        }
        if (keep && g_nnames < 512) g_names[g_nnames++] = (char *)s;
    }
    return u8(r) == 0xff && !r->bad;
}

static bool load_world(int year)
{
    char fn[16];
    snprintf(fn, sizeof fn, "199%d.w", (year % 3) + 1);
    free(g_world);
    size_t n;
    g_world = ea_load(fn, &n);
    g_nlocs = g_nnames = 0;
    if (!g_world) return false;
    rd r = {g_world, n, 0, false};
    return parse_header(&r, true);
}

static const char *loc_name(int id) { return (id >= 0 && id < g_nnames) ? g_names[id] : ""; }

/* position mode 2: a random unused location of type t */
static int pick_location(int t)
{
    int cnt = 0;
    for (int i = 0; i < g_nlocs; i++)
        if (g_locs[i].t == t && !g_locs[i].used) cnt++;
    if (!cnt) return -1;
    int k = (int)rng_random((unsigned)cnt);
    for (int i = 0; i < g_nlocs; i++)
        if (g_locs[i].t == t && !g_locs[i].used && k-- == 0) {
            g_locs[i].used = 1;
            return i;
        }
    return -1;
}

/* ---- briefing text from the overlay's entry 0 ---- */

static bool extract_briefing(const uint8_t *blob, size_t n, int variant, char *out, size_t cap, int *count)
{
    if (n < 10) return false;
    unsigned e0 = blob[0] | blob[1] << 8;
    if (e0 + 0x40 > n) return false;
    const uint8_t *c = blob + e0;
    int tbl = -1, len = -1, si = -1, cx = -1;
    for (int i = 0; i + 4 < 0x40; i++) {
        if (c[i] == 0x2e && c[i + 1] == 0x8b && c[i + 2] == 0xb7 && tbl < 0) tbl = c[i + 3] | c[i + 4] << 8;
        if (c[i] == 0x2e && c[i + 1] == 0x8b && c[i + 2] == 0x8f && len < 0) len = c[i + 3] | c[i + 4] << 8;
    }
    unsigned off, l;
    if (tbl >= 0 && len >= 0) {
        *count = (len - tbl) / 2;
        if (variant >= *count) variant = 0;
        off = blob[tbl + 2 * variant] | blob[tbl + 2 * variant + 1] << 8;
        l = blob[len + 2 * variant] | blob[len + 2 * variant + 1] << 8;
    } else {
        for (int i = 0; i + 2 < 0x40; i++) {
            if (c[i] == 0xbe && si < 0) si = c[i + 1] | c[i + 2] << 8;
            if (c[i] == 0xb9 && cx < 0) cx = c[i + 1] | c[i + 2] << 8;
        }
        if (si < 0 || cx < 0) return false;
        *count = 1;
        off = (unsigned)si, l = (unsigned)cx;
    }
    if (off + l > n) return false;
    if (l >= cap) l = (unsigned)cap - 1;
    memcpy(out, blob + off, l);
    out[l] = 0;
    return true;
}

/* ---- the mission placement stream ---- */

bool mission_load(const char *file, int year, int variant, const char *place_override)
{
    mission_info *m = &g_mission;
    memset(m, 0, sizeof *m);
    snprintf(m->file, sizeof m->file, "%s", file);
    m->year = year;
    m->variant = variant < 0 ? 0 : variant;
    load_world(year);
    static char override[64];
    if (place_override) snprintf(override, sizeof override, "%s", place_override);
    for (int i = 0; i < 16; i++) m->place[i] = place_override ? override : "";

    size_t n;
    uint8_t *d = ea_load(file, &n);
    if (!d) {
        fprintf(stderr, "mission: cannot load %s\n", file);
        return false;
    }
    rd r = {d, n, 0, false};
    if (!parse_header(&r, false)) {
        fprintf(stderr, "mission: %s: bad header\n", file);
        free(d);
        return false;
    }
    int32_t prev[3] = {0}, slot_pos[16][3] = {{0}};
    int prev_type = -1;
    for (;;) {
        unsigned op = u8(&r);
        if (op == 0xff || r.bad) break;
        if (op >= 0x80) {
            switch (op) {
            case 0x81: case 0x82: case 0x86: u8(&r); break;
            case 0x83: u8(&r); break;
            case 0x84: {
                unsigned v = u8(&r);
                m->variants = (int)v;
                m->variant = variant >= 0 ? variant : (int)rng_random(v);
                break;
            }
            case 0x87: cstr(&r, m->title, sizeof m->title); break;
            case 0x88: for (int i = 0; i < 4; i++) s24(&r); break;
            case 0x80: {
                u8(&r), u8(&r);
                unsigned nseg = u8(&r), npts = u8(&r);
                u16(&r);
                for (unsigned i = 0; i < npts; i++) s24(&r), s24(&r);
                for (unsigned i = 0; i < nseg; i++) {
                    u16(&r);
                    int k = (int8_t)u8(&r);
                    r.p += (size_t)(k < 0 ? -k : k);
                }
                break;
            }
            case 0x85: case 0x89: case 0x8a: case 0x8b: break;
            default: r.bad = true; break;
            }
            continue;
        }
        /* object record */
        char text[32] = "";
        if (op == 0x43) {
            u8(&r);
            cstr(&r, text, sizeof text);
        } else if (op == 0x28) {
            cstr(&r, text, sizeof text);
        }
        int var = -1, slot = -1, mode = -1, cls = -1, rel_slot = -1;
        int32_t pos[3] = {0}, rel[3] = {0};
        for (;;) {
            unsigned a = u8(&r);
            if (r.bad) break;
            if (a >= 0x80) {
                if (a == 0x80) u16(&r);
                else if (a == 0x84) var = (int)u8(&r);
                else if (a == 0x86) slot = (int)u8(&r);
                else if (a == 0x88) u8(&r);
                else if (a == 0x89) r.p += u16(&r);
                continue;
            }
            mode = (int)a;
            if (a == 0) pos[0] = s24(&r), pos[1] = s24(&r), pos[2] = s24(&r);
            else if (a == 1) pos[0] = s24(&r), pos[2] = s24(&r);
            else if (a == 2) cls = (int)u8(&r);
            else if (a == 3) r.p += (size_t)9 * 3 * (m->variants ? (size_t)m->variants : 1);
            else if (a == 4 || a == 5) rel[0] = s24(&r), rel[1] = s24(&r), rel[2] = s24(&r);
            else if (a == 6) rel_slot = (int)u8(&r), rel[0] = s24(&r), rel[1] = s24(&r), rel[2] = s24(&r);
            else r.bad = true;
            break;
        }
        if (r.bad) break;
        if (var >= 0 && var != m->variant) continue;
        const char *pname = NULL;
        switch (mode) {
        case 2: {
            int li = pick_location(cls);
            if (li >= 0) {
                pos[0] = g_locs[li].x, pos[1] = 0, pos[2] = g_locs[li].z;
                pname = loc_name(g_locs[li].name);
            }
            break;
        }
        case 4: for (int i = 0; i < 3; i++) pos[i] = prev[i] + rel[i]; break;
        case 5: pos[0] = m->start_x + rel[0], pos[1] = rel[1], pos[2] = m->start_z + rel[2]; break;
        case 6:
            if (rel_slot >= 0 && rel_slot < 16) {
                for (int i = 0; i < 3; i++) pos[i] = slot_pos[rel_slot][i] + rel[i];
                if (!place_override) pname = m->place[rel_slot];
            }
            break;
        default: break;
        }
        memcpy(prev, pos, sizeof prev);
        if (op != 0x28 && op != 0x43) prev_type = (int)op;
        if (op == 0x00) m->start_x = pos[0], m->start_z = pos[2];
        if (slot >= 0 && slot < 16) {
            memcpy(slot_pos[slot], pos, sizeof pos);
            if (!place_override && pname) m->place[slot] = pname;
        }
        if (op == 0x28 && m->nwaypoints < MAX_WAYPOINTS) {
            m->wp_landing[m->nwaypoints] = prev_type == 0x01;
            waypoint *w = &m->wp[m->nwaypoints++];
            w->x = pos[0], w->z = pos[2];
            memcpy(w->name, text, sizeof w->name - 1);
            w->name[sizeof w->name - 1] = 0;
        }
    }
    /* the landing waypoint (attached to the type 0x01 landing point) is listed last on the map
     * legend (verified for RECON: TAKEOFF, FACTORY, LANDING) */
    for (int i = 0; i + 1 < m->nwaypoints; i++)
        if (m->wp_landing[i]) {
            waypoint w = m->wp[i];
            memmove(&m->wp[i], &m->wp[i + 1], sizeof(waypoint) * (size_t)(m->nwaypoints - 1 - i));
            memmove(&m->wp_landing[i], &m->wp_landing[i + 1], (size_t)(m->nwaypoints - 1 - i));
            m->wp[m->nwaypoints - 1] = w;
            m->wp_landing[m->nwaypoints - 1] = 1;
            break;
        }
    /* trailer: { u8 0, u16 len, blob } */
    int count = 0;
    while (r.p < n) {
        unsigned c = u8(&r);
        if (c == 0xff || r.bad) break;
        if (c != 0) continue;
        unsigned bl = u16(&r);
        if (r.p + bl > n) break;
        extract_briefing(d + r.p, bl, m->variant, m->briefing, sizeof m->briefing, &count);
        r.p += bl;
        break;
    }
    if (!m->briefing[0]) fprintf(stderr, "mission: %s: no briefing found\n", file);
    free(d);
    return true;
}
