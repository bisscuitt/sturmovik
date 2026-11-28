/* Mission runtime (see mission.h). */
#include "mission.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "exe.h"
#include "rng.h"

mission_state g_mis;
mission_stores g_stores;
int g_mission_force_variant = -1;
int g_mission_raw_override = -1;

/* ---------------- EXE tables ---------------- */

#define TYPE_TABLE_SEG 0x3b78 /* {u8 kind, u16 ptr}[type] at 3b78:0002 */
#define DESC_RUNWAY 0x941c    /* type 0x0f airfield: world_add_object_auto(RUNWAY) */
#define DESC_SU25 0x9ea0
#define DESC_SU25SH 0xa4a2
#define PLAYER_CLASS 0x1d06   /* "SU-25 STORMOVIK" (Ghidra label 1cc6), copied to DS:e44b by mission_load_world */

static uint8_t ds8(uint16_t a) { return exe_u8(exe_dsa(a)); }
static uint16_t ds16(uint16_t a) { return exe_u16(exe_dsa(a)); }
static uint32_t ds32(uint16_t a) { return exe_u32(exe_dsa(a)); }

/* scen_read_object_type 1068:8e67: kind 0 -> class record, kind 1 -> scenery descriptor */
static int object_type(uint8_t type, uint16_t *cls, uint16_t *desc)
{
    uint32_t a = exe_lin(TYPE_TABLE_SEG, 2) + 3u * type;
    int kind = exe_u8(a);
    uint16_t p = exe_u16(a + 1);
    *cls = *desc = 0;
    if (kind == 0) *cls = p;
    else if (kind == 1) *desc = p;
    return kind;
}

/* ---------------- scen_resolve_script 1068:8074 (attr 0x89) ----------------
 * Rewrites the slot references of a per-object AI script in place: 0xf3..0xf7 -> op 0x0b at slot n
 * x/z, 0xf8..0xfc -> op 2 at slot n x/0/z, 0xfd -> op 2 at the previous object, op 0x15 slot n ->
 * the slot's object id (the original stores its brain pointer). */

static void res_put24(uint8_t *p, int32_t v) /* FUN_1068_7ff4: the field (bits 8..31) += v */
{
    int32_t f = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
    f = (int32_t)((uint32_t)f + (uint32_t)v);
    p[0] = (uint8_t)((uint32_t)f >> 8), p[1] = (uint8_t)((uint32_t)f >> 16), p[2] = (uint8_t)((uint32_t)f >> 24);
}

static void scen_resolve_script(uint8_t *s, int len, const int32_t slot_pos[][3], const uint16_t *slot_obj,
                       const int32_t prev[3])
{
    int i = 0;
    while (i < len) {
        i += 2;
        if (i >= len) break;
        unsigned op = s[i];
        if (op == 0 || op == 0x16 || (op >= 9 && op <= 0xb) || op == 0xf1 || op == 0xf2 || op == 0xfe || op == 0xff) {
            i += 1;
        } else if (op == 2) {
            i += 10;
        } else if (op == 0x15) {
            if (i + 3 <= len) {
                unsigned n = (unsigned)(s[i + 1] | s[i + 2] << 8);
                uint16_t o = n < MIS_SLOTS ? slot_obj[n] : 0;
                s[i + 1] = (uint8_t)o, s[i + 2] = (uint8_t)(o >> 8);
            }
            i += 9;
        } else if (op == 0xee || op == 0xf0) {
            i += 3;
        } else if (op == 0xef) {
            i++;
            while (i < len && s[i - 1] != 0) i++;
        } else if (op == 0xfd || (op >= 0xf8 && op <= 0xfc)) {
            int32_t x = op == 0xfd ? prev[0] : slot_pos[op - 0xf8][0];
            int32_t y = op == 0xfd ? prev[1] : 0;
            int32_t z = op == 0xfd ? prev[2] : slot_pos[op - 0xf8][2];
            if (i + 10 <= len) {
                s[i] = 2;
                res_put24(s + i + 1, x);
                res_put24(s + i + 4, y);
                res_put24(s + i + 7, z);
            }
            i += 10;
        } else if (op >= 0xf3 && op <= 0xf7) {
            int n = (int)op - 0xf3;
            if (i + 7 <= len) {
                s[i] = 0xb;
                res_put24(s + i + 1, slot_pos[n][0]);
                res_put24(s + i + 4, slot_pos[n][2]);
            }
            i += 7;
        }
        /* other ops (1, 3..8, 0xc..0x14, 0x17..0xed) are not skipped by the original either */
    }
}

/* ---------------- the scenario stream reader (1068:8d66/8d78/8d89) ---------------- */

typedef struct {
    const uint8_t *d;
    size_t n, p;
    bool bad;
} rd;

