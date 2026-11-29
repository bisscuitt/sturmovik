#include "savetext.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "settings.h"

/* option bytes 1..10 (docs/formats/cfg.md) */
static const char *const k_opts[10] = {"video", "control", "sound_flags", "sound_device", "detail",
                                       "cockpit_speed", "opt7", "easy_landings", "hud_outside_views", "flicker"};
static const char *const k_opt_notes[10] = {
    "0 CGA, 1 EGA, 4 MCGA/VGA, 5 Tandy", "1 joystick, 2 keyboard, 3 mouse, 4 hi-res mouse",
    "bits: sound on/off switches of the SOUND menu (0xff = all on)", "1 PC speaker, 2 AdLib, 3 Tandy, 4 CMS",
    "0 low, 1 medium, 2 high", "cockpit update speed (DS:e609)", "DS:010e (1 in a fresh file)",
    "1 = easy landings (score x 2/3)", "DS:010f: HUD also in the outside views", "1 = flicker"};

/* one pilot record field: offset, size in bytes (4 = s32, 2 = u16, 1 = u8), name, hex? */
static const struct {
    int off, size;
    const char *name;
    bool hex;
    const char *note;
} k_fields[] = {
    {0x00, 1, "active", false, "1 = slot in use"},
    {0x20, 1, "pravda_ok", false, NULL},
    {0x21, 4, "total_score", false, NULL},
    {0x25, 1, "medals", true, "bits: 0x01 superior performance, 0x02 Soviet Hero, 0x04 Aviation, 0x08 VVS Special Air Combat, 0x10 Supreme Soviet Medal of Honor"},
    {0x26, 1, "win_streak", false, NULL},
    {0x27, 1, "campaigns_won", true, "bits, one per campaign year"},
    {0x28, 1, "year", false, "campaign 0..2 = 1991..1993"},
    {0x29, 1, "rank", false, "0 Jr. Lieutenant .. 6 Colonel"},
    {0x2a, 2, "promo_points", false, NULL},
    {0x2c, 1, "loadout_custom", false, "1 = the hardpoints below were chosen on the loadout screen"},
};

static void write_name(FILE *o, const uint8_t *r)
{
    int len = 0;
    while (len < 31 && r[1 + len]) len++;
    fputs("name           = \"", o);
    for (int i = 0; i < len; i++) {
        uint8_t c = r[1 + i];
        if (c == '"' || c == '\\') fprintf(o, "\\%c", c);
        else if (c >= 0x20 && c < 0x7f) fputc(c, o);
        else fprintf(o, "\\x%02x", c);
    }
    fputs("\"\n", o);
    /* the bytes after the terminating NUL: the original strcpy()s names, so a shorter name
     * leaves the end of an older one behind */
    bool tail = false;
    for (int i = len + 1; i < 31; i++) tail |= r[1 + i] != 0;
    if (tail) {
        fputs("name_tail      =", o);
        for (int i = len + 1; i < 31; i++) fprintf(o, " %02x", r[1 + i]);
        fputc('\n', o);
    }
}

