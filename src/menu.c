/* In-flight menu bar (seg 2d62): menubar_layout 000e, menubar_run 00d0, the item/title drawing
 * 03b4..0651, inflight_menu 068c (check marks + the actions), show_about_box 0b0d, and
 * confirm_exit_to_dos 2ea2:0acf.
 *
 * The menus are read from the EXE: 5 descriptors of 0x18 bytes at DS:1070 (count DS:106e):
 * +0 x, +2 y, +4 w, +6 h of the drop-down (computed by menubar_layout), +8/+a/+c/+e the title box,
 * +10 title (near), +12 far pointer to the NUL-separated items, +16 item count, +17 width in
 * characters. Items start with a check-mark slot (0x1d or ' '); '#' expands to 4 spaces and a
 * trailing '*' draws a separator under the item. */
#include "menu.h"

#include <stdio.h>
#include <string.h>

#include "career.h"
#include "exe.h"
#include "frontend.h"
#include "gfx.h"
#include "input.h"

#define MENUS 5
#define ITEMS 16

typedef struct {
    int x, y, w, h;              /* drop-down box */
    int tx, ty, tw, th;          /* title in the bar */
    char title[16];
    char item[ITEMS][40];
    int count, width;
} menu_t;

static menu_t g_menu[MENUS];
static int g_nmenu;
static const uint8_t k_bg = 0x0c; /* DS:106c (menubar_set_bg_color: 0xff0c on non-CGA) */

static void read_cstr(uint32_t a, char *out, int n)
{
    int i = 0;
    for (; i < n - 1 && exe_u8(a + (uint32_t)i); i++) out[i] = (char)exe_u8(a + (uint32_t)i);
    out[i] = 0;
}

void menu_init(game_t *g) /* menubar_layout 2d62:000e */
{
    (void)g;
    g_nmenu = exe_u16(exe_dsa(0x106e));
    if (g_nmenu > MENUS) g_nmenu = MENUS;
    int tx = 8;
    for (int m = 0; m < g_nmenu; m++) {
        menu_t *M = &g_menu[m];
        uint32_t d = exe_dsa((uint16_t)(0x1070 + m * 0x18));
        read_cstr(exe_dsa(exe_u16(d + 0x10)), M->title, sizeof M->title);
        M->count = exe_u8(d + 0x16);
        M->width = exe_u8(d + 0x17);
        if (M->count > ITEMS) M->count = ITEMS;
        uint32_t a = exe_lin((uint16_t)(exe_u16(d + 0x14) + 0x1000), exe_u16(d + 0x12));
        for (int i = 0; i < M->count; i++) {
            read_cstr(a, M->item[i], sizeof M->item[i]);
            while (exe_u8(a)) a++;
            a++;
        }
        M->tx = tx;
        M->ty = 0;
        M->tw = (int)strlen(M->title) * 4 + 8;
        M->th = 9;
        M->w = M->width * 4 + 0x18;
        int x = tx;
        while (x + M->w > SCREEN_W) x -= 8;
        M->x = x;
        M->y = 9;
        M->h = M->count * 9 + 2;
        tx += M->tw;
    }
}

/* menubar_set_check 2d62:061b: code = menu<<8 | item */
static void set_check(bool on, int code)
{
    int m = code >> 8, i = code & 0xff;
    if (m < g_nmenu && i < g_menu[m].count) g_menu[m].item[i][0] = on ? 0x1d : ' ';
}

static void draw_title(bool hl, int m) /* 2d62:03b4 */
{
    menu_t *M = &g_menu[m];
    gfx_fill_rect(M->tx, M->ty + 1, M->tw, M->th - 1, hl ? 0 : k_bg, PATTERN_SOLID);
    g_text_fg = hl ? 15 : 0;
    gfx_text4x6(M->tx + 4, M->ty + 2, M->title);
}

