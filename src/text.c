#include "text.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "gfx.h"
#include "rng.h"

/* ---------------- strings.bin ---------------- */

static char *g_strings;
static size_t g_strings_len;
static char g_copy[1024]; /* DS:b73e */

bool strings_bin_load(void)
{
    if (g_strings) return true;
    uint8_t *d = ea_load("strings.bin", &g_strings_len);
    if (!d) return false;
    g_strings = malloc(g_strings_len + 1);
    memcpy(g_strings, d, g_strings_len);
    g_strings[g_strings_len] = 0;
    free(d);
    return true;
}

void strings_bin_free(void)
{
    free(g_strings);
    g_strings = NULL;
}

char *strings_bin_get(int n)
{
    if (!g_strings) return "";
    size_t i = 0;
    while (n > 0 && i < g_strings_len) {
        if (g_strings[i] == 0) n--;
        i++;
    }
    return g_strings + i;
}

char *strings_bin_get_copy(int n)
{
    snprintf(g_copy, sizeof g_copy, "%s", strings_bin_get(n));
    return g_copy;
}

void strings_bin_concat(char *dst, size_t cap, int n, int first)
{
    size_t o = 0;
    for (; n > 0; n--, first++)
        for (const char *s = strings_bin_get(first); *s && o + 1 < cap; s++) dst[o++] = *s;
    dst[o] = 0;
}

/* ---------------- window + paging ---------------- */

text_window g_textwin;
static char *g_pages[24]; /* DS:e6f1: start of page i; [i+1] is written by draw_wrapped_text */
static int g_page;        /* DS:e6eb */

void text_window_set(int x, int y, int w, int h, int mx, int my, char *buf)
{
    g_textwin = (text_window){x, y, w, h, x + mx, y + my, w - 2 * mx, h - 2 * my, buf};
}

void text_pages_reset(char *start)
{
    memset(g_pages, 0, sizeof g_pages);
    g_pages[0] = start;
    g_page = 0;
}

bool text_has_next_page(void) { return g_page + 1 < 24 && g_pages[g_page + 1] != NULL; }

bool text_next_page(void)
{
    bool r = text_has_next_page();
    if (r) g_page++;
    return r;
}

bool text_prev_page(void)
{
    bool r = g_page > 0;
    if (r) g_page--;
    return r;
}

int text_page_index(void) { return g_page; }

bool text_handle_pgup_pgdn(int key)
{
    if (key == 0x5100) return text_next_page();
    if (key == 0x4900) return text_prev_page();
    return false;
}

static bool is_space_or_ctrl(char c) { return (signed char)c < '!' && (signed char)c > 0; }

void draw_wrapped_text(int fill, const char *title, int x, int y, int w, int h)
{
    const font *f = gfx_font();
    int fh = f->height;
    char *p = g_pages[g_page], *q;
    if (!p) return;
    if (fill >= 0) gfx_fill_rect(x, y, w, h, (uint8_t)fill, PATTERN_SOLID);
    int ly = y;
    if (title) {
        g_text_fg = 4; /* DS:cd2d == 0 on VGA */
        gfx_text(x + (w >> 1) - (gfx_text_w(title) >> 1), y, title);
        gfx_hline(x, x + w - 1, y + fh + 1, 4);
        g_text_fg = 0;
        ly = y + fh + 4;
    }
    bool done = false;
    for (;;) {
        int acc = 0;
        q = p;
        for (;;) {
            int nw = acc;
            if (q > p) {
                signed char c = (signed char)q[-1];
                if (c > 0x1f || c < 1 || c == 0x13) nw = acc + gfx_char_w((uint8_t)c);
                else nw = w + 1; /* control code: forced break */
            }
            if (nw > w) {
                /* back off to the last space/control */
                while (q > p && !is_space_or_ctrl(q[-1])) q--;
                if (q <= p) {
                    /* no break point: the original draws up to the overflow position */
                    q = p;
                    int a2 = 0;
                    while (*q && a2 + gfx_char_w((uint8_t)*q) <= w) a2 += gfx_char_w((uint8_t)*q++);
                    if (q == p && *q) q++;
                }
                break;
            }
            if (*q == 0) {
                done = true;
                break;
            }
            q++;
            acc = nw;
        }
        char save = *q;
        *q = 0;
        gfx_text(x, ly, p);
        *q = save;
        ly += fh + 1;
        p = q;
        while (is_space_or_ctrl(*p) && *p != 1) p++;
        if (y + h < ly + fh + 1) {
            q = p;
            break;
        }
        if (done) break;
    }
    if (g_page + 1 < 24) g_pages[g_page + 1] = (*q == 0) ? NULL : q;
}

