#include "career.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "rng.h"

career g_career;
void (*g_career_saved)(const uint8_t *bin, const char *path);
const uint8_t g_rank_tier[7] = {0, 0, 1, 1, 2, 3, 4};

/* DS:3302[rank] -> 11 hardpoint weapon indices (DS:32ae..) */
static const uint8_t default_loadouts[7][NUM_HARDPOINTS] = {
    {0, 6, 8, 4, 4, 3, 3, 3, 3, 0, 1},  {0, 6, 9, 4, 4, 4, 3, 3, 3, 0, 1},
    {0, 7, 10, 4, 4, 4, 4, 3, 3, 0, 1}, {0, 7, 10, 5, 5, 4, 4, 4, 4, 0, 1},
    {0, 7, 10, 5, 5, 5, 5, 4, 4, 0, 2}, {0, 7, 10, 5, 5, 5, 5, 5, 5, 0, 2},
    {0, 7, 10, 4, 4, 3, 3, 3, 3, 0, 2},
};

static char g_cfg_path[1024];
static char g_cfg_fallback[1024];

static void mkdirs(const char *path)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
}

void career_set_paths(const char *cfg_path, const char *datadir)
{
    if (cfg_path) {
        snprintf(g_cfg_path, sizeof g_cfg_path, "%s", cfg_path);
    } else {
        const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
        if (x && *x) snprintf(g_cfg_path, sizeof g_cfg_path, "%s/sturmovik/su25.cfg", x);
        else snprintf(g_cfg_path, sizeof g_cfg_path, "%s/.config/sturmovik/su25.cfg", h ? h : ".");
    }
    g_cfg_fallback[0] = 0;
    if (datadir) snprintf(g_cfg_fallback, sizeof g_cfg_fallback, "%s/su25.cfg", datadir);
}

const char *career_cfg_path(void) { return g_cfg_path; }

void init_default_loadout(void)
{
    if (!g_career.p.loadout_custom) {
        memcpy(g_career.p.hardpoints, default_loadouts[g_career.p.rank % 7], NUM_HARDPOINTS);
        g_career.p.loadout_custom = 0;
    }
}

void career_pick_weather(void)
{
    static const uint8_t tbl[5] = {3, 4, 5, 6, 7};
    if (!g_career.weather_pending) return;
    unsigned r = rng_bits(3);
    g_career.weather = 0;
    while (g_career.weather < 5 && tbl[g_career.weather] < r) g_career.weather++;
    g_career.weather_pending = 0;
}

void pilot_clear_current(void)
{
    pilot *p = &g_career.p;
    p->active = 0;
    p->name[0] = 0;
    p->pravda_ok = 0;
    p->total_score = 0;
    p->medals = p->win_streak = p->campaigns_won = 0;
    p->year = 0;
    p->rank = 0;
    p->promo_points = 0;
    g_career.difficulty = 0;
    p->loadout_custom = 0;
    init_default_loadout();
}

static void rd_pilot(const uint8_t *r, pilot *p)
{
    p->active = r[0];
    memcpy(p->name, r + 1, 31);
    p->name[30] = 0;
    p->pravda_ok = r[0x20];
    p->total_score = (int32_t)(r[0x21] | r[0x22] << 8 | r[0x23] << 16 | (uint32_t)r[0x24] << 24);
    p->medals = r[0x25];
    p->win_streak = r[0x26];
    p->campaigns_won = r[0x27];
    p->year = r[0x28] > 2 ? 0 : r[0x28];
    p->rank = r[0x29] > 6 ? 0 : r[0x29];
    p->promo_points = (uint16_t)(r[0x2a] | r[0x2b] << 8);
    p->loadout_custom = r[0x2c];
    memcpy(p->hardpoints, r + 0x2d, NUM_HARDPOINTS);
}