/* menubar_format_item 2d62:04ec: '#' -> 4 spaces, trailing '*' = separator (removed) */
static bool format_item(char *out, const char *s)
{
    char *o = out;
    for (; *s; s++) {
        if (*s == '#') {
            memcpy(o, "    ", 4);
            o += 4;
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
    if (o > out && o[-1] == '*') {
        o[-1] = 0;
        return true;
    }
    return false;
}

static void draw_item(bool hl, int i, int m) /* 2d62:0555 */
{
    menu_t *M = &g_menu[m];
    gfx_fill_rect(M->x + 8, i * 9 + 10, M->width * 4 + 8, 9, hl ? 0 : k_bg, PATTERN_SOLID);
    g_text_fg = hl ? 15 : 0;
    char buf[96];
    bool sep = format_item(buf, M->item[i]);
    gfx_text4x6(M->x + 0xc, i * 9 + 0xc, buf);
    if (sep) gfx_hline(M->x + 1, M->x + M->w - 2, i * 9 + 0x12, 0);
}

static uint8_t g_under[SCREEN_W * SCREEN_H]; /* save-under (the original copies the page) */

static void open_dropdown(int m) /* 2d62:041f */
{
    menu_t *M = &g_menu[m];
    gfx_bevel_box(M->x, M->y, M->w, M->h, 0xff00 | k_bg, true);
    for (int i = 0; i < M->count; i++) draw_item(false, i, m);
}

static void close_dropdown(void) /* 2d62:0651: restore below the bar, redraw the bar's bottom line */
{
    uint8_t *px = gfx_pixels();
    memcpy(px + 10 * SCREEN_W, g_under + 10 * SCREEN_W, (size_t)(SCREEN_H - 10) * SCREEN_W);
    gfx_hline(1, 0x13f, 9, 0);
}

/* menubar_run 2d62:00d0: returns menu<<8 | item, item 0xffff for Esc */
static int menubar_run(game_t *g)
{
    gfx_reset_clip();
    uint8_t *px = gfx_pixels();
    memcpy(g_under, px, sizeof g_under);
    gfx_bevel_box(0, 0, 0x140, 10, 0xff00 | k_bg, false);
    for (int m = 0; m < g_nmenu; m++) draw_title(false, m);
    g_text_fg = 0;
    gfx_text4x6(0x100, 2, "STORMOVIK (TM)");
    draw_title(true, 0);
    open_dropdown(0);
    int m = 0, i = 0;
    for (;;) {
        draw_item(true, i, m);
        int nm = m, ni = i;
        for (;;) {
            int k = game_wait_key(g);
            if (k == 0) k = 0x1b; /* window closed / script ended */
            if (k == 0x4700) ni = 0;
            else if (k == 0x03) {
                if (menu_confirm_exit(g)) return 1; /* "EXIT TO DOS" */
            } else if (k == 0x0d || k == 0x1b) {
                close_dropdown();
                memcpy(px, g_under, sizeof g_under);
                return m << 8 | (k == 0x1b ? 0xffff : i);
            } else if (k == 0x4800) {
                if (i - 1 >= 0) ni = i - 1;
            } else if (k == 0x4b00) {
                nm = m - 1 < 0 ? g_nmenu - 1 : m - 1;
            } else if (k == 0x4d00) {
                nm = m + 1 >= g_nmenu ? 0 : m + 1;
            } else if (k == 0x4f00) {
                ni = g_menu[m].count - 1;
            } else if (k == 0x5000) {
                if (i + 1 < g_menu[m].count) ni = i + 1;
            }
            int old = i;
            if (nm != m) {
                draw_title(false, m);
                close_dropdown();
                ni = old = 0;
                draw_title(true, nm);
                open_dropdown(nm);
                draw_item(true, 0, nm);
                m = nm;
            }
            if (old != ni) {
                draw_item(false, old, m);
                i = ni;
                break;
            }
            i = ni;
        }
    }
}

static void about_box(game_t *g) /* show_about_box 2d62:0b0d */
{
    gfx_reset_clip();
    gfx_bevel_box(0x50, 0x21, 0xa0, 0x23, 0xff00 | k_bg, true);
    g_text_fg = 0;
    gfx_text4x6(0x84, 0x28, "STORMOVIK (TM)");
    gfx_text4x6(100, 0x2f, "BY RICK TIBERI & BRENT IVERSON");
    gfx_text4x6(0x70, 0x36, "(c) 1990 ELECTRONIC ARTS");
    game_wait_key(g);
}

bool menu_run(game_t *g) /* inflight_menu 2d62:068c */
{
    if (!g_nmenu) menu_init(g);
    career *c = &g_career;
    set_check(c->sound_flags & 1, 0x100);
    set_check(!(c->sound_flags & 1), 0x101);
    set_check(c->sound_flags & 2, 0x102);
    set_check(c->sound_flags & 4, 0x103);
    set_check(g->control == CTRL_KEYBOARD, 0x200);
    set_check(g->control == CTRL_JOYSTICK, 0x201);
    set_check(g->control == CTRL_MOUSE, 0x202);
    set_check(g->control == 4, 0x203);
    static const int views[13] = {1, 0xf, 0xd, 0xb, 0xc, 0, 0xe, 2, 5, 6, 7, 3, 8};
    for (int i = 0; i < 13; i++) set_check(g->view_mode == views[i], 0x300 + i);
    set_check(c->detail == 0, 0x400);
    set_check(c->detail == 1, 0x401);
    set_check(c->detail == 2, 0x402);
    set_check(c->cockpit_speed == 0, 0x403);
    set_check(c->cockpit_speed == 1, 0x404);
    set_check(c->cockpit_speed == 2, 0x405);
    set_check(c->easy_landings, 0x406);
    set_check(c->flicker, 0x407);
    int r = menubar_run(g);
    bool keep = true;
    switch (r) {
    case 0x000: g->mission_end = 0; break; /* END MISSION */
    case 0x001: /* EXIT TO DOS */
        if (menu_confirm_exit(g)) keep = false;
        break;
    case 0x002: about_box(g); break;
    case 0x100: c->sound_flags |= 1; break;
    case 0x101: c->sound_flags &= 0xfe; break;
    case 0x102: c->sound_flags ^= 2; break;
    case 0x103: c->sound_flags ^= 4; break;
    case 0x200: g->control = CTRL_KEYBOARD; g->stick_x = g->stick_y = 0; break; /* set_control_device */
    case 0x201: g->control = CTRL_JOYSTICK; g->stick_x = g->stick_y = 0; break;
    case 0x202: case 0x203: g->control = CTRL_MOUSE; g->stick_x = g->stick_y = 0; break;
    case 0x302: game_key_push(0x3d00); break; /* MAP: F3 through the key queue */
    case 0x30d: game_zoom(g, 1); break;
    case 0x30e: game_zoom(g, -1); break;
    case 0x400: case 0x401: case 0x402: c->detail = (uint8_t)(r & 3); break; /* set_detail_level */
    case 0x403: case 0x404: case 0x405: c->cockpit_speed = (uint8_t)(r - 0x403); break;
    case 0x406:
        c->easy_landings = !c->easy_landings;
        c->easy_landings_used |= c->easy_landings;
        break;
    case 0x407: c->flicker = !c->flicker; break;
    default:
        if (r >= 0x300 && r <= 0x30c && r != 0x302) game_set_view(g, views[r - 0x300]);
        break;
    }
    return keep;
}

bool menu_confirm_exit(game_t *g) /* confirm_exit_to_dos 2ea2:0acf */
{
    if (!input_interactive()) return false;
    int k = popup_ask_key("PRESS \"Y\" TO EXIT TO DOS, OR ANY OTHER KEY TO CONTINUE.");
    (void)g;
    if (k == 'y' || k == 'Y') {
        config_save();
        return true;
    }
    return false;
}
