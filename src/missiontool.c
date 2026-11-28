/* sturmovik --overlay-test / --mission-dump: offline checks of the mission runtime.
 *
 *   --overlay-test [--data DIR] [-v]
 *       runs every overlay entry of every mission over its argument range (briefing for all
 *       variants and years, kill for targets 0..4, events 0..0xff, debrief for every landing
 *       result after each single kill/event), fails on any interpreter error, and prints the
 *       opcode coverage.
 *   --mission-dump FILE.S [--data DIR] [--year N] [--tier N] [--seed N] [--picks ...]
 *       runs the loader and prints the mission state (slots, waypoints, objects, briefing). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "frontend.h"
#include "exe.h"
#include "mission.h"
#include "overlay.h"
#include "rng.h"
#include "world.h"

static void print_text(const char *t)
{
    for (const unsigned char *p = (const unsigned char *)t; *p; p++) {
        if (*p == 1) fputs("\n\n", stdout);
        else if (*p == 5 && p[1]) printf("<PLACE %d>", *++p);
        else if (*p == '\n' || *p >= 0x20) putchar(*p);
        else printf("{%02x}", *p);
    }
    putchar('\n');
}

/* hooks "k<index>" (entry 1), "e<code>" (entry 2), optional "*n" repeat, comma separated */
static bool apply_hooks(overlay *o, const char *hooks)
{
    for (const char *h = hooks; h && *h;) {
        char kind = *h++;
        char *e;
        long v = strtol(h, &e, 0), rep = 1;
        h = e;
        if (*h == '*') rep = strtol(h + 1, &e, 0), h = e;
        for (long i = 0; i < rep; i++) {
            bool ok = kind == 'k' ? overlay_kill(o, (int)v) : kind == 'e' ? overlay_event(o, (int)v) : false;
            if (!ok) return false;
        }
        if (*h == ',') h++;
        else if (*h) {
            fprintf(stderr, "bad hooks near '%s'\n", h);
            return false;
        }
    }
    return true;
}

/* Debrief scores derived by hand from the disassembly of entries 1..3 (docs/formats/missions.md):
 * RECON: success iff >= 8 events 0x45 (camera photos of a locked objective) and target 0 (the building) not destroyed;
 * TANKS: entry 1 counts any slot kill, 4 -> 1000, 1..3 -> 500, 0 -> 0;
 * ESCORT: entry 2 code 0 sets cs:0009 (pickup done), a kill clears cs:0008 (alive). */
static const struct {
    const char *file;
    int variant;
    const char *hooks;
    int score;
} k_expect[] = {
    {"recon.s", 0, "", 0},          {"recon.s", 0, "e69*7", 0},      {"recon.s", 0, "e69*8", 1000},
    {"recon.s", 1, "e69*9", 1000},  {"recon.s", 2, "e69*8,k0", 0},   {"recon.s", 2, "e68*8", 0},
    {"tanks.s", 0, "", 0},          {"tanks.s", 0, "k1", 500},       {"tanks.s", 1, "k0,k1,k2", 500},
    {"tanks.s", 1, "k0*4", 1000},   {"escort.s", 0, "", 0},          {"escort.s", 0, "e0", 1000},
    {"escort.s", 0, "e0,k0", 0},    {"escort.s", 0, "e1", 0},
};

static int expectations(void)
{
    int bad = 0;
    for (size_t i = 0; i < sizeof k_expect / sizeof k_expect[0]; i++) {
        wfile w;
        if (wfile_load(k_expect[i].file, &w) != 0 || !w.blob) return 1;
        overlay *o = overlay_create(w.blob, (size_t)w.blob_len);
        static const uint16_t slots[5] = {0x100, 0, 0, 0, 0};
        static const uint8_t names[5] = {0, 0, 0, 0, 0};
        char buf[OVL_TEXT_SIZE];
        int16_t sc = -1;
        bool ok = o && overlay_briefing(o, buf, slots, names, k_expect[i].variant, 0, 0) &&
                  apply_hooks(o, k_expect[i].hooks) && overlay_debrief(o, buf, 3, 0, &sc);
        bool pass = ok && sc == k_expect[i].score;
        printf("expect %-9s variant %d hooks %-10s -> %5d (want %d) %s\n", k_expect[i].file, k_expect[i].variant,
               k_expect[i].hooks[0] ? k_expect[i].hooks : "-", sc, k_expect[i].score, pass ? "ok" : "FAIL");
        bad += !pass;
        overlay_destroy(o);
        wfile_free(&w);
    }
    return bad;
}

