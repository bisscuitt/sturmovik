#include "frontend.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "gfx.h"
#include "input.h"
#include "rng.h"
#include "text.h"

char g_mission_file[16];
int g_mission_variant;

static picture g_medal; /* DS:2270 "medal" */

/* ui_screen_reset 2f5e:1cf7 */
static void ui_screen_reset(void)
{
    gfx_set_font(&g_font_prop);
    g_text_fg = 0;
    gfx_reset_clip();
}

bool frontend_init(framebuffer *fb)
{
    gfx_bind(fb);
    input_present(); /* nothing yet; keeps the window alive */
    if (!gfx_fonts_load() || !strings_bin_load()) return false;
    ui_screen_reset();
    career_defaults();
    config_load(true);
    return true;
}

/* ---------------- shared widgets ---------------- */

static int ui_wait_key(void) { return input_wait_key(); }

/* edit_draw_cursor 2f5e:2712 */
static void edit_draw_cursor(int x, int y, int w, bool on, int tw)
{
    int px = x + tw;
    if (on) {
        gfx_fill_rect(px, y, 8, 9, 7, PATTERN_SOLID);
        px += 8;
    }
    gfx_fill_rect(px, y, x - px + w, 9, 15, PATTERN_SOLID);
}

bool edit_text_line(int x, int y, int w, char *s)
{
    gfx_hline(x, x + w - 1, y + 9, 0);
    gfx_set_font(&g_font_prop);
    g_text_fg = 0;
    gfx_fill_rect(x, y, w, 9, 15, PATTERN_SOLID);
    gfx_text(x, y, s);
    edit_draw_cursor(x, y, w, true, gfx_text_w(s));
    for (;;) {
        int k = ui_wait_key();
        size_t len = strlen(s);
        if (k == KEY_BS || k == KEY_LEFT) {
            if (len) {
                s[len - 1] = 0;
                edit_draw_cursor(x, y, w, true, gfx_text_w(s));
            }
        } else if (k == KEY_ENTER) {
            g_text_fg = 0;
            gfx_text(x, y, s);
            edit_draw_cursor(x, y, w, false, gfx_text_w(s));
            return true;
        } else if (k == KEY_ESC) {
            return false;
        } else {
            int tw = gfx_text_w(s), cw = gfx_char_w((uint8_t)k);
            if (k > 0x1f && k < 0x80 && len < 30 && tw + cw < w - 8) {
                s[len] = (char)k;
                s[len + 1] = 0;
                gfx_fill_rect(x + tw, y, cw, 9, 15, PATTERN_SOLID);
                char ch[2] = {(char)k, 0};
                gfx_text(x + tw, y, ch);
                edit_draw_cursor(x, y, w, true, tw + cw);
            }
        }
    }
}

int popup_ask_key(const char *msg)
{
    char up[128];
    snprintf(up, sizeof up, "%s", msg);
    for (char *p = up; *p; p++) *p = (char)toupper((unsigned char)*p);
    int w = (int)strlen(up) * 4 + 0x18, x = 0xa0 - (w >> 1);
    /* popup_open 2ea2:0553: save under (w+6)x(h+6), bevel box with shadow, text colour 0 */
    uint8_t *px = gfx_pixels();
    static uint8_t save[SCREEN_W * SCREEN_H];
    memcpy(save, px, sizeof save);
    gfx_bevel_box(x, 0x43, w, 0x1a, 0xff0c, true);
    uint8_t fg = g_text_fg;
    g_text_fg = 0;
    gfx_text4x6(x + 0xc, 0x4d, up);
    int k = ui_wait_key();
    memcpy(px, save, sizeof save);
    g_text_fg = fg;
    return k;
}