static unsigned rd8(rd *r)
{
    if (r->p >= r->n) {
        r->bad = true;
        return 0xff;
    }
    return r->d[r->p++];
}
static unsigned rd16(rd *r)
{
    unsigned a = rd8(r);
    return a | rd8(r) << 8;
}
/* scen_read_dword: the 3 bytes become the top 24 bits of a long (8 fraction bits) */
static int32_t rd24(rd *r)
{
    uint32_t v = rd8(r) << 8;
    v |= rd8(r) << 16;
    v |= (uint32_t)rd8(r) << 24;
    return (int32_t)v;
}

/* ---------------- objects ---------------- */

mis_obj *mission_obj(uint16_t id) { return id && id <= g_mis.nobj ? &g_mis.obj[id - 1] : NULL; }

static uint16_t obj_new(uint8_t type, uint16_t cls, uint16_t desc, const int32_t p[3], uint16_t heading, bool global)
{
    mission_state *m = &g_mis;
    if (m->nobj == m->capobj) {
        m->capobj = m->capobj ? m->capobj * 2 : 512;
        m->obj = realloc(m->obj, (size_t)m->capobj * sizeof *m->obj);
    }
    mis_obj *o = &m->obj[m->nobj++];
    memset(o, 0, sizeof *o);
    o->type = type;
    o->cls = cls;
    o->desc = desc;
    o->x = p[0], o->y = p[1], o->z = p[2];
    o->heading = heading;
    o->global = global;
    o->slot = -1;
    o->group = -1;
    return (uint16_t)m->nobj;
}

/* FUN_1068_6688: register a brain in the friendly list DS:e353[5] */
static void friend_add(uint16_t id)
{
    if (g_mis.nfriends < MIS_FRIENDS) g_mis.friends[g_mis.nfriends] = id;
    g_mis.nfriends++;
}

/* world_create_object 1068:4234 for a class record. sched: schedule the brain (param_3).
 * maybe_ai_init_brain 4336 rolls rand_bits(4) for brain classes (class+0x16 & 4), the scheduler
 * insert rolls the wake time with another rand_bits(4). */
static uint16_t create_class_object(uint8_t type, uint16_t cls, const int32_t p[3], uint16_t heading, bool global,
                                    bool sched)
{
    uint16_t id = obj_new(type, cls, ds16(cls), p, heading, global);
    mis_obj *o = mission_obj(id);
    if (ds8(cls + 0x16) & 4) {
        o->brain = true;
        o->brain_r12 = (uint8_t)rng_bits(4); /* brain +0x12 */
    }
    if (sched) o->wake = (uint8_t)rng_bits(4);
    /* ai_kill_object(0, 0, brain) then runs ai_behaviour 1068:51e0 once for scheduled brains: done
     * by ai_init (src/ai.c); it draws no random numbers (docs/re/ai.md) */
    return id;
}

/* ---------------- populate (0x85): 1068:904b, 8ec1, 8fa5 ---------------- */

static void populate_one(uint16_t cls, int32_t x, int32_t z, int16_t group)
{
    if (!cls || cls >= 0xfff0) return;
    uint16_t desc = ds16(cls);
    int32_t p[3] = {x, (int32_t)ds16((uint16_t)(desc + 0x28)), z};
    uint16_t yaw = ds16((uint16_t)(0x0ea0 + 2 * (g_mis.year & 3)));
    if (!(ds8(cls + 0x16) & 2)) yaw = (uint16_t)((yaw + 0x5a0) % 2880); /* angle_add */
    uint16_t id;
    if (!(ds8(cls + 0x16) & 4)) {
        id = create_class_object(0xff, cls, p, yaw, false, false);
    } else {
        bool far_ = ds8(cls + 0x12) > 3;
        id = create_class_object(0xff, cls, p, yaw, !far_, true);
    }
    mission_obj(id)->group = group;
}

static void populate_group(uint16_t grp, int32_t x, int32_t z)
{
    int16_t g = (int16_t)g_mis.ngroups++;
    for (uint16_t m = grp; ds16(m); m += 6) {
        int32_t dx = (int32_t)rng_random(200) + (int16_t)ds16((uint16_t)(m + 2)) - 100;
        int32_t dz = (int32_t)rng_random(200) + (int16_t)ds16((uint16_t)(m + 4)) - 100;
        populate_one(ds16(m), x + dx * 256, z + dz * 256, g);
    }
}

static void populate(void)
{
    mission_state *m = &g_mis;
    for (int i = 0; i < m->nloc; i++) {
        mis_loc *l = &m->loc[i];
        if (l->used || rng_random(10) == 0) continue;
        l->used = 1;
        uint16_t off = ds16((uint16_t)(0x1024 + 4 * l->type)), seg = ds16((uint16_t)(0x1026 + 4 * l->type));
        if (!off && !seg) continue;
        uint32_t e = (uint32_t)seg * 16u + off; /* far table in the EXE image */
        int r = (int)rng_random(100), acc = 0;
        for (int guard = 0; guard < 64; guard++, e += 4) {
            acc += exe_u8(e + (unsigned)(m->tier >> 1));
            if (acc > r) break;
        }
        unsigned t = exe_u8(e + 3);
        if (t >= 0x44 && t <= 0x49) {
            populate_group(ds16((uint16_t)(0xf86 + 2 * t)), l->x, l->z);
        } else if (t >= 0x52 && t <= 0x56) {
            populate_group(ds16((uint16_t)(0xf6a + 2 * t)), l->x, l->z);
        } else {
            uint16_t cls, desc;
            object_type((uint8_t)t, &cls, &desc);
            populate_one(cls, l->x, l->z, -1);
        }
    }
}