void save_text_write(const uint8_t b[CFG_SIZE], FILE *o)
{
    fprintf(o, "; Su-25 Stormovik pilot roster: su25.cfg as text (sturmovik --export-save).\n"
               "; sturmovik --import-save FILE turns it back into the binary file, byte for byte.\n"
               "; Layout: docs/formats/cfg.md. Numbers are decimal unless written 0x...\n\n");
    fprintf(o, "[file]\nmagic = 0x%02x\n\n[options]\n", b[0]);
    for (int i = 0; i < 10; i++) {
        bool hex = i == 2;
        char v[8];
        snprintf(v, sizeof v, hex ? "0x%02x" : "%d", b[1 + i]);
        fprintf(o, "%-18s = %-5s ; %s\n", k_opts[i], v, k_opt_notes[i]);
    }
    for (int s = 0; s < NUM_SLOTS; s++) {
        const uint8_t *r = b + 11 + s * PILOT_REC;
        fprintf(o, "\n[pilot%d]\n", s + 1);
        for (size_t f = 0; f < sizeof k_fields / sizeof k_fields[0]; f++) {
            const uint8_t *p = r + k_fields[f].off;
            char v[16];
            if (k_fields[f].size == 4) snprintf(v, sizeof v, "%d", (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24));
            else if (k_fields[f].size == 2) snprintf(v, sizeof v, "%u", (unsigned)(p[0] | p[1] << 8));
            else snprintf(v, sizeof v, k_fields[f].hex ? "0x%02x" : "%u", p[0]);
            if (k_fields[f].note) fprintf(o, "%-14s = %-5s ; %s\n", k_fields[f].name, v, k_fields[f].note);
            else fprintf(o, "%-14s = %s\n", k_fields[f].name, v);
            if (f == 0) write_name(o, r);
        }
        fputs("hardpoints     =", o);
        for (int i = 0; i < NUM_HARDPOINTS; i++) fprintf(o, " %u", r[0x2d + i]);
        fputs(" ; weapon index per hardpoint, 0 = the cannon station\n", o);
    }
}

/* ---- reading ---------------------------------------------------------------------------- */

static bool num(const char *s, long lo, long hi, long *out)
{
    char *end;
    bool hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    long v = strtol(s, &end, hex ? 16 : 10);
    if (!*s || *end || v < lo || v > hi) return false;
    *out = v;
    return true;
}

static bool read_name(const char *s, uint8_t *dst, int *len)
{
    *len = 0;
    if (*s++ != '"') return false;
    for (; *s && *s != '"'; s++) {
        int c = (unsigned char)*s;
        if (c == '\\') {
            s++;
            if (*s == 'x' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
                char h[3] = {s[1], s[2], 0};
                c = (int)strtol(h, NULL, 16);
                s += 2;
            } else if (*s == '"' || *s == '\\') c = *s;
            else return false;
        }
        if (*len >= 31 || c == 0) return false;
        dst[(*len)++] = (uint8_t)c;
    }
    return *s == '"' && !s[1];
}

#define FAIL(...) do { snprintf(err, errn, __VA_ARGS__); ini_free(f); return false; } while (0)

bool save_text_read(const char *text, uint8_t b[CFG_SIZE], char *err, size_t errn)
{
    ini *f = ini_parse(text);
    memset(b, 0, CFG_SIZE);
    long v;
    const char *s = ini_get(f, "file", "magic");
    b[0] = 0xbb;
    if (s) {
        if (!num(s, 0, 255, &v)) FAIL("[file] magic: bad value '%s'", s);
        b[0] = (uint8_t)v;
    }
    for (int i = 0; i < 10; i++)
        if ((s = ini_get(f, "options", k_opts[i]))) {
            if (!num(s, 0, 255, &v)) FAIL("[options] %s: bad value '%s'", k_opts[i], s);
            b[1 + i] = (uint8_t)v;
        }
    for (int sl = 0; sl < NUM_SLOTS; sl++) {
        char sec[16];
        snprintf(sec, sizeof sec, "pilot%d", sl + 1);
        uint8_t *r = b + 11 + sl * PILOT_REC;
        for (size_t i = 0; i < sizeof k_fields / sizeof k_fields[0]; i++) {
            if (!(s = ini_get(f, sec, k_fields[i].name))) continue;
            int sz = k_fields[i].size;
            long lo = sz == 4 ? INT32_MIN : 0, hi = sz == 4 ? INT32_MAX : sz == 2 ? 0xffff : 0xff;
            if (!num(s, lo, hi, &v)) FAIL("[%s] %s: bad value '%s'", sec, k_fields[i].name, s);
            for (int k = 0; k < sz; k++) r[k_fields[i].off + k] = (uint8_t)((uint32_t)v >> (8 * k));
        }
        int len = 0;
        if ((s = ini_get(f, sec, "name")) && !read_name(s, r + 1, &len))
            FAIL("[%s] name: expected \"...\" of at most 31 characters (\\\" \\\\ \\xNN escapes), got %s", sec, s);
        if ((s = ini_get(f, sec, "name_tail"))) {
            int i = len + 1;
            for (const char *p = s; *p;) {
                while (*p == ' ') p++;
                if (!*p) break;
                char *end;
                long x = strtol(p, &end, 16);
                if (end == p || x < 0 || x > 255 || i >= 31) FAIL("[%s] name_tail: needs %d hex bytes after a %d-character name", sec, 30 - len, len);
                r[1 + i++] = (uint8_t)x;
                p = end;
            }
        }
        if ((s = ini_get(f, sec, "hardpoints"))) {
            int i = 0;
            for (const char *p = s; *p;) {
                while (*p == ' ') p++;
                if (!*p) break;
                char *end;
                long x = strtol(p, &end, 10);
                if (end == p || x < 0 || x > 255 || i >= NUM_HARDPOINTS) FAIL("[%s] hardpoints: needs %d numbers 0..255", sec, NUM_HARDPOINTS);
                r[0x2d + i++] = (uint8_t)x;
                p = end;
            }
        }
    }
    ini_free(f);
    return true;
}