/* ---------------- report templates ---------------- */

static char *g_cur;          /* DS:b732 */
static char *g_sections[16]; /* DS:b708[]: 0 = buffer start, then after each code 2 */
static int g_nsections;      /* DS:b706 */
static bool g_medals_done;   /* DS:b731 */
static place_name_fn g_place_fn;

void text_set_place_resolver(place_name_fn fn) { g_place_fn = fn; }

/* text_insert 2f5e:0892: delete n bytes at the cursor, then insert s there (buffer is 0x578). */
static void text_insert(const char *s, int n)
{
    char *buf = g_textwin.buf, *end = buf + TEXT_BUF_SIZE;
    if (g_cur + n < end) memmove(g_cur, g_cur + n, (size_t)(end - (g_cur + n)));
    size_t len = strlen(s);
    if (g_cur + len < end) memmove(g_cur + len, g_cur, (size_t)(end - (g_cur + len)));
    memcpy(g_cur, s, (size_t)(g_cur + len <= end ? len : (size_t)(end - g_cur)));
    end[-1] = 0;
}

/* format_medal_awards 2f5e:0317 */
static void format_medal_awards(int n, unsigned bits, char *tmp, char *buf)
{
    bool first = true;
    for (int i = 4; i >= 0; i--) {
        if (!(bits & (1u << i))) continue;
        if (first) {
            strcpy(tmp, strings_bin_get_copy(0x86));
            sprintf(buf, tmp, strings_bin_get_copy(0x87 + i));
            first = false;
        } else {
            sprintf(tmp, " and the %s", strings_bin_get_copy(0x87 + i));
            strcat(buf, tmp);
        }
    }
    if (!first) {
        strcat(buf, ".  ");
        text_insert(buf, n);
    }
}