/* ---------------- names ---------------- */

const char *mission_name(int index)
{
    return (index >= 0 && index < g_mis.nnames && g_mis.names[index]) ? g_mis.names[index] : "";
}

const char *mission_slot_place(int slot)
{
    if (slot < 0 || slot >= MIS_SLOTS) return "";
    return mission_name(g_mis.slot_name[slot]);
}

/* ---------------- load_scenario_file 1068:81d2 ---------------- */

typedef enum { K_NONE, K_PLAYER, K_LANDING, K_MARKER, K_WAYPOINT, K_BAD4A } special_kind;

static uint8_t *g_files[2]; /* world and mission data (kept: names and scripts point into them) */

static bool fail(const char *name, const char *msg, size_t at)
{
    fprintf(stderr, "mission: %s: %s at %#zx\n", name, msg, at);
    return false;
}

/* random unused location of type t: random(count) then probe forward (wrapping) */
static int pick_location(unsigned t, const char *name, size_t at)
{
    mission_state *m = &g_mis;
    if (!m->loc) { fail(name, "no location table (internal error 0x2c)", at); return -1; }
    if (t > 8 || !m->type_count[t]) { fail(name, "no locations of that type (internal error 0x2d)", at); return -1; }
    int base = m->type_first[t], cnt = m->type_count[t];
    if (getenv("SU_RNG_TRACE")) fprintf(stderr, "rng: %s location pick type %u after %lu calls\n", name, t, rng_calls());
    int start = base + (int)rng_random((unsigned)cnt), i = start;
    while (m->loc[i].used) {
        if (++i >= base + cnt) i = base;
        if (i == start) { fail(name, "all locations used (internal error 0x2e)", at); return -1; }
    }
    m->loc[i].used = 1;
    return i;
}

