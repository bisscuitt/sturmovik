#include "frontend.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "fixmath.h"
#include "game.h"
#include "gfx.h"
#include "input.h"
#include "mission.h"
#include "rng.h"
#include "text.h"
#include "title.h"
#include "screens.h"

char g_mission_file[16];
int g_mission_variant;

static picture g_medal; /* DS:2270 "medal" */
static framebuffer *g_fe_fb;

/* ui_screen_reset 2f5e:1cf7 */
static void ui_screen_reset(void)
{
    gfx_set_font(&g_font_prop);
    g_text_fg = 0;
    gfx_reset_clip();
}

bool frontend_init(framebuffer *fb)
{
    g_fe_fb = fb;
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


/* ---------------- Pravda (2f5e:1513..17ad) ---------------- */

static picture g_faces;      /* DS:25da */
static char *g_pravda_buf;   /* DS:b854, 4000 bytes */
static uint8_t g_paper;      /* DS:b858 */
static uint8_t g_story_used[9]; /* DS:b89a */

static void pick_weather(void) { career_pick_weather(); }

static int pravda_pick_story(bool campaign)
{
    int i;
    do i = campaign ? (int)rng_random(3) + 6 : (int)rng_random(9);
    while (g_story_used[i]);
    g_story_used[i] = 1;
    return i;
}

static void pravda_draw_headline_story(void) { draw_wrapped_text(g_paper, NULL, 0xac, 0x48, 0x84, 0x78); }

static void pravda_draw_page(void)
{
    static const char *months[5] = {"November", "December", "January", "February", "March"}; /* DS:2650 */
    char date[40];
    pick_weather();
    ui_screen_reset();
    gfx_fill_rect(0x2e, 0x4d, 0x20, 0x20, 0, PATTERN_SOLID);
    int fx = (int)rng_random(3) << 5;
    int fy = (int)rng_random(3) << 5;
    gfx_blit(&g_faces, fx, fy, 0x20, 0x20, 0x2e, 0x4d);
    gfx_set_font(&g_font_4x6);
    int day = (int)rng_random(0x1c) + 1;
    int month = (int)rng_random(5);
    snprintf(date, sizeof date, "%s %d, 199%d", months[month], day, g_career.p.year + 1);
    gfx_fill_rect(0x5b, 0x39, 0x5a, 8, g_paper, PATTERN_SOLID);
    gfx_text(0x5e, 0x3a, date);
    text_pages_reset(strings_bin_get(g_career.weather + 0x25));
    draw_wrapped_text(g_paper, NULL, 0xe8, 7, 0x44, 0x38);
    memset(g_story_used, 0, sizeof g_story_used);
    text_pages_reset(strings_bin_get(pravda_pick_story(true) + 0x2b));
    draw_wrapped_text(g_paper, NULL, 0x10, 0x4c, 0x1c, 0x26);
    text_next_page();
    draw_wrapped_text(g_paper, NULL, 0x10, 0x70, 0x42, 0x4e);
    text_pages_reset(strings_bin_get(pravda_pick_story(false) + 0x2b));
    draw_wrapped_text(g_paper, NULL, 0x5c, 0x48, 0x46, 0x32);
    text_pages_reset(strings_bin_get(pravda_pick_story(false) + 0x2b));
    draw_wrapped_text(g_paper, NULL, 0x58, 0x7e, 0x50, 0x40);
    gfx_set_font(&g_font_prop);
    gfx_fill_rect(2, 0xbc, 0xa6, 10, 8, PATTERN_SOLID); /* DS:cd2d == 0 -> 8 */
    g_text_fg = 15;
    gfx_text(4, 0xbd, "\x15\x16 Year  \x1a\x19 More  \x1d Accept");
    g_text_fg = 0;
    strings_bin_concat(g_pravda_buf, 4000, 2, g_career.p.year * 2 + 0x65);
    text_pages_reset(g_pravda_buf);
    pravda_draw_headline_story();
}

bool pravda_screen(void)
{
    pilot *p = &g_career.p;
    uint8_t min_year = (p->total_score == 0 && p->medals == 0) ? 0 : p->year;
    static char buf[4000];
    g_pravda_buf = buf;
    g_paper = 0x12; /* DS:cd2c (256 colours) */
    ui_screen_reset();
    gfx_load_screen_pic("pravda");
    gfx_load_pic("faces", &g_faces);
    input_flush();
    pravda_draw_page();
    int k;
    for (;;) {
        k = ui_wait_key();
        if (k == '+' || k == '=' || k == KEY_KPPLUS) {
            if (++p->year > 2) p->year = min_year;
            pravda_draw_page();
        } else if (k == '-' || k == '_' || k == KEY_KPMINUS) {
            if (p->year == min_year) p->year = 2;
            else p->year--;
            pravda_draw_page();
        } else if (text_handle_pgup_pgdn(k)) {
            pravda_draw_headline_story();
        }
        if (k == KEY_ESC || k == KEY_ENTER) break;
    }
    pic_free(&g_faces);
    p->pravda_ok = k == KEY_ENTER;
    return k == KEY_ENTER;
}

/* ---------------- mission select (2f5e:10f2..14a4) ---------------- */

#define SCEN_REC 0x3c
static uint8_t *g_scen;     /* DS:b7ce: scenario.bin, filtered in place */
static int g_scen_count;    /* DS:b80a */
static int g_scen_sel;      /* DS:b806 */
static int g_preselect = -1;
int g_mission_index = -1;   /* index into the unfiltered scenario.bin */
static char g_mission_title[48];

void frontend_select_mission(int index, int variant)
{
    g_preselect = index;
    g_mission_variant = variant;
}

/* filter_scenarios_by_campaign 2f5e:12b1: keep records whose year mask has bit (1<<year) */
static void filter_scenarios(size_t len)
{
    int n = (int)(len / SCEN_REC), i = 0;
    g_scen_count = 0;
    uint8_t *r = g_scen;
    while (i < n) {
        if (!((1 << g_career.p.year) & (int)(int8_t)r[0x3b])) {
            n--;
            if (g_scen_count < n) memmove(r, r + SCEN_REC, (size_t)(n - g_scen_count) * SCEN_REC);
        } else {
            g_scen_count++;
            r += SCEN_REC;
            i++;
        }
    }
}

static void mission_select_draw_entry(int i)
{
    if (i >= g_scen_count) return;
    gfx_set_font(&g_font_prop);
    char name[46];
    memcpy(name, g_scen + i * SCEN_REC, 45);
    name[45] = 0;
    g_text_fg = (i == g_scen_sel) ? 4 : 0;
    gfx_text(g_textwin.ix + 8, (i % 12) * 0xb + g_textwin.iy + 0x1e, name);
}

static void mission_select_draw_page(void)
{
    gfx_set_font(&g_font_prop);
    g_text_fg = 0;
    const text_window *w = &g_textwin;
    gfx_text_centered(strings_bin_get_copy(0x37), w->ix, w->ix + w->iw - 1, w->iy + 9);
    int first = g_scen_sel - g_scen_sel % 12;
    for (int i = first; i < first + 12; i++) mission_select_draw_entry(i);
}

static void mission_select_move(int to)
{
    int old = g_scen_sel;
    g_scen_sel = to < 0 ? 0 : to;
    if (g_scen_sel >= g_scen_count) g_scen_sel = g_scen_count - 1;
    if (g_scen_sel == old) return;
    if (g_scen_sel / 12 == old / 12) {
        mission_select_draw_entry(old);
        mission_select_draw_entry(g_scen_sel);
    } else {
        mission_select_draw_page();
    }
}

/* scenario.bin record of the mission file chosen: index in the unfiltered file */
static void remember_mission(const uint8_t *rec)
{
    memcpy(g_mission_file, rec + 0x2d, 13);
    g_mission_file[13] = 0;
    memcpy(g_mission_title, rec, 45);
    g_mission_title[45] = 0;
}

bool mission_select_screen(void)
{
    size_t len;
    g_scen = ea_load("scenario.bin", &len);
    if (!g_scen) return false;
    filter_scenarios(len);
    g_scen_sel = 0;
    gfx_load_screen_pic("clipB");
    text_window_set(0x18, 0x1e, 0xd0, 0xa0, 0, 0, NULL);
    mission_select_draw_page();
    g_text_fg = 4;
    gfx_text(0x40, 0xb8, "\x1b\x1c Select     \x1d Accept");
    input_flush();
    int k;
    for (;;) {
        int r = g_scen_sel % 12;
        k = ui_wait_key();
        if (k == KEY_PGUP) mission_select_move(g_scen_sel - (r < 1 ? 12 : r));
        else if (k == KEY_PGDN) mission_select_move(g_scen_sel + (r < 0xb ? 0xb - r : 12));
        else if (k == KEY_HOME) mission_select_move(0);
        else if (k == KEY_END) mission_select_move(g_scen_count - 1);
        else if (k == KEY_UP || k == KEY_LEFT) mission_select_move(g_scen_sel - 1);
        else if (k == KEY_DOWN || k == KEY_RIGHT) mission_select_move(g_scen_sel + 1);
        else if (k == KEY_ENTER || k == KEY_ESC) break;
    }
    if (k == KEY_ENTER) {
        const text_window *w = &g_textwin;
        gfx_bevel_box(w->ix + 10, 0x55, w->iw - 0x14, 0x1e, 0xff0c, true);
        g_text_fg = 0;
        gfx_text(w->ix + 0x46, 0x60, "Please wait ...");
        input_present();
        remember_mission(g_scen + g_scen_sel * SCEN_REC);
        /* index in the unfiltered list, for the briefing loader */
        size_t n2;
        uint8_t *all = ea_load("scenario.bin", &n2);
        for (size_t i = 0; all && i < n2 / SCEN_REC; i++)
            if (!memcmp(all + i * SCEN_REC, g_scen + g_scen_sel * SCEN_REC, SCEN_REC)) g_mission_index = (int)i;
        free(all);
    }
    free(g_scen);
    g_scen = NULL;
    return k != KEY_ESC;
}

/* ---------------- report screens: briefing / debrief (2f5e:00a0, 0126) ---------------- */

static void report_draw_header(bool briefing)
{
    const text_window *w = &g_textwin;
    char *title = strings_bin_get_copy(briefing ? 0x57 : 0x5a);
    draw_wrapped_text(briefing ? 0x30 : 0xae, title, w->ix, w->iy, w->iw, w->ih);
    g_text_fg = 4; /* video class != 0 */
    if (briefing) gfx_text(0x2c, 0xb8, "\x1a\x19 More             \x1d Continue");
    else gfx_text(0x38, 0x9e, "\x1a\x19 More");
}

static void apply_loadout(bool reset_station);

/* show_report_screen 2f5e:0126 */
static bool show_report_screen(char *buf, bool briefing, int x, int y, int w, int h, int mx, int my)
{
    text_window_set(x, y, w, h, mx, my, buf);
    if (!briefing) {
        ui_screen_reset();
        gfx_load_screen_pic("enroll");
        gfx_load_pic("medal", &g_medal);
        if (g_career.p.rank + 1 < 7 && g_career.promotion_offered) {
            static char offer[] = "\n\nYou have been offered a promotion.  This will mean greater risks and greater "
                                  "responsibility.\n\nDo you wish to accept (y or n)?";
            gfx_fill_rect(0, 0xb2, 0xa4, 0x14, 1, PATTERN_SOLID);
            text_pages_reset(offer);
            draw_rank_and_medals(false);
            report_draw_header(false);
            int k;
            input_flush();
            do k = ui_wait_key();
            while (k != 'y' && k != 'n');
            if (k == 'y') {
                g_career.p.rank++;
                g_career.p.loadout_custom = 0;
            } else {
                g_career.promotion_offered = 0;
            }
            g_career.p.promo_points = 0;
            gfx_load_screen_pic("enroll");
            ui_screen_reset();
        }
    } else {
        ui_screen_reset();
        gfx_load_screen_pic("clipB");
        apply_loadout(true);
    }
    expand_report_template(briefing ? 1 : 0);
    text_pages_reset(buf);
    if (!briefing) draw_rank_and_medals(false);
    report_draw_header(briefing);
    input_flush();
    int k;
    for (;;) {
        k = ui_wait_key();
        if (k == KEY_ENTER) {
            if (text_next_page()) {
                report_draw_header(briefing);
                k = 0;
            }
        } else if (k == 'S' || k == 's') {
            config_save();
        } else if (k == KEY_HOME) {
            while (text_prev_page()) {
            }
            report_draw_header(briefing);
        } else if (k == KEY_END) {
            while (text_next_page()) {
            }
            report_draw_header(briefing);
        } else if (text_handle_pgup_pgdn(k)) {
            report_draw_header(briefing);
        }
        if (k == KEY_ESC || k == KEY_ENTER) break;
    }
    if (!briefing) pic_free(&g_medal);
    return k != KEY_ESC;
}

static const char *g_place_override;
static bool g_mission_loaded;

static const char *place_from_mission(int slot) { return g_place_override ? g_place_override : mission_slot_place(slot); }

/* mission_init 1068:aad5 (+ mission_briefing's overlay call): load world + mission, run entry 0 */
static bool ensure_mission(void)
{
    if (g_mission_loaded) return true;
    if (!g_mission_file[0]) {
        /* --screen briefing/map/weapons without going through mission select */
        size_t n;
        uint8_t *all = ea_load("scenario.bin", &n);
        if (!all) return false;
        int idx = g_preselect >= 0 && (size_t)g_preselect < n / SCEN_REC ? g_preselect : 0;
        g_mission_index = idx;
        remember_mission(all + idx * SCEN_REC);
        free(all);
    }
    text_set_place_resolver(place_from_mission);
    g_career.difficulty = g_rank_tier[g_career.p.rank % 7];
    g_mission_force_variant = g_mission_variant; /* --variant */
    g_mission_loaded = mission_init(g_mission_file, g_career.p.year, g_career.difficulty, 0);
    if (!g_mission_loaded) return false;
    mission_make_briefing();
    return true;
}

void frontend_set_place(const char *name) { g_place_override = name; }
bool frontend_load_mission(void) { return ensure_mission(); }

/* mission_briefing 1068:7494 (text part) */
bool briefing_screen(void)
{
    if (!ensure_mission()) return false;
    static char buf[TEXT_BUF_SIZE + 16];
    memset(buf, 0, sizeof buf);
    memcpy(buf, g_mis.briefing, OVL_TEXT_SIZE);
    return show_report_screen(buf, true, 0x28, 0x23, 0xb0, 0x94, 0, 0);
}

/* ---------------- end of mission (1068:7529, 2f5e:108a..10e5) ---------------- */

/* show_fullscreen_pic 2f5e:108a: brag / solitud / funeral / square, then a key */
static int show_fullscreen_pic(const char *name)
{
    gfx_reset_clip();
    gfx_load_screen_pic(name);
    gfx_set_font(&g_font_prop); /* select_normal_font */
    input_present();
    input_flush();
    return ui_wait_key();
}

bool debrief_screen(void)
{
    if (!ensure_mission()) return false;
    ui_screen_reset();
    static char buf[TEXT_BUF_SIZE + 16];
    memset(buf, 0, sizeof buf);
    mission_debrief_plan plan = mission_debrief_begin(buf);
    if (getenv("SU_DEBRIEF_TRACE"))
        fprintf(stderr, "debrief: success %d dead %d picture %s mission score %d\n", plan.success, plan.dead,
                plan.pic1 ? plan.pic1 : "-", (int)g_career.mission_score);
    if (!plan.report) { /* dead, no 0x8b: show_funeral_screen 2f5e:10d4 clears the pilot */
        show_fullscreen_pic(plan.pic1);
        pilot_clear_current();
        return true;
    }
    if (plan.pic1) {
        show_fullscreen_pic(plan.pic1);
        if (!strcmp(plan.pic1, "funeral")) pilot_clear_current();
    }
    bool ok = show_report_screen(buf, false, 8, 0x14, 0x90, 0x88, 0, 0);
    if (plan.dead) {
        pilot_clear_current();
        g_career.p.total_score = 0;
    }
    return ok;
}

/* ---------------- campaign map (2f5e:18b9..1ba8) ---------------- */

static picture g_misc; /* DS:2f90 "misc" */

/* world_to_map_xy 2f5e:18b9 (raw positions, pos>>16) */
static void world_to_map_xy(int32_t x, int32_t z, int *mx, int *my)
{
    static const int16_t xoff[3] = {3, 98, 61}; /* DS:2674 */
    int16_t xs = (int16_t)(x >> 16), zs = (int16_t)(z >> 16);
    *mx = (int)((int32_t)xs * 0xd3 / 0x407) + xoff[g_career.p.year % 3] - 4;
    *my = 0xba - (int)((int32_t)zs * 0xb7 / 0x407) - 4;
}

static void map_draw_legend(void)
{
    static const int16_t pos[3][2] = {{236, 86}, {8, 84}, {4, 84}}; /* DS:2668 */
    int x = pos[g_career.p.year % 3][0], y = pos[g_career.p.year % 3][1];
    int h = g_mis.nwaypoints * 0xc + 10;
    gfx_fill_rect(x - 2, y - 0xc, 0x3a, h, 0x0b, PATTERN_SOLID);
    gfx_rect_outline(x - 2, y - 0xc, 0x3a, h, 1); /* DS:cd2d == 0 -> 1 */
    gfx_text4x6(x + 0x10, y - 9, "LEGEND");
    for (int i = 0; i < g_mis.nwaypoints; i++) {
        int ly = y + i * 0xc;
        gfx_fill_rect(x, ly, 7, 7, 0, PATTERN_SOLID);
        gfx_blit(&g_misc, 0x20 + i * 8, 0x20, 8, 7, x, ly);
        gfx_text4x6(x + 8, ly + 1, g_mis.wp_name[i]);
    }
}

static void map_draw_waypoint(int n, int32_t x, int32_t z)
{
    int mx, my;
    world_to_map_xy(x, z, &mx, &my);
    if (n) gfx_fill_rect(mx, my, 7, 7, 0, PATTERN_SOLID);
    gfx_blit(&g_misc, n * 8 + 0x18, 0x20, 8, 7, mx, my);
}

/* the player object DS:011c for the in-flight map: position (+6/+0xe) and heading (+0x12) */
static bool g_map_have_player;
static int32_t g_map_px, g_map_pz;
static int g_map_phdg;
void map_set_player(int32_t x, int32_t z, int heading)
{
    g_map_have_player = true, g_map_px = x, g_map_pz = z, g_map_phdg = heading;
}

bool show_mission_map(bool briefing)
{
    if (!ensure_mission()) return false;
    gfx_load_pic("misc", &g_misc);
    gfx_reset_clip();
    g_text_fg = 0;
    static const char *maps[3] = {"1991_", "1992_", "1993_"}; /* DS:2698 */
    gfx_load_screen_pic(maps[g_career.p.year % 3]);
    map_draw_legend();
    for (int i = 0; i < g_mis.nwaypoints; i++) map_draw_waypoint(i + 1, g_mis.wp[i][0], g_mis.wp[i][2]);
    input_flush();
    int k;
    if (briefing) {
        k = ui_wait_key();
    } else {
        /* in flight (2f5e:1ba8): blink the player marker every 64 ticks at the player's position;
         * frame = angle_norm(0xb0 - heading) / 8 / 45 (8 headings, misc 8x7 at (frame * 8, 0x35)) */
        int mx, my;
        int32_t wx = g_map_have_player ? g_map_px : g_mis.obj ? g_mis.obj[0].x : g_mis.start[0];
        int32_t wz = g_map_have_player ? g_map_pz : g_mis.obj ? g_mis.obj[0].z : g_mis.start[2];
        int frame = g_map_have_player ? (fx_angle_norm(0xb0 - g_map_phdg) >> 3) / 45 : 0;
        world_to_map_xy(wx, wz, &mx, &my);
        static uint8_t under[7 * 32];
        uint8_t *px = gfx_pixels();
        int bx = mx & 0xfff0;
        for (int j = 0; j < 7; j++)
            for (int i = 0; i < 32; i++)
                under[j * 32 + i] = (my + j >= 0 && my + j < SCREEN_H && bx + i < SCREEN_W) ? px[(my + j) * SCREEN_W + bx + i] : 0;
        bool shown = true;
        do {
            bool phase = (input_ticks_ms() * 256 / 1000) & 0x40;
            if (phase != shown) {
                shown = !shown;
                if (shown) gfx_blit(&g_misc, frame * 8, 0x35, 8, 7, mx, my);
                else
                    for (int j = 0; j < 7; j++)
                        for (int i = 0; i < 32; i++)
                            if (my + j >= 0 && my + j < SCREEN_H && bx + i < SCREEN_W) px[(my + j) * SCREEN_W + bx + i] = under[j * 32 + i];
            }
            k = input_poll_key();
        } while (!k);
    }
    pic_free(&g_misc);
    return k != KEY_ESC;
}

/* ---------------- weapons loadout (2f5e:33a2..385f) ---------------- */

#define NUM_WEAPONS 13
static picture g_weapons; /* DS:25ee */
static uint8_t g_stock_left[NUM_WEAPONS]; /* DS:e5a6 */

/* DS:3172: stock per weapon and rank */
static const uint8_t weapon_stock[NUM_WEAPONS][7] = {
    {2, 2, 2, 2, 4, 6, 8}, {2, 2, 2, 2, 0, 0, 0}, {0, 0, 0, 0, 2, 2, 2}, {5, 6, 6, 6, 8, 8, 8},
    {2, 3, 4, 5, 6, 7, 8}, {0, 0, 0, 2, 4, 6, 8}, {8, 8, 8, 8, 8, 8, 8}, {0, 0, 2, 4, 6, 8, 8},
    {8, 8, 8, 8, 8, 8, 8}, {0, 2, 4, 6, 8, 8, 8}, {0, 0, 2, 4, 6, 8, 8}, {1, 1, 1, 1, 1, 1, 1},
    {2, 2, 2, 2, 2, 2, 2},
};
/* DS:31ce: hardpoint sprite boxes {x,y}; DS:3206: weapon label positions */
static const int16_t hp_box[NUM_HARDPOINTS][2] = {{0, 0},     {96, 154}, {200, 154}, {72, 147}, {224, 147}, {48, 140},
                                                  {248, 140}, {24, 133}, {272, 133}, {0, 127},  {296, 127}};
static const int16_t hp_label[NUM_HARDPOINTS][2] = {{0, 0},     {94, 102}, {201, 102}, {70, 104}, {225, 104}, {47, 106},
                                                    {248, 106}, {21, 108}, {274, 108}, {-3, 108}, {298, 108}};
/* DS:3232: label sprite {sx,sy} per weapon in the weapons pic; DS:3266: label heights */
static const int16_t weapon_label[NUM_WEAPONS][2] = {{168, 0},  {168, 0},  {168, 0},  {168, 10}, {168, 18}, {168, 28}, {192, 18},
                                                     {192, 0},  {192, 33}, {192, 18}, {192, 0},  {192, 43}, {168, 42}};
static const int16_t weapon_label_h[NUM_WEAPONS] = {10, 10, 10, 8, 10, 15, 15, 18, 10, 15, 18, 13, 18};
/* DS:31f9: hardpoints from left to right (0-delimited) */
static const uint8_t hp_order[13] = {0, 0, 9, 7, 5, 3, 1, 2, 4, 6, 8, 10, 0};

/* hardpoint_weapon_entry 2f5e:3430: DS:3138[hp] -> 5-byte entries; only "is it the end
 * marker (0xffff)" matters here. Lists: hp 1..8 take weapons 0..12, hp 9/10 only 0..2. */
static bool weapon_allowed(int w, int hp)
{
    if (w < 0) return false;
    if (hp >= 9) return w <= 2;
    return w <= 12;
}

static void apply_loadout(bool reset_station) { mission_apply_loadout(g_career.p.hardpoints, reset_station); }

static void draw_hardpoint(bool sel, int hp)
{
    int w = g_career.p.hardpoints[hp] % NUM_WEAPONS;
    int left = g_stock_left[w];
    int sy = 0, idx = w;
    if (w > 5) {
        sy = 0x20;
        idx = w - 6;
    }
    g_text_fg = 15;
    int bx = hp_box[hp][0], by = hp_box[hp][1];
    gfx_fill_rect(bx, by, 0x18, 0x20, 0, PATTERN_SOLID);
    gfx_blit(&g_weapons, idx * 0x18, sy, 0x18, 0x20, bx, by);
    gfx_fill_rect(hp_label[hp][0], hp_label[hp][1], 0x18, 0x12, 0, PATTERN_SOLID);
    gfx_blit(&g_weapons, weapon_label[w][0], weapon_label[w][1], 0x18, weapon_label_h[w], hp_label[hp][0], hp_label[hp][1]);
    if (sel) {
        int stock = weapon_stock[w][g_career.p.rank % 7];
        char t[24];
        gfx_rect_outline(bx, by, 0x18, 0x20, 0x0e);
        gfx_fill_rect(0x90, 0xa0, 0x30, 0x18, 0, PATTERN_SOLID);
        snprintf(t, sizeof t, "%d mounted", stock - left);
        gfx_text(0x90, 0xa0, t);
        snprintf(t, sizeof t, "%d in stock", left);
        gfx_text(0x90, 0xac, t);
    }
}

static bool hardpoint_swap_weapon(int hp, int w)
{
    if (!g_stock_left[w]) return false;
    g_stock_left[w]--;
    g_stock_left[g_career.p.hardpoints[hp] % NUM_WEAPONS]++;
    g_career.p.hardpoints[hp] = (uint8_t)w;
    draw_hardpoint(true, hp);
    return true;
}

bool weapons_loadout_only(void)
{
    pilot *p = &g_career.p;
    ui_screen_reset();
    gfx_load_screen_pic("load");
    gfx_load_pic("weapons", &g_weapons);
    init_default_loadout();
    for (int w = 0; w < NUM_WEAPONS; w++) g_stock_left[w] = weapon_stock[w][p->rank % 7];
    for (int hp = 1; hp < NUM_HARDPOINTS; hp++) {
        g_stock_left[p->hardpoints[hp] % NUM_WEAPONS]--;
        draw_hardpoint(hp == 1, hp);
    }
    g_text_fg = 0x0c; /* DS:cd2d == 0 */
    gfx_text(0x8e, 0xbb, "\x1d Accept");
    gfx_text(4, 0xbb, "\x1b\x1c Weapon");
    gfx_text(0xfa, 0xbb, "\x1e\x1f Hardpoint");
    input_flush();
    int hp = 1, pos = 5, k;
    do {
        k = ui_wait_key();
        if (k == KEY_UP || k == '-' || k == '_' || k == KEY_KPMINUS) {
            for (int w = p->hardpoints[hp] - 1; w >= 0; w--)
                if (hardpoint_swap_weapon(hp, w)) break;
        } else if (k == '+' || k == '=' || k == KEY_KPPLUS || k == KEY_DOWN) {
            for (int w = p->hardpoints[hp] + 1; weapon_allowed(w, hp); w++)
                if (hardpoint_swap_weapon(hp, w)) break;
        } else if (k == KEY_LEFT) {
            if (hp_order[pos]) {
                draw_hardpoint(false, hp);
                pos--;
                hp = hp_order[pos + 1];
                draw_hardpoint(true, hp);
            }
        } else if (k == KEY_RIGHT) {
            if (hp_order[pos + 2]) {
                draw_hardpoint(false, hp);
                pos++;
                hp = hp_order[pos + 1];
                draw_hardpoint(true, hp);
            }
        }
    } while (k != KEY_ESC && k != KEY_ENTER);
    pic_free(&g_weapons);
    apply_loadout(true);
    g_stores.fuel_bonus = 0; /* DS:2cc2: weapon 12 is a drop tank */
    for (int i = 1; i < NUM_HARDPOINTS; i++)
        if (p->hardpoints[i] == 12) g_stores.fuel_bonus += 500;
    p->loadout_custom = 1;
    config_save();
    return k != KEY_ESC;
}

/* weapons_loadout_screen 2f5e:3616: map preview first */
bool weapons_loadout_screen(void)
{
    if (!show_mission_map(true)) return false;
    return weapons_loadout_only();
}

/* ---------------- the front-end chain (game_main 1068:0006, front half) ---------------- */

bool g_fe_title = false;   /* DS:00d8 */
bool g_fe_protect = false; /* DS:00d9 */
bool g_fe_roster_first = false; /* DS:00da at start (0 in the original) */

int frontend_run(void)
{
    /* 1068:016a..01ce. Flags DS:00d8..00dc (title, protection, force roster, force Pravda,
     * mission select) are 1,1,0,0,1 at start; here the title and the copy protection are
     * options (g_fe_title, g_fe_protect: --no-intro, --protect). The title (2c44) is shown at
     * start and again after Esc in the roster (1068:0171, whatever DS:00d8 says); a failed
     * protection check ends the program (three misses: fatal_exit); once passed, DS:00d9 = 0. */
    enum { TITLE, ROSTER, PRAVDA, MISSIONS, BRIEFING } st = TITLE;
    bool force_roster = g_fe_roster_first, force_pravda = false, show_title = g_fe_title;
    for (;;) {
        switch (st) {
        case TITLE:
            if (show_title) {
                if (!title_sequence(g_fe_fb)) return 1; /* "exit to DOS" */
                gfx_bind(g_fe_fb);
                ui_screen_reset();
            }
            if (g_fe_protect) { /* copy_protection_quiz 2f5e:2574 */
                if (!screen_protect(g_fe_fb, 0, input_interactive(), NULL))
                    return 1; /* three misses: fatal_exit (2f5e:26fb) */
                g_fe_protect = false;
                gfx_bind(g_fe_fb);
                ui_screen_reset();
            }
            st = ROSTER;
            break;
        case ROSTER:
            if (!g_career.p.active || force_roster) {
                if (!roster_screen()) { /* Esc: back to the title (1068:01a5 -> 0171) */
                    if (!g_fe_title) return 1; /* without the title: quit */
                    show_title = true;
                    st = TITLE;
                    break;
                }
            }
            force_roster = false;
            st = PRAVDA;
            break;
        case PRAVDA:
            if (!g_career.p.pravda_ok || force_pravda) {
                if (!pravda_screen()) {
                    force_roster = true;
                    st = ROSTER;
                    break;
                }
            }
            force_pravda = false;
            st = MISSIONS;
            break;
        case MISSIONS:
            if (!mission_select_screen()) {
                force_pravda = true;
                st = PRAVDA;
                break;
            }
            g_mission_loaded = false;
            g_mission_variant = -1;
            st = BRIEFING;
            break;
        case BRIEFING:
            /* mission_briefing 1068:7494: report, then map + loadout; Esc -> mission select */
            if (!briefing_screen() || !weapons_loadout_screen()) {
                st = MISSIONS;
                break;
            }
            fprintf(stderr, "frontend: mission '%s' (%s, variant %d): flying\n", g_mission_title, g_mission_file,
                    g_mis.variant);
            /* game_main 1068:02c1..03f4: the flight, then mission_debrief 1068:7529 */
            if (!game_run(g_fe_fb)) return 0; /* window closed */
            gfx_bind(g_fe_fb);
            ui_screen_reset();
            debrief_screen();
            g_mission_loaded = false;
            /* 1068:0408: back to mission select with an active pilot, else the roster */
            if (g_career.p.active) {
                st = MISSIONS;
            } else {
                force_roster = true;
                st = ROSTER;
            }
            break;
        }
    }
}