static int overlay_test(const char *data, bool verbose)
{
    size_t n;
    uint8_t *scen = ea_load("scenario.bin", &n);
    if (!scen) return 1;
    int bad = 0, runs = 0;
    for (size_t i = 0; i + 60 <= n; i += 60) {
        char file[16];
        memcpy(file, scen + i + 0x2d, 13);
        file[13] = 0;
        wfile w;
        if (wfile_load(file, &w) != 0 || !w.blob) {
            printf("%-12s no blob\n", file);
            bad++;
            continue;
        }
        static const uint16_t slots[5] = {0x100, 0x200, 0x300, 0x400, 0x500};
        static const uint8_t names[5] = {1, 2, 3, 4, 5};
        char buf[OVL_TEXT_SIZE + 1];
        int nv = w.variant_count ? w.variant_count : 1;
        int scores[8][4];
        memset(scores, 0, sizeof scores);
        bool ok = true;
        /* briefings */
        for (int v = 0; v < nv && ok; v++)
            for (int y = 0; y < 3 && ok; y++) {
                overlay *o = overlay_create(w.blob, (size_t)w.blob_len);
                ok = o && overlay_briefing(o, buf, slots, names, v, 0x1234, y);
                runs++;
                if (ok && y == 0 && getenv("SU_BRIEF_DIR")) {
                    char fn[256];
                    snprintf(fn, sizeof fn, "%s/%s.%d", getenv("SU_BRIEF_DIR"), file, v);
                    FILE *f = fopen(fn, "wb");
                    if (f) {
                        fwrite(buf, 1, strnlen(buf, OVL_TEXT_SIZE), f);
                        fclose(f);
                    }
                }
                if (ok && verbose && y == 0) {
                    buf[OVL_TEXT_SIZE] = 0;
                    printf("== %s briefing variant %d\n", file, v);
                    print_text(buf);
                }
                /* debrief right after the briefing (nothing happened) */
                for (int l = 0; l < 4 && ok; l++) {
                    overlay *o2 = overlay_create(w.blob, (size_t)w.blob_len);
                    int16_t sc = 0;
                    ok = o2 && overlay_briefing(o2, buf, slots, names, v, 0x1234, y) &&
                         overlay_debrief(o2, buf, l, y, &sc);
                    if (y == 0) scores[v][l] = sc;
                    runs++;
                    overlay_destroy(o2);
                }
                overlay_destroy(o);
            }
        /* single kills / events, then the debrief */
        for (int v = 0; v < nv && ok; v++) {
            for (int k = 0; k < 5 && ok; k++) {
                overlay *o = overlay_create(w.blob, (size_t)w.blob_len);
                int16_t sc;
                ok = overlay_briefing(o, buf, slots, names, v, 0, 0) && overlay_kill(o, k) &&
                     overlay_kill(o, k) && overlay_debrief(o, buf, 3, 0, &sc);
                runs += 4;
                overlay_destroy(o);
            }
            for (int e = 0; e < 0x100 && ok; e++) {
                overlay *o = overlay_create(w.blob, (size_t)w.blob_len);
                int16_t sc;
                ok = overlay_briefing(o, buf, slots, names, v, 0, 0) && overlay_event(o, e) && overlay_event(o, e) &&
                     overlay_debrief(o, buf, 3, 0, &sc) && overlay_debrief(o, buf, 0, 2, &sc);
                runs += 5;
                overlay_destroy(o);
            }
        }
        printf("%-12s %s blob %4d bytes, %d variant(s), idle debrief scores", file, ok ? "ok  " : "FAIL", w.blob_len, nv);
        for (int v = 0; v < nv; v++) printf(" [%d %d %d %d]", scores[v][0], scores[v][1], scores[v][2], scores[v][3]);
        printf("\n");
        if (!ok) bad++;
        wfile_free(&w);
    }
    free(scen);
    const unsigned long *cnt = overlay_opcode_counts();
    printf("%d entry runs; opcodes executed:", runs);
    for (int i = 0; i < 256; i++)
        if (cnt[i]) printf(" %02x", i);
    printf("\n");
    (void)data;
    bad += expectations();
    return bad ? 1 : 0;
}