void expand_report_template(int mode)
{
    (void)mode;
    char buf[400], tmp[200];
    career *c = &g_career;
    g_medals_done = false;
    g_nsections = 1;
    g_sections[0] = g_textwin.buf;
    g_cur = g_textwin.buf;
    for (;; g_cur++) {
        unsigned code = (uint8_t)*g_cur;
        if (code > 0x14) continue;
        switch (code) {
        case 0x00:
            if (g_nsections < 16) g_sections[g_nsections] = g_cur;
            return;
        case 0x02: /* section break */
            if (g_nsections < 16) g_sections[g_nsections++] = g_cur + 1;
            break;
        case 0x03:
            text_insert("\x13", 1);
            break;
        case 0x05: { /* place name: 05 nn -> name of mission location DS:e3d0[nn] (1068:789e) */
            int id = c->place[(uint8_t)g_cur[1] & 31];
            const char *nm = g_place_fn ? g_place_fn(id) : NULL;
            snprintf(buf, sizeof buf, "%s", nm ? nm : "");
            text_insert(buf, 2);
            break;
        }
        case 0x06:
            sprintf(buf, strings_bin_get_copy(0x24), (long)c->mission_score, (long)c->p.total_score);
            text_insert(buf, 1);
            break;
        case 0x07: /* fate */
            text_insert("", 1);
            if (c->fate == 0 && c->landing == 3) break;
            text_insert("\x01\x01", 0);
            if (c->fate >= 3) {
                int si = c->fate == 7 ? 0x7e : c->fate + 0x38;
                sprintf(buf, "%s %s", c->p.name, strings_bin_get_copy(si));
                text_insert(buf, 0);
                break;
            }
            if (c->fate) text_insert(strings_bin_get_copy(c->fate + 0x3e), 0);
            if (c->landing <= 1) text_insert(strings_bin_get_copy((int)rng_random(5) + 0x12), 0);
            else if (c->landing == 2) text_insert(strings_bin_get_copy(0x17), 0);
            break;
        case 0x08: /* promotion + medals, once */
            if (g_medals_done) break;
            strcpy(tmp, strings_bin_get_copy(c->promotion_offered ? 0x6c : 0x6d));
            sprintf(buf, tmp, strings_bin_get_copy(0x6e + c->p.rank));
            text_insert(buf, 1);
            format_medal_awards(0, c->mission_medals, tmp, buf);
            text_insert(strings_bin_get_copy(0x5c), 0);
            g_medals_done = true;
            break;
        case 0x09: /* aircraft damage report */
            text_insert("", 1);
            if (c->ditched) {
                text_insert(strings_bin_get_copy(0x44), 0);
            } else if (c->damage == 0) {
                if (rng_bits(2) < 1) text_insert(strings_bin_get_copy(0x46 + (int)rng_random(3)), 0);
                text_insert(strings_bin_get_copy(0x45), 0);
            } else if (c->damage < 5) {
                text_insert(strings_bin_get_copy(0x49), 0);
            } else if (c->damage < 25) {
                text_insert(strings_bin_get_copy(0x4c + (int)rng_random(2)), 0);
                text_insert(strings_bin_get_copy(0x4a + (int)rng_random(2)), 0);
            } else {
                text_insert(strings_bin_get_copy(0x53 + (int)rng_random(2)), 0);
                text_insert(strings_bin_get_copy(0x50 + (int)rng_random(3)), 0);
                text_insert(strings_bin_get_copy(0x4e + (int)rng_random(2)), 0);
            }
            text_insert(strings_bin_get_copy(0x5b), 0);
            break;
        case 0x0a:
            text_insert(strings_bin_get_copy(0x23 + c->p.year), 1);
            break;
        case 0x0b: /* weather report (wind, FM block +0x196, is 0 before flight: strings.bin 0x61) */
            text_insert(strings_bin_get_copy(0x61), 1);
            text_insert(strings_bin_get_copy(0x25 + c->weather), 0);
            text_insert(strings_bin_get_copy(0x59), 0);
            break;
        case 0x0c:
            text_insert(strings_bin_get_copy(0x41), 1);
            break;
        case 0x0d: /* repair cost */
            if (c->damage_cost < 1000) sprintf(buf, strings_bin_get_copy(0x55), (unsigned)c->damage_cost);
            else sprintf(buf, strings_bin_get_copy(0x56), (unsigned)c->damage_cost / 1000, (unsigned)c->damage_cost % 1000);
            text_insert(buf, 1);
            break;
        case 0x0f:
            text_insert(strings_bin_get_copy(0x58), 1);
            break;
        case 0x11: /* rank */
            text_insert(c->p.active ? strings_bin_get_copy(0x6e + c->p.rank) : "", 1);
            break;
        case 0x12: /* career medals */
            format_medal_awards(1, c->p.medals, tmp, buf);
            break;
        case 0x13: /* score summary */
            if (c->p.total_score) {
                sprintf(buf, strings_bin_get_copy(0x42), (long)c->p.total_score);
                text_insert(buf, 1);
            } else if (c->p.active) {
                text_insert(strings_bin_get_copy(0x43), 1);
            }
            break;
        case 0x14:
            text_insert(c->p.name, 1);
            break;
        default: /* 1, 4, 0x0e, 0x10: left in the text */
            break;
        }
    }
}