static bool load_scenario_file(bool keep_blob, bool keep_tables, const char *name, int which)
{
    mission_state *m = &g_mis;
    size_t n;
    free(g_files[which]);
    uint8_t *d = g_files[which] = ea_load(name, &n);
    if (!d) return fail(name, "cannot load", 0);
    rd r = {d, n, 0, false};
    if (rd16(&r) != 0x6319 || rd16(&r) != 0x0620) return fail(name, "bad header", 0);
    int nloc = (int)rd16(&r);
    if (keep_tables) {
        free(m->loc);
        m->loc = calloc((size_t)nloc + 1, sizeof *m->loc);
        m->nloc = 0;
    }
    /* location table */
    for (;;) {
        unsigned t = rd8(&r);
        if (r.bad) return fail(name, "truncated", r.p);
        if (t == 0xff) break;
        if (t > 8) return fail(name, "bad location type", r.p - 1);
        mis_loc l = {(uint8_t)t, MIS_NO_NAME, 0, 0, 0};
        l.x = rd24(&r);
        l.z = rd24(&r);
        if (t >= 1 && t <= 7) l.name = (uint8_t)rd8(&r);
        if (t == 6 && m->nairbase < 8) { /* FUN_1068_7d41 (also for a scratch table) */
            m->airbase[m->nairbase][0] = l.x;
            m->airbase[m->nairbase][1] = l.z;
            m->nairbase++;
        }
        if (keep_tables && m->nloc < nloc) m->loc[m->nloc++] = l;
    }
    if (keep_tables) {
        /* per-type index DS:b4e8/b4fa: runs of equal type in table order */
        memset(m->type_count, 0, sizeof m->type_count);
        int prev = -1;
        for (int i = 0; i < m->nloc; i++) {
            int t = m->loc[i].type;
            if (t != prev) {
                m->type_first[t] = i;
                m->type_count[t] = 0;
                prev = t;
            }
            m->type_count[t]++;
        }
    }
    /* name table */
    int nn = (int)rd16(&r);
    rd16(&r); /* bytes */
    if (keep_tables) {
        free(m->names);
        m->names = calloc((size_t)nn + 1, sizeof *m->names);
        m->nnames = nn;
    }
    for (int i = 0; i < nn; i++) {
        char *s = (char *)d + r.p;
        while (rd8(&r) && !r.bad) {
        }
        if (keep_tables) m->names[i] = s;
    }
    if (rd8(&r) != 0xff || r.bad) return fail(name, "bad name table", r.p);

    /* command / object stream */
    for (;;) {
        size_t at = r.p;
        unsigned op = rd8(&r);
        if (r.bad) return fail(name, "truncated stream", at);
        special_kind kind = K_NONE;
        uint16_t cls = 0, desc = 0;
        bool label = false;
        int wp_index = 0;
        const char *text = "";
        switch (op) {
        case 0x83: {
            unsigned c = rd8(&r);
            m->variant3_count = (int)c;
            m->variant3 = (int)rng_random(c);
            continue;
        }
        case 0x87: {
            size_t o = 0;
            unsigned c;
            while ((c = rd8(&r)) != 0 && !r.bad)
                if (o + 1 < sizeof m->title) m->title[o++] = (char)c;
            m->title[o] = 0;
            continue;
        }
        case 0x84: {
            unsigned c = rd8(&r);
            m->variants = (int)c;
            if (getenv("SU_RNG_TRACE")) fprintf(stderr, "rng: %s variant pick after %lu calls\n", name, rng_calls());
            m->variant = (int)rng_random(c);
            if (g_mission_force_variant >= 0) m->variant = g_mission_force_variant;
            continue;
        }
        case 0x85: populate(); continue;
        case 0x81: case 0x86: rd8(&r); continue;
        case 0x88:
            for (int i = 0; i < 4; i++) m->bounds[i] = rd24(&r);
            continue;
        case 0x89: m->flag_e35f = false; continue;
        case 0x8a: m->no_score = true; continue;
        case 0x8b: m->debrief_flag = true; continue;
        case 0x82: m->cmd82 = (uint8_t)rd8(&r); continue;
        case 0x80: { /* FUN_1068_8dac: a path, read and dropped */
            rd8(&r), rd8(&r);
            unsigned nseg = rd8(&r), npts = rd8(&r);
            if (npts > 0x14) return fail(name, "path with too many points", at);
            rd16(&r);
            for (unsigned i = 0; i < npts; i++) rd24(&r), rd24(&r);
            for (unsigned i = 0; i < nseg; i++) {
                rd16(&r);
                int k = (int8_t)rd8(&r);
                for (int j = 0; j < (k < 0 ? -k : k); j++) rd8(&r);
            }
            continue;
        }
        case 0xff: goto blobs;
        case 0x43:
            wp_index = (int)rd8(&r);
            text = (const char *)d + r.p;
            while (rd8(&r) && !r.bad) {
            }
            kind = K_WAYPOINT;
            break;
        case 0x0f: desc = DESC_RUNWAY; label = true; break;
        case 0x28:
            text = (const char *)d + r.p;
            while (rd8(&r) && !r.bad) {
            }
            kind = K_MARKER;
            break;
        case 0x02: break;
        case 0x4a: kind = K_BAD4A; break;
        default:
            if (op >= 0x80) return fail(name, "unknown command", at);
            object_type((uint8_t)op, &cls, &desc);
            if (cls == 0xffff) kind = K_PLAYER, cls = 0;
            else if (cls == 0xfffe) kind = K_LANDING, cls = 0;
            break;
        }
        /* attributes (LAB_1068_855f) */
        uint16_t heading = 0, slot = 0xffff, nm = 0xffff, script_len = 0;
        const uint8_t *script = NULL;
        bool keep = true, objective = false, f8a = false, f8b = false, f87 = false;
        int32_t p[3] = {0, 0, 0};
        for (;;) {
            unsigned a = rd8(&r);
            if (r.bad) return fail(name, "truncated object", at);
            if (a == 0x80) { heading = (uint16_t)rd16(&r); continue; }
            if (a == 0x82) { if (m->tier < 1) keep = false; continue; }
            if (a == 0x83) { if (m->tier < 3) keep = false; continue; }
            if (a == 0x84) { if ((int)rd8(&r) != m->variant) keep = false; continue; }
            if (a == 0x87) { f87 = true; continue; }
            if (a == 0x85) { objective = true; continue; }
            if (a == 0x8a) { f8a = true; continue; }
            if (a == 0x8b) { f8b = true; continue; }
            if (a == 0x86) { slot = (uint16_t)rd8(&r); continue; }
            if (a == 0x88) { nm = (uint16_t)rd8(&r); continue; }
            if (a == 0x89) { /* resolved at once by scen_resolve_script 1068:8074 */
                script_len = (uint16_t)rd16(&r);
                if (r.p + script_len > r.n) return fail(name, "truncated script", at);
                if (m->scripts_len + script_len > m->scripts_cap) {
                    m->scripts_cap = (m->scripts_len + script_len) * 2 + 256;
                    ptrdiff_t *at = calloc((size_t)m->nobj + 1, sizeof *at);
                    for (int i = 0; i < m->nobj; i++) /* rebase the earlier objects' pointers */
                        at[i] = m->obj[i].script ? m->obj[i].script - m->scripts : -1;
                    m->scripts = realloc(m->scripts, (size_t)m->scripts_cap);
                    for (int i = 0; i < m->nobj; i++)
                        if (at[i] >= 0) m->obj[i].script = m->scripts + at[i];
                    free(at);
                }
                uint8_t *sc = m->scripts + m->scripts_len;
                memcpy(sc, d + r.p, script_len);
                scen_resolve_script(sc, script_len, (const int32_t(*)[3])m->slot_pos, m->slot_obj, m->prev);
                m->scripts_len += script_len;
                script = sc;
                r.p += script_len;
                continue;
            }
            switch (a) {
            case 0: p[0] = rd24(&r), p[1] = rd24(&r), p[2] = rd24(&r); break;
            case 1: p[0] = rd24(&r), p[2] = rd24(&r); break;
            case 4: for (int i = 0; i < 3; i++) p[i] = rd24(&r) + m->prev[i]; break;
            case 5: for (int i = 0; i < 3; i++) p[i] = rd24(&r) + m->start[i]; break;
            case 6: {
                unsigned s = rd8(&r);
                if (s >= MIS_SLOTS) return fail(name, "bad slot", at);
                for (int i = 0; i < 3; i++) p[i] = rd24(&r) + m->slot_pos[s][i];
                break;
            }
            case 3:
                for (int y = 0; y < 3; y++)
                    for (int v = 0; v < m->variant3_count; v++) {
                        int32_t q[3] = {rd24(&r), rd24(&r), rd24(&r)};
                        if (y == m->year && v == m->variant3) memcpy(p, q, sizeof p);
                    }
                break;
            case 2: {
                unsigned t = rd8(&r);
                if (!keep) break;
                int li = pick_location(t, name, at);
                if (li < 0) return false;
                p[0] = m->loc[li].x, p[1] = 0, p[2] = m->loc[li].z;
                if (slot != 0xffff) nm = m->loc[li].name;
                break;
            }
            default: return fail(name, "bad attribute / position mode", r.p - 1);
            }
            break;
        }
        if (!keep) continue;
        uint16_t id = 0;
        switch (kind) {
        case K_PLAYER:
            memcpy(m->start, p, sizeof p);
            m->start[2] -= 0x5dc00; /* 1500 units back */
            m->start_heading = heading;
            id = 1;
            break;
        case K_LANDING: memcpy(m->landing, p, sizeof p); break;
        case K_MARKER: /* FUN_1068_7e34 */
            if (m->nmarkers < MIS_MARKERS) {
                memcpy(m->marker[m->nmarkers], p, sizeof p);
                snprintf(m->marker_name[m->nmarkers], sizeof m->marker_name[0], "%s", text);
            }
            m->nmarkers++;
            break;
        case K_WAYPOINT: /* FUN_1068_7699 */
            if (wp_index >= MIS_WAYPOINTS) return fail(name, "waypoint index", at);
            if (m->nwaypoints <= wp_index) m->nwaypoints = wp_index + 1;
            memcpy(m->wp[wp_index], p, sizeof p);
            snprintf(m->wp_name[wp_index], sizeof m->wp_name[0], "%s", text);
            break;
        case K_BAD4A: fprintf(stderr, "mission: %s: type 0x4a at %#zx ignored\n", name, at); break;
        case K_NONE:
            if (!cls) {
                if (!desc) break; /* type 2: a position only */
                int32_t q[3] = {p[0], p[1] + (int32_t)ds16((uint16_t)(desc + 0x28)), p[2]};
                id = obj_new((uint8_t)op, 0, desc, q, heading, false); /* world_add_object_auto */
                if (label) { /* FUN_1068_7a54 */
                    if (m->nairfields < MIS_AIRFIELDS) {
                        typeof(m->airfield[0]) *af = &m->airfield[m->nairfields];
                        af->obj = id;
                        memcpy(af->pos, p, sizeof p);
                        snprintf(af->name, sizeof af->name, "%s", nm == 0xffff ? "<no location>" : mission_name(nm));
                    }
                    m->nairfields++;
                }
            } else {
                int32_t q[3] = {p[0], p[1] + (int32_t)ds16((uint16_t)(ds16(cls) + 0x28)), p[2]};
                if (!(ds8(cls + 0x16) & 4)) {
                    id = create_class_object((uint8_t)op, cls, q, heading, false, false);
                } else {
                    id = create_class_object((uint8_t)op, cls, q, heading, ds8(cls + 0x12) < 4, true);
                    mission_obj(id)->script = script;
                    mission_obj(id)->script_len = script_len;
                }
                mis_obj *o = mission_obj(id);
                if (f8a) o->brain_flags |= 1;
                if (f8b) o->brain_flags |= 2;
                if (f87) {
                    o->friend_ = true;
                    friend_add(id);
                }
            }
            break;
        }
        if (slot != 0xffff) { /* FUN_1068_77c9 */
            if (slot >= MIS_SLOTS) return fail(name, "bad slot", at);
            m->slot_obj[slot] = id;
            m->slot_name[slot] = (uint8_t)nm;
            memcpy(m->slot_pos[slot], p, sizeof p);
            if (id && id <= m->nobj) m->obj[id - 1].slot = (int8_t)slot;
        }
        if (objective && mission_obj(id)) mission_obj(id)->objective = true;
        memcpy(m->prev, p, sizeof p);
    }
blobs:
    while (r.p < n) {
        unsigned c = rd8(&r);
        if (c == 0xff) break;
        if (c != 0) continue;
        unsigned len = rd16(&r);
        if (r.p + len > n) return fail(name, "truncated blob", r.p);
        if (keep_blob) {
            free(m->blob);
            m->blob = malloc(len);
            memcpy(m->blob, d + r.p, len);
            m->blob_len = (int)len;
        }
        r.p += len;
    }
    return true;
}