/* g_career_saved hook: [save] text_copy = true writes su25.cfg.txt next to su25.cfg */
static void text_copy(const uint8_t *bin, const char *path)
{
    if (!settings_bool("save", "text_copy", false)) return;
    char p[1040];
    snprintf(p, sizeof p, "%s.txt", path);
    FILE *t = fopen(p, "wb");
    if (!t) return;
    save_text_write(bin, t);
    fclose(t);
}

void save_text_install(void) { g_career_saved = text_copy; }

/* ---- command line ---------------------------------------------------------------------- */

int save_export(const char *cfg, const char *txt)
{
    FILE *in = fopen(cfg, "rb");
    if (!in) {
        fprintf(stderr, "cannot read %s\n", cfg);
        return 1;
    }
    uint8_t b[CFG_SIZE + 1];
    size_t n = fread(b, 1, sizeof b, in);
    fclose(in);
    if (n < CFG_SIZE) {
        fprintf(stderr, "%s: %zu bytes, a su25.cfg has %d\n", cfg, n, CFG_SIZE);
        return 1;
    }
    if (n > CFG_SIZE) fprintf(stderr, "%s: longer than %d bytes; the rest (ignored by the game) is not exported\n", cfg, CFG_SIZE);
    if (b[0] != 0xbb) fprintf(stderr, "%s: magic is 0x%02x, not 0xbb (the game will not load it)\n", cfg, b[0]);
    FILE *o = strcmp(txt, "-") ? fopen(txt, "wb") : stdout;
    if (!o) {
        fprintf(stderr, "cannot write %s\n", txt);
        return 1;
    }
    save_text_write(b, o);
    if (o != stdout && fclose(o) != 0) return 1;
    return 0;
}

int save_import(const char *txt, const char *cfg)
{
    FILE *in = strcmp(txt, "-") ? fopen(txt, "rb") : stdin;
    if (!in) {
        fprintf(stderr, "cannot read %s\n", txt);
        return 1;
    }
    size_t cap = 8192, n = 0;
    char *t = malloc(cap);
    for (size_t r; (r = fread(t + n, 1, cap - n - 1, in)) > 0;)
        if ((n += r) + 2 > cap) t = realloc(t, cap *= 2);
    t[n] = 0;
    if (in != stdin) fclose(in);
    uint8_t b[CFG_SIZE];
    char err[256];
    bool ok = save_text_read(t, b, err, sizeof err);
    free(t);
    if (!ok) {
        fprintf(stderr, "%s: %s\n", txt, err);
        return 1;
    }
    settings_mkdirs(cfg);
    FILE *o = fopen(cfg, "wb");
    if (!o) {
        fprintf(stderr, "cannot write %s\n", cfg);
        return 1;
    }
    bool w = fwrite(b, 1, CFG_SIZE, o) == CFG_SIZE;
    return fclose(o) == 0 && w ? 0 : 1;
}