int missiontool_main(int argc, char **argv)
{
    const char *data = "su25", *file = NULL, *picks = NULL;
    bool verbose = false, otest = false;
    int year = 0, tier = 0;
    unsigned seed = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        bool more = i + 1 < argc;
        if (!strcmp(a, "--overlay-test")) otest = true;
        else if (!strcmp(a, "--mission-dump") && more) file = argv[++i];
        else if (!strcmp(a, "--data") && more) data = argv[++i];
        else if (!strcmp(a, "--year") && more) year = atoi(argv[++i]) % 1990 - 1;
        else if (!strcmp(a, "--tier") && more) tier = atoi(argv[++i]);
        else if (!strcmp(a, "--seed") && more) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(a, "--picks") && more) picks = argv[++i];
        else if (!strcmp(a, "-v")) verbose = true;
        else {
            fprintf(stderr, "usage: sturmovik --overlay-test [--data DIR] [-v]\n"
                            "       sturmovik --mission-dump FILE.S [--data DIR] [--year 1991] [--tier N] [--seed N] [--picks ...]\n");
            return 2;
        }
    }
    if (ea_open(data) != 0 || exe_load(data) != 0) {
        fprintf(stderr, "cannot open game data in '%s'\n", data);
        return 1;
    }
    int r = 0;
    if (otest) r = overlay_test(data, verbose);
    if (file) {
        rng_seed((uint16_t)seed);
        rng_script(picks);
        r = mission_dump(file, year < 0 ? 0 : year, tier) ? 0 : 1;
    }
    exe_free();
    ea_close();
    return r;
}

/* --screen debrief: the end of a mission without the flight. The flight's results are scripted:
 * hooks "k<slot>" (entry 1 with that index), "e<code>" (entry 2), optional "*n" repeat; the end
 * preset decides where the player is and how (evaluate_mission_end 2f5e:0b48 then decides the
 * landing result). After the report the game returns to mission select, or to the roster when
 * the pilot died. */
bool missiontool_debrief(const char *end, const char *hooks, int fate, const char *dpicks, int raw)
{
    g_mission_raw_override = raw;
    if (!frontend_load_mission()) return false;
    if (hooks && (!g_mis.code || !apply_hooks(g_mis.code, hooks))) return false;
    career *c = &g_career;
    mission_end_input in = {g_mis.obj[0].x, g_mis.obj[0].z, 1, false, 0x7fff, 0x7fff};
    c->fate = 0;
    c->ditched = 0;
    if (!strcmp(end, "eject")) { /* shift-C on the ground: the aircraft stays where it was */
        c->ditched = 1;
    } else if (!strcmp(end, "chute")) { /* ejected in flight, came down away from any base */
        c->ditched = 1;
        in.fm_status = 0;
        in.x += 0x1000000;
    } else if (!strcmp(end, "home")) {
        in.x = g_mis.landing[0], in.z = g_mis.landing[2];
    } else if (!strcmp(end, "crash")) {
        c->fate = 4;
        in.fm_status = 0;
    } else if (strcmp(end, "ctrlq")) {
        fprintf(stderr, "bad --end %s\n", end);
        return false;
    }
    if (fate >= 0) c->fate = (uint8_t)fate;
    mission_evaluate_end(&in);
    if (dpicks) rng_script(dpicks);
    debrief_screen();
    return g_career.p.active ? mission_select_screen() : roster_screen();
}
