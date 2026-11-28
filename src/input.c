#include "input.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static framebuffer *g_fb;
static bool g_interactive;
static const char *g_shot;
static int g_script[1024];
static int g_nscript, g_pos;
static unsigned g_fake_ms;

static const struct {
    const char *name;
    int code;
} key_names[] = {
    {"Enter", KEY_ENTER}, {"Return", KEY_ENTER}, {"Esc", KEY_ESC},      {"BS", KEY_BS},
    {"Up", KEY_UP},       {"Down", KEY_DOWN},    {"Left", KEY_LEFT},    {"Right", KEY_RIGHT},
    {"PgUp", KEY_PGUP},   {"PgDn", KEY_PGDN},    {"Home", KEY_HOME},    {"End", KEY_END},
    {"KpMinus", KEY_KPMINUS}, {"KpPlus", KEY_KPPLUS}, {"Comma", ','}, {"Space", ' '},
    {"Idle", -1}, /* a poll with no key (16 ms pass), for screens that animate while waiting */
};

static void push(int k)
{
    if (g_nscript < (int)(sizeof g_script / sizeof g_script[0])) g_script[g_nscript++] = k;
}

static void parse_script(const char *s)
{
    while (s && *s) {
        const char *e = s;
        if (*s == '"') {
            for (e = s + 1; *e && *e != '"'; e++) push((unsigned char)*e);
            if (*e == '"') e++;
        } else {
            while (*e && *e != ',') e++;
            size_t n = (size_t)(e - s);
            if (n == 1) {
                push((unsigned char)*s);
            } else if (n > 1 && *s == '*') {
                int r = atoi(s + 1);
                int last = g_nscript ? g_script[g_nscript - 1] : 0;
                while (r-- > 0 && last) push(last);
            } else if (n > 1) {
                bool found = false;
                for (size_t i = 0; i < sizeof key_names / sizeof key_names[0]; i++)
                    if (strlen(key_names[i].name) == n && strncasecmp(key_names[i].name, s, n) == 0) {
                        push(key_names[i].code);
                        found = true;
                    }
                if (!found) fprintf(stderr, "keys: unknown token '%.*s'\n", (int)n, s);
            }
        }
        s = (*e == ',') ? e + 1 : e;
    }
}

void input_init(framebuffer *fb, bool interactive, const char *script, const char *shot)
{
    g_fb = fb;
    g_interactive = interactive;
    g_shot = shot;
    g_nscript = g_pos = 0;
    parse_script(script);
}

bool input_interactive(void) { return g_interactive; }

void input_present(void)
{
    if (g_interactive) plat_present(g_fb);
}

void input_snapshot(void)
{
    if (g_shot) plat_screenshot(g_fb, g_shot);
}

static int scripted(void)
{
    if (g_pos < g_nscript) return g_script[g_pos++];
    /* script exhausted: this is the frame the original would be showing now */
    input_snapshot();
    plat_shutdown();
    exit(0);
}

int input_wait_key(void)
{
    if (!g_interactive) {
        int k;
        while ((k = scripted()) == -1) {
        }
        return k;
    }
    for (;;) {
        plat_present(g_fb);
        int k;
        if (!plat_poll_dos(&k)) {
            plat_shutdown();
            exit(0);
        }
        if (k == KEY_CTRL_C) {
            plat_shutdown();
            exit(0);
        }
        if (k) return k;
        plat_delay(10);
    }
}

int input_poll_key(void)
{
    if (!g_interactive) {
        g_fake_ms += 16;
        int k = scripted();
        return k == -1 ? 0 : k;
    }
    plat_present(g_fb);
    int k;
    if (!plat_poll_dos(&k)) {
        plat_shutdown();
        exit(0);
    }
    if (k == KEY_CTRL_C) {
        plat_shutdown();
        exit(0);
    }
    if (!k) plat_delay(10);
    return k;
}

void input_flush(void)
{
    if (!g_interactive) return;
    int k;
    while (plat_poll_dos(&k) && k) {
    }
}

unsigned input_ticks_ms(void) { return g_interactive ? (unsigned)plat_ticks_ms() : g_fake_ms; }