/* ---------------- mission_init / mission_load_world ---------------- */

void mission_free(void)
{
    mission_state *m = &g_mis;
    free(m->loc);
    free(m->names);
    free(m->obj);
    free(m->blob);
    free(m->scripts);
    overlay_destroy(m->code);
    for (int i = 0; i < 2; i++) {
        free(g_files[i]);
        g_files[i] = NULL;
    }
    memset(m, 0, sizeof *m);
}

static bool load_world_and_mission(const char *file, int year, int tier)
{
    mission_state *m = &g_mis;
    snprintf(m->file, sizeof m->file, "%s", file ? file : "");
    m->year = year % 3;
    m->tier = tier;
    m->flag_e35f = true;
    /* mission_load_world 1068:7e8e: the player (class DS:1d06, global list) and its shadow */
    int32_t zero[3] = {0, 0, 0};
    create_class_object(0x3d, PLAYER_CLASS, zero, 0, true, false);
    m->obj[0].desc = DESC_SU25;
    friend_add(1);
    obj_new(0xfe, 0, DESC_SU25SH, zero, 0, true);
    m->cur_waypoint = 1; /* FUN_1068_7685 */
    char wname[24];
    snprintf(wname, sizeof wname, "199%d.w", m->year + 1); /* DS:0e72[year] */
    if (!load_scenario_file(false, true, wname, 0)) return false;
    if (file && !load_scenario_file(true, false, file, 1)) return false;
    /* the player object takes the start position and heading */
    m->obj[0].x = m->start[0], m->obj[0].y = m->start[1], m->obj[0].z = m->start[2];
    m->obj[0].heading = m->start_heading;
    for (int i = 0; i < MIS_SLOTS; i++) m->place[i] = mission_slot_place(i);
    if (m->blob) m->code = overlay_create(m->blob, (size_t)m->blob_len);
    if (file && !m->code) fprintf(stderr, "mission: %s: no mission code\n", file);
    return true;
}