/* DS:23a8: star positions {x,y} per rank (4 per rank 1..4; ranks 5,6 reuse 1,2 on the second board) */
static const int16_t rank_stars[16][2] = {
    {42, 17}, {0, 0},   {0, 0},   {0, 0},   {37, 20}, {44, 16}, {0, 0},   {0, 0},
    {33, 15}, {51, 19}, {45, 23}, {0, 0},   {25, 13}, {59, 20}, {51, 25}, {37, 17},
};
/* DS:23e8: mission medal sprites {sx,sy,w,h} in medal pic; DS:2410 positions when several */
static const int16_t medal_spr[5][4] = {
    {40, 0, 32, 27}, {72, 0, 72, 43}, {144, 0, 32, 37}, {176, 0, 48, 42}, {224, 0, 88, 72}};
static const int16_t medal_pos[5][2] = {{177, 101}, {173, 156}, {292, 101}, {274, 157}, {205, 104}};

void draw_rank_and_medals(bool roster)
{
    int r = g_career.p.rank;
    /* shoulder board, 80x37 from medal pic (0|80, 43) to (240, 8): bitmap_blit (opaque) */
    if (r < 5) {
        gfx_blit_opaque(&g_medal, 0, 0x2b, 0x50, 0x25, 0xf0, 8);
    } else {
        gfx_blit_opaque(&g_medal, 0x50, 0x2b, 0x50, 0x25, 0xf0, 8);
        r -= 4;
    }
    for (int i = 0; r > 0 && i < 4; i++) {
        const int16_t *s = rank_stars[(r - 1) * 4 + i];
        if (s[0]) gfx_blit(&g_medal, 0, i == 1 ? 8 : 0, 8, 8, s[0] + 0xf0, s[1] + 8);
    }
    if (roster) {
        /* career medal ribbons 24x6 from (16, i*6), stacked down from (220,72) in columns of 3 */
        int dx = 0xdc, dy = 0x48;
        for (int i = 0; i < 5; i++) {
            if (!(g_career.p.medals & (1 << i))) continue;
            gfx_blit(&g_medal, 0x10, i * 6, 0x18, 6, dx, dy);
            dy += 8;
            if (dy > 0x58) {
                dy = 0x48;
                dx += 0x18;
            }
        }
        return;
    }
    int n = 0;
    for (int i = 0; i < 5; i++)
        if (g_career.mission_medals & (1 << i)) n++;
    for (int i = 0; i < 5; i++) {
        if (!(g_career.mission_medals & (1 << i))) continue;
        const int16_t *m = medal_spr[i];
        int dx = n > 1 ? medal_pos[i][0] : 0xf4 - (m[2] >> 1);
        int dy = n > 1 ? medal_pos[i][1] : 0x96 - (m[3] >> 1);
        gfx_blit(&g_medal, m[0], m[1], m[2], m[3], dx, dy);
    }
    /* then the career ribbons, as above */
    int dx = 0xdc, dy = 0x48;
    for (int i = 0; i < 5; i++) {
        if (!(g_career.p.medals & (1 << i))) continue;
        gfx_blit(&g_medal, 0x10, i * 6, 0x18, 6, dx, dy);
        dy += 8;
        if (dy > 0x58) {
            dy = 0x48;
            dx += 0x18;
        }
    }
}

/* ---------------- roster (2f5e:2066..2266) ---------------- */

static const char roster_template[] = "Name:        \x14\x01Rank:        \x11\x01Summary:    \x13\x12"; /* DS:2750 */
static bool g_roster_new; /* DS:b864: freshly created pilot, rank may be changed */

static void roster_text_init(char *buf)
{
    snprintf(buf, TEXT_BUF_SIZE, "%s", roster_template);
    text_window_set(8, 0x1e, 0x90, 100, 0, 0, buf);
    expand_report_template(1);
    text_pages_reset(buf);
}