void pilot_store_current(void)
{
    uint8_t *r = g_career.slots[g_career.slot];
    const pilot *p = &g_career.p;
    r[0] = p->active;
    /* the original copies the name string (strcpy): bytes after the NUL are left as they were */
    const char *name = p->active ? p->name : "";
    size_t n = strnlen(name, 30);
    memcpy(r + 1, name, n);
    r[1 + n] = 0;
    r[0x20] = p->pravda_ok;
    uint32_t s = (uint32_t)p->total_score;
    r[0x21] = (uint8_t)s, r[0x22] = (uint8_t)(s >> 8), r[0x23] = (uint8_t)(s >> 16), r[0x24] = (uint8_t)(s >> 24);
    r[0x25] = p->medals;
    r[0x26] = p->win_streak;
    r[0x27] = p->campaigns_won;
    r[0x28] = p->year;
    r[0x29] = p->rank;
    r[0x2a] = (uint8_t)p->promo_points, r[0x2b] = (uint8_t)(p->promo_points >> 8);
    r[0x2c] = p->loadout_custom;
    memcpy(r + 0x2d, p->hardpoints, NUM_HARDPOINTS);
}

void pilot_load_slot(int slot)
{
    g_career.slot = slot;
    const uint8_t *r = g_career.slots[slot];
    g_career.p.active = r[0];
    if (!r[0]) {
        pilot_clear_current();
        return;
    }
    rd_pilot(r, &g_career.p);
    g_career.difficulty = g_rank_tier[g_career.p.rank];
}

void pilot_switch_slot(int slot)
{
    pilot_store_current();
    if (slot != g_career.slot) pilot_load_slot(slot);
}

void career_defaults(void)
{
    /* config_init 3857:0302 without a cfg: autodetect (we pick MCGA, keyboard, AdLib) */
    g_career.video = 4;
    g_career.control = 2;
    g_career.sound_flags = 0xff;
    g_career.sound_device = 2; /* AdLib (DS:d972: pc 1, adlib 2) */
    g_career.detail = 2;
    g_career.cockpit_speed = 1;
    g_career.b7 = 1;
    g_career.b9 = 1; /* DS:010f: the HUD also in the outside views */
    g_career.flicker = 1;
    g_career.weather_pending = 1;
    pilot_clear_current();
}

static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = malloc(CFG_SIZE + 1);
    *n = fread(b, 1, CFG_SIZE + 1, f);
    fclose(f);
    return b;
}

bool config_load(bool apply_options)
{
    size_t n = 0;
    uint8_t *b = read_file(g_cfg_path, &n);
    if (!b && g_cfg_fallback[0]) b = read_file(g_cfg_fallback, &n);
    if (!b || n < CFG_SIZE || b[0] != 0xbb) {
        free(b);
        return false;
    }
    if (apply_options) {
        g_career.video = b[1], g_career.control = b[2], g_career.sound_flags = b[3];
        g_career.sound_device = b[4], g_career.detail = b[5], g_career.cockpit_speed = b[6];
        g_career.b7 = b[7], g_career.easy_landings = b[8], g_career.b9 = b[9], g_career.flicker = b[10];
        /* config_init 3857:053d: sound device 0xff = autodetect (PC speaker, Tandy, AdLib if one
         * answers); we always have the AdLib */
        if (g_career.sound_device == 0xff) g_career.sound_device = 2;
    }
    memcpy(g_career.slots, b + 11, sizeof g_career.slots);
    free(b);
    int s = 0;
    while (s < NUM_SLOTS && !g_career.slots[s][0]) s++;
    pilot_load_slot(s < NUM_SLOTS ? s : 0); /* first active slot, else slot 0 */
    return true;
}

bool config_save(void)
{
    uint8_t b[CFG_SIZE];
    b[0] = 0xbb;
    b[1] = g_career.video, b[2] = g_career.control, b[3] = g_career.sound_flags;
    b[4] = g_career.sound_device, b[5] = g_career.detail, b[6] = g_career.cockpit_speed;
    b[7] = g_career.b7, b[8] = g_career.easy_landings, b[9] = g_career.b9, b[10] = g_career.flicker;
    pilot_store_current();
    memcpy(b + 11, g_career.slots, sizeof g_career.slots);
    mkdirs(g_cfg_path);
    FILE *f = fopen(g_cfg_path, "wb");
    if (!f) {
        fprintf(stderr, "cannot write %s: %s\n", g_cfg_path, strerror(errno));
        return false;
    }
    bool ok = fwrite(b, 1, CFG_SIZE, f) == CFG_SIZE;
    ok = fclose(f) == 0 && ok;
    if (ok && g_career_saved) g_career_saved(b, g_cfg_path);
    return ok;
}