bool mission_load(const char *file, int year, int tier)
{
    mission_free();
    return load_world_and_mission(file, year, tier);
}

bool mission_init(const char *file, int year, int tier, uint16_t ticks)
{
    mission_free();
    /* mission_init 1068:aad5: seed = rand16 ^ BIOS ticks ^ idle counter */
    if (getenv("SU_RNG_TRACE")) fprintf(stderr, "rng: mission_init after %lu calls\n", rng_calls());
    uint16_t seed = (uint16_t)(rng_bits(16) ^ ticks);
    rng_seed(seed);
    career_pick_weather(); /* maybe_init_difficulty_flags 1068:aa92 */
    g_career.weather_pending = 1;
    return load_world_and_mission(file, year, tier);
}

bool mission_make_briefing(void)
{
    mission_state *m = &g_mis;
    memset(m->briefing, 0, sizeof m->briefing);
    int rnd = (int)rng_bits(16); /* rand16 with the year already pushed */
    if (!m->code) return false;
    return overlay_briefing(m->code, m->briefing, m->slot_obj, m->slot_name, m->variant, rnd, m->year);
}

void mission_notify_kill(uint16_t obj_id)
{
    if (!obj_id || !g_mis.code) return;
    for (int i = 0; i < MIS_SLOTS; i++) /* mission_target_index 1068:7826 */
        if (g_mis.slot_obj[i] == obj_id) {
            overlay_kill(g_mis.code, i);
            return;
        }
}

void mission_notify_event(int code)
{
    if (g_mis.code) overlay_event(g_mis.code, code);
}

/* ---------------- end of mission ---------------- */

static uint32_t dist_xz(int32_t ax, int32_t az, int32_t bx, int32_t bz) /* 1068:97ac */
{
    int32_t dx = bx - ax, dz = bz - az;
    return (uint32_t)(dx < 0 ? -dx : dx) + (uint32_t)(dz < 0 ? -dz : dz);
}

bool mission_near_landing(int32_t x, int32_t z) /* 1068:7cdb */
{
    uint32_t d = dist_xz(g_mis.landing[0], g_mis.landing[2], x, z);
    uint32_t r2 = ds32(DESC_RUNWAY + 8) << 1; /* RUNWAY bounding radius x 2 */
    return (d >> 16) <= (r2 >> 16);
}

/* FUN_1068_78ce: XZ distance from (x, z) to the runway box of an airbase at (bx, bz). The box
 * extents are longs in RUNWAY's descriptor area: x max DS:944c / min DS:9448, z max DS:945c /
 * min DS:9458. */
static int32_t box_axis(int32_t d, int32_t hi, int32_t lo)
{
    if (d >= 0) {
        d -= hi;
        if (d < 0) d = 0;
    }
    if (d < 0) {
        int32_t t = d - lo;
        d = t <= 0 ? -t : 0;
    }
    return d;
}