static void roster_draw(void)
{
    gfx_fill_rect(0, 0xab, 0xa4, 0x1d, 0x2c, PATTERN_SOLID);
    gfx_fill_rect(0, 0xab, 0xa4, 0x1d, 0x2b, 0x5a);
    gfx_fill_rect(0xa8, 100, 0x98, 100, 0xda, PATTERN_SOLID);
    g_text_fg = 15;
    gfx_text(0xb8, 0x68, g_career.p.active ? "\x1d to Accept pilot" : "\x1d to Enter pilot name");
    gfx_text(0xb8, 0x73, "\x1f for Next pilot");
    gfx_text(0xb8, 0x7e, "\x1e for Previous pilot");
    if (g_roster_new) {
        gfx_text(0xb8, 0x89, "\x16 to Advance rank");
        gfx_text(0xb8, 0x94, "\x15 to Reduce rank");
    }
    if (g_career.p.active) gfx_text(0xb8, 0x9f, "D to Delete pilot");
    gfx_text(0xb8, 0xaa, "L to Load from disk");
    gfx_text(0xb8, 0xb5, "S to Save to disk");
    g_text_fg = 0;
    gfx_text(0x38, 0x9e, "\x1a \x19 More");
    const text_window *w = &g_textwin;
    draw_wrapped_text(0xae, NULL, w->ix, w->iy, w->iw, w->ih);
}

static void roster_redraw(char *buf)
{
    if (!g_career.p.active) pilot_clear_current();
    roster_text_init(buf);
    roster_draw();
    draw_rank_and_medals(true);
}

bool roster_screen(void)
{
    static char buf[TEXT_BUF_SIZE + 16];
    g_roster_new = false;
    ui_screen_reset();
    gfx_load_screen_pic("enroll");
    gfx_load_pic("medal", &g_medal);
    roster_text_init(buf);
    roster_draw();
    draw_rank_and_medals(true);
    input_flush();
    int k;
    for (;;) {
        k = ui_wait_key();
        pilot *p = &g_career.p;
        switch (k) {
        case '_': case '-': case KEY_KPMINUS:
            if (g_roster_new) {
                if (p->rank) p->rank--;
                roster_redraw(buf);
            }
            break;
        case '+': case '=': case KEY_KPPLUS:
            if (g_roster_new) {
                if (p->rank + 1 < 7) p->rank++;
                roster_redraw(buf);
            }
            break;
        case KEY_ENTER:
            if (!p->active) {
                pilot_clear_current();
                edit_text_line(0x30, 0x1e, 100, p->name);
                if (!p->name[0]) strcpy(p->name, "Comrade");
                p->active = 1;
                g_roster_new = true;
                roster_redraw(buf);
                k = 0;
            }
            break;
        case KEY_UP: case KEY_LEFT:
            if (g_career.slot != 0) {
                pilot_switch_slot(g_career.slot - 1);
                g_roster_new = false;
                roster_redraw(buf);
            }
            break;
        case KEY_DOWN: case KEY_RIGHT:
            if (g_career.slot <= 2) {
                pilot_switch_slot(g_career.slot + 1);
                roster_redraw(buf);
                g_roster_new = false;
            }
            break;
        case 'D': case 'd':
            if (p->active && tolower(popup_ask_key("DELETE THIS CHARACTER? (PRESS 'Y' TO CONFIRM.)")) == 'y') {
                p->active = 0;
                g_roster_new = false;
                roster_redraw(buf);
            }
            break;
        case 'L': case 'l':
            config_load(false);
            g_roster_new = false;
            roster_redraw(buf);
            break;
        case 'S': case 's':
            config_save();
            g_roster_new = false;
            break;
        default:
            if (text_handle_pgup_pgdn(k)) roster_draw();
            break;
        }
        if (k == KEY_ENTER || k == KEY_ESC) break;
    }
    g_career.difficulty = g_rank_tier[g_career.p.rank];
    pic_free(&g_medal);
    ui_screen_reset();
    return k != KEY_ESC;
}

/* ---- TODO stubs ---- */
void frontend_select_mission(int index, int variant) { (void)index; g_mission_variant = variant; }
bool pravda_screen(void) { return false; }
bool mission_select_screen(void) { return false; }
bool briefing_screen(void) { return false; }
bool show_mission_map(bool briefing) { (void)briefing; return false; }
bool weapons_loadout_screen(void) { return false; }
bool weapons_loadout_only(void) { return false; }
int frontend_run(void) { return roster_screen() ? 0 : 1; }