static uint32_t runway_box_dist(int32_t bx, int32_t bz, int32_t x, int32_t z)
{
    int32_t dx = box_axis(x - bx, (int32_t)ds32(0x944c), (int32_t)ds32(0x9448));
    int32_t dz = box_axis(z - bz, (int32_t)ds32(0x945c), (int32_t)ds32(0x9458));
    return (uint32_t)dx + (uint32_t)dz;
}

uint16_t mission_nearest_airbase(int32_t x, int32_t z) /* 1068:7d7e */
{
    uint32_t best = 0x7fffffff;
    for (int i = g_mis.nairbase - 1; i >= 0; i--) {
        uint32_t d = runway_box_dist(g_mis.airbase[i][0], g_mis.airbase[i][1], x, z);
        if (d < best) best = d;
    }
    return (uint16_t)(best >> 16);
}

void mission_evaluate_end(const mission_end_input *in)
{
    career *c = &g_career;
    if (g_mis.no_score) {
        c->landing = 2;
        c->fate = 0;
        c->mission_score = 0;
        return;
    }
    if (c->fate >= 3) {
        pilot_clear_current();
        return;
    }
    if (mission_near_landing(in->x, in->z) && in->fm_status == 1) {
        c->landing = 3;
        return;
    }
    uint16_t near = mission_nearest_airbase(in->x, in->z);
    if (near <= 1 && in->fm_status == 1) {
        c->landing = 2;
        return;
    }
    /* scan_nearest_airfields: nearest friendly (DS:b738) and enemy (DS:b736) brain objects */
    uint16_t enemy = in->near_enemy, fr = in->near_friend;
    if (near < enemy) enemy = near;
    if ((unsigned)fr + 4 < enemy && in->e60a) rng_bits(2); /* the result is overwritten below */
    c->landing = 0;
}

bool mission_run_debrief(char dst[OVL_TEXT_SIZE], int16_t *raw)
{
    memset(dst, 0, OVL_TEXT_SIZE);
    *raw = 0;
    if (!g_mis.code) return false;
    return overlay_debrief(g_mis.code, dst, g_career.landing, g_mis.year, raw);
}

bool mission_score(int32_t raw)
{
    career *c = &g_career;
    pilot *p = &c->p;
    static const int16_t promo[7] = {1000, 2000, 2000, 2000, 2000, 2000, 1}; /* DS:2262 */
    static const uint8_t pct[3] = {80, 100, 130};                          /* DS:2432 */
    bool ok = raw >= 1000;
    if (ok) {
        p->win_streak++;
        p->campaigns_won |= (uint8_t)(1 << (g_mis.year & 7));
    } else {
        p->win_streak = 0;
    }
    int32_t s = c->mission_score + raw;
    if (c->fate == 3) s += 500;
    else if (c->fate == 2) s += 200;
    if (s < 0) s = 0;
    switch (c->landing) {
    case 0: s >>= 2; break;
    case 1: s = (int16_t)(((int32_t)(int16_t)s * 35) / 100); break; /* muldiv: lo * 35 / 100, CWD */
    case 2: s >>= 1; break;
    default: break;
    }
    s = (int32_t)((uint32_t)((int32_t)(c->difficulty + 2) * s) / 5u);
    s = (int32_t)((uint32_t)((int32_t)pct[g_mis.year % 3] * s) / 100u);
    if (c->easy_landings_used) s = (s * 2) / 3;
    if (c->score_disabled) s = 0;
    if (s < 0) s = 0;
    c->mission_score = s;
    p->total_score += s;
    p->promo_points = (uint16_t)(p->promo_points + (uint16_t)s);
    if (p->rank + 1 == 7) p->promo_points = 0;
    c->promotion_offered = promo[p->rank % 7] < (int16_t)p->promo_points;
    c->mission_medals = 0;
    if (c->score_disabled) return ok;
    if (c->superior) c->mission_medals |= 1;
    if (c->difficulty >= 4 && c->superior && s >= 4000 && ok) c->mission_medals |= 0x10;
    else if (c->difficulty >= 3 && s >= 3000 && ok) c->mission_medals |= 2;
    else if (c->difficulty >= 2 && c->kills[0] >= 6 && ok) c->mission_medals |= 8;
    else if (c->difficulty >= 1 && c->kills[0] + c->kills[1] >= 6 && ok) c->mission_medals |= 4;
    p->medals |= c->mission_medals;
    return ok;
}

mission_debrief_plan mission_debrief_begin(char dst[OVL_TEXT_SIZE])
{
    mission_debrief_plan plan = {NULL, true, false, false};
    career *c = &g_career;
    if (c->fate >= 3) {
        plan.dead = true;
        if (!g_mis.debrief_flag) { /* funeral and nothing else */
            plan.pic1 = "funeral";
            plan.report = false;
            return plan;
        }
        mission_notify_event(0x46);
    }
    int16_t raw;
    mission_run_debrief(dst, &raw);
    if (g_mission_raw_override >= 0) raw = (int16_t)g_mission_raw_override;
    plan.success = mission_score(raw);
    if (!g_mis.no_score) {
        if (plan.success) plan.pic1 = g_mis.debrief_flag ? "square" : "brag";
        else plan.pic1 = plan.dead ? "funeral" : "solitud";
    }
    return plan;
}

/* ---------------- loadout: apply_loadout 2f5e:33a2 ---------------- */

void mission_apply_loadout(const uint8_t hardpoints[MIS_STATIONS], bool reset_station)
{
    mission_stores *s = &g_stores;
    s->count = ds8(0x30d3);
    if (s->count > MIS_STATIONS) s->count = MIS_STATIONS;
    for (int i = 0; i < s->count; i++) {
        uint16_t e = (uint16_t)(ds16((uint16_t)(0x3138 + 2 * i)) + 5 * hardpoints[i]); /* 2f5e:3430 */
        s->def[i] = ds16(e);
        s->rounds[i] = ds16((uint16_t)(e + 2));
        s->kind[i] = ds8((uint16_t)(e + 4));
    }
    if (reset_station) {
        s->station = 0;
        s->cur_def = s->def[0];
        s->flares = s->chaff = 0xff;
    }
}

/* ---------------- debug dump ---------------- */

bool mission_dump(const char *file, int year, int tier)
{
    if (!mission_init(file, year, tier, 0)) return false;
    mission_state *m = &g_mis;
    printf("%s: title '%s', year %d, tier %d, variant %d/%d, variant3 %d/%d, flags%s%s%s\n", file, m->title, 1991 + m->year,
           tier, m->variant, m->variants, m->variant3, m->variant3_count, m->no_score ? " no_score(8a)" : "",
           m->debrief_flag ? " debrief(8b)" : "", m->flag_e35f ? "" : " e35f=0(89)");
    printf("start %d,%d,%d heading %d; landing %d,%d,%d\n", m->start[0] >> 8, m->start[1] >> 8, m->start[2] >> 8,
           m->start_heading, m->landing[0] >> 8, m->landing[1] >> 8, m->landing[2] >> 8);
    for (int i = 0; i < MIS_SLOTS; i++)
        if (m->slot_obj[i] || m->slot_name[i] || m->slot_pos[i][0])
            printf("slot %d: obj %d (%s) name %d '%s' at %d,%d,%d\n", i, m->slot_obj[i],
                   mission_obj(m->slot_obj[i]) ? "object" : "-", m->slot_name[i], mission_slot_place(i),
                   m->slot_pos[i][0] >> 8, m->slot_pos[i][1] >> 8, m->slot_pos[i][2] >> 8);
    for (int i = 0; i < m->nwaypoints; i++)
        printf("waypoint %d '%s' at %d,%d\n", i, m->wp_name[i], m->wp[i][0] >> 8, m->wp[i][2] >> 8);
    for (int i = 0; i < m->nmarkers && i < MIS_MARKERS; i++)
        printf("marker %d '%s' at %d,%d\n", i, m->marker_name[i], m->marker[i][0] >> 8, m->marker[i][2] >> 8);
    for (int i = 0; i < m->nairfields && i < MIS_AIRFIELDS; i++)
        printf("airfield %d '%s' obj %d at %d,%d\n", i, m->airfield[i].name, m->airfield[i].obj, m->airfield[i].pos[0] >> 8,
               m->airfield[i].pos[2] >> 8);
    int nbrain = 0, nglobal = 0, nobjective = 0;
    for (int i = 0; i < m->nobj; i++) {
        nbrain += m->obj[i].brain;
        nglobal += m->obj[i].global;
        nobjective += m->obj[i].objective;
    }
    printf("%d objects (%d with brains, %d global, %d objectives), %d groups, %d friends\n", m->nobj, nbrain, nglobal,
           nobjective, m->ngroups, m->nfriends);
    for (int i = 0; i < m->nobj; i++) {
        mis_obj *o = &m->obj[i];
        if (o->type == 0xff || (!o->objective && o->slot < 0 && !o->brain)) continue;
        printf("  obj %d type %02x cls %04x desc %04x at %d,%d,%d h %d%s%s%s slot %d script %d\n", i + 1, o->type, o->cls,
               o->desc, o->x >> 8, o->y >> 8, o->z >> 8, o->heading, o->global ? " global" : "",
               o->objective ? " objective" : "", o->friend_ ? " friend" : "", o->slot, o->script_len);
    }
    if (mission_make_briefing()) {
        printf("briefing:\n");
        for (const unsigned char *p = (const unsigned char *)m->briefing; *p; p++) {
            if (*p == 1) fputs("\n", stdout);
            else if (*p == 5 && p[1]) printf("<%s>", mission_slot_place(*++p));
            else if (*p >= 0x20 || *p == '\n') putchar(*p);
            else printf("{%02x}", *p);
        }
        putchar('\n');
    }
    mission_free();
    return true;
}
