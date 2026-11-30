/* Modern display options and the compositor (see modern.h). */
#include "modern.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

modern_opts g_modern = {1, MODERN_ASPECT_ORIGINAL, 4.0 / 3.0, 1.0, false, 0, 0, false, -1.0};

/* command-line values (unset: 0 / -1), applied over the settings file */
static struct {
    int res, aspect_mode, interp, w, h, full;
    double aspect, view;
    bool preset, classic;
} A = {0, -1, -1, 0, 0, -1, 0, 0, false, false};

static bool g_off;                 /* F11 */
static bool g_cfg_full;            /* modern.cfg names fullscreen (it then wins over the couch default) */
static bool g_valid;               /* a modern frame to composite */
static uint8_t g_snap[SCREEN_W * SCREEN_H];
/* pixels the cockpit frame covers this frame (modern_cover_*): always 2D, even where the art has
 * the colour of the 3D under it (the frame == snapshot test alone let the 3D through there) */
static uint8_t g_cover[SCREEN_W * SCREEN_H];
static int g_vp[4];                /* the frame's 3D viewport (original pixels) */
static rworld *g_world;
static uint8_t *g_hd, *g_out;      /* hi-res 3D, composite */
static size_t g_hd_cap;
static int g_hvw, g_hs;            /* canvas of g_hd: width (original pixels), scale */
static uint64_t g_t_cur, g_t_prev, g_t_present;

static void preset(modern_opts *o)
{
    o->res = 4;
    o->aspect_mode = MODERN_ASPECT_WINDOW;
    o->view = 2.0;
    o->interp = true;
}

static bool parse_aspect(const char *s, int *mode, double *aspect)
{
    if (!strcmp(s, "window")) {
        *mode = MODERN_ASPECT_WINDOW;
        return true;
    }
    double a = 0, b = 0;
    if (sscanf(s, "%lf:%lf", &a, &b) == 2 || sscanf(s, "%lfx%lf", &a, &b) == 2) {
        if (a <= 0 || b <= 0) return false;
        *mode = fabs(a / b - 4.0 / 3.0) < 1e-6 ? MODERN_ASPECT_ORIGINAL : MODERN_ASPECT_FIXED;
        *aspect = a / b;
        return true;
    }
    if (sscanf(s, "%lf", &a) == 1 && a > 0) {
        *mode = fabs(a - 4.0 / 3.0) < 1e-6 ? MODERN_ASPECT_ORIGINAL : MODERN_ASPECT_FIXED;
        *aspect = a;
        return true;
    }
    return false;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

bool modern_arg(int argc, char **argv, int *i)
{
    const char *a = argv[*i], *v = *i + 1 < argc ? argv[*i + 1] : NULL;
    if (!strcmp(a, "--modern")) A.preset = true;
    else if (!strcmp(a, "--classic")) A.classic = true;
    else if (!strcmp(a, "--interp")) A.interp = 1;
    else if (!strcmp(a, "--no-interp")) A.interp = 0;
    else if (!strcmp(a, "--fullscreen")) A.full = 1;
    else if (!strcmp(a, "--res") && v) A.res = clampi(atoi(v), 1, 8), ++*i;
    else if (!strcmp(a, "--view-dist") && v) A.view = clampd(atof(v), 1.0, 8.0), ++*i;
    else if (!strcmp(a, "--interp-alpha") && v) g_modern.test_alpha = clampd(atof(v), 0.0, 1.0), ++*i;
    else if (!strcmp(a, "--aspect") && v) {
        if (!parse_aspect(v, &A.aspect_mode, &A.aspect)) fprintf(stderr, "--aspect %s: use W:H or window\n", v);
        ++*i;
    } else if (!strcmp(a, "--window") && v) {
        if (sscanf(v, "%dx%d", &A.w, &A.h) != 2) A.w = A.h = 0;
        ++*i;
    } else return false;
    return true;
}

static const char *settings_path(void)
{
    static char p[1024];
    plat_config_path(p, sizeof p, "modern.cfg");
    return p;
}

void modern_load_settings(void)
{
    if (A.classic) return;
    FILE *f = fopen(settings_path(), "rb");
    if (!f) return;
    char line[256];
    modern_opts o = g_modern;
    bool pre = false;
    struct { char k[32], v[64]; } kv[32];
    int n = 0;
    while (fgets(line, sizeof line, f) && n < 32) {
        char *c = strchr(line, '#');
        if (c) *c = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (sscanf(line, " %31s", kv[n].k) != 1 || sscanf(eq + 1, " %63s", kv[n].v) != 1) continue;
        if (!strcmp(kv[n].k, "modern")) pre = atoi(kv[n].v) != 0;
        else n++;
    }
    fclose(f);
    if (pre) preset(&o);
    for (int i = 0; i < n; i++) {
        const char *k = kv[i].k, *v = kv[i].v;
        if (!strcmp(k, "res")) o.res = clampi(atoi(v), 1, 8);
        else if (!strcmp(k, "aspect")) parse_aspect(v, &o.aspect_mode, &o.aspect);
        else if (!strcmp(k, "view_dist")) o.view = clampd(atof(v), 1.0, 8.0);
        else if (!strcmp(k, "interp")) o.interp = atoi(v) != 0;
        else if (!strcmp(k, "fullscreen")) o.fullscreen = atoi(v) != 0, g_cfg_full = true;
        else if (!strcmp(k, "window")) sscanf(v, "%dx%d", &o.win_w, &o.win_h);
        else fprintf(stderr, "%s: unknown key %s\n", settings_path(), k);
    }
    g_modern = o;
}

/* started for a controller on the couch, where there is no window to manage: RecompLauncher's
 * Big Picture mode, or Steam's Gaming Mode / Big Picture (Steam Deck: SteamGamepadUI=1 under
 * gamescope). Full screen then, unless modern.cfg names fullscreen (fullscreen = 0 keeps a window). */
static bool couch_mode(void)
{
    const char *m = getenv("RECOMPLAUNCHER_MODE"), *s = getenv("SteamGamepadUI");
    return (m && !strcmp(m, "bigpicture")) || (s && !strcmp(s, "1")) || getenv("GAMESCOPE_WAYLAND_DISPLAY");
}

void modern_args_apply(void)
{
    if (A.classic) {
        double ta = g_modern.test_alpha;
        g_modern = (modern_opts){1, MODERN_ASPECT_ORIGINAL, 4.0 / 3.0, 1.0, false, 0, 0, false, ta};
    }
    if (A.preset) preset(&g_modern);
    if (A.res) g_modern.res = A.res;
    if (A.aspect_mode >= 0) g_modern.aspect_mode = A.aspect_mode, g_modern.aspect = A.aspect > 0 ? A.aspect : g_modern.aspect;
    if (A.view > 0) g_modern.view = A.view;
    if (A.interp >= 0) g_modern.interp = A.interp;
    if (A.w > 0 && A.h > 0) g_modern.win_w = A.w, g_modern.win_h = A.h;
    if (A.full >= 0) g_modern.fullscreen = A.full;
    else if (!g_cfg_full && couch_mode()) g_modern.fullscreen = true;
}

static bool configured(void)
{
    return g_modern.res > 1 || g_modern.aspect_mode != MODERN_ASPECT_ORIGINAL || g_modern.view != 1.0 || g_modern.interp;
}

bool modern_on(void) { return !g_off && configured(); }

void modern_toggle(void)
{
    if (!configured()) return;
    g_off = !g_off;
    g_valid = false;
    rhd_cut();
}

void modern_window_size(int *w, int *h)
{
    *w = g_modern.win_w, *h = g_modern.win_h;
    if (*w > 0 && *h > 0) return;
    *w = *h = 0;
    if (g_modern.aspect_mode == MODERN_ASPECT_FIXED) *h = 720, *w = (int)lround(720 * g_modern.aspect);
    else if (g_modern.aspect_mode == MODERN_ASPECT_WINDOW) *h = 720, *w = 1280;
}

/* ------------------------------------------------------------------ frames */
static bool interp_live(void) { return g_modern.interp && !plat_is_headless(); }

static int canvas_vw(void)
{
    double a = 4.0 / 3.0;
    if (g_modern.aspect_mode == MODERN_ASPECT_FIXED) a = g_modern.aspect;
    else if (g_modern.aspect_mode == MODERN_ASPECT_WINDOW) {
        int w = 0, h = 0;
        plat_window_size(&w, &h);
        a = w > 0 && h > 0 ? (double)w / h : 16.0 / 9.0;
    }
    int vw = (int)lround(240.0 * a / 2.0) * 2; /* one original pixel is 1.2 times as tall as wide */
    return clampi(vw, SCREEN_W, 1280);
}

/* draw the hi-res view of the captured frame at alpha */
static bool render_hd(double alpha)
{
    int vw = canvas_vw(), s = clampi(g_modern.res, 1, 8);
    size_t need = (size_t)vw * (size_t)s * 200u * (size_t)s;
    if (need > g_hd_cap) {
        uint8_t *a = realloc(g_hd, need), *b;
        if (!a) return false;
        g_hd = a;
        b = realloc(g_out, need);
        if (!b) return false;
        g_out = b;
        g_hd_cap = need;
    }
    g_hvw = vw, g_hs = s;
    memset(g_hd, 0, need);
    rhd_target t = {g_hd, s, vw, g_modern.view};
    rhd_render(&t, g_world, alpha);
    return true;
}

void modern_frame_begin(void)
{
    if (modern_on()) g_render_snapshot = g_snap;
    memset(g_cover, 0, sizeof g_cover);
}

void modern_cover(int x, int y)
{
    if (x >= 0 && x < SCREEN_W && y >= 0 && y < SCREEN_H) g_cover[y * SCREEN_W + x] = 1;
}

void modern_cut(void) { rhd_cut(); }
void modern_invalidate(void) { g_valid = false; }

void modern_frame_render(rworld *w, const rcamera *cam)
{
    g_render_snapshot = NULL;
    if (!modern_on()) {
        g_valid = false;
        return;
    }
    rhd_capture(w, cam);
    g_world = w;
    g_vp[0] = cam->vx, g_vp[1] = cam->vy, g_vp[2] = cam->vw, g_vp[3] = cam->vh;
    g_t_prev = g_t_cur;
    g_t_cur = plat_ticks_ns();
    g_valid = interp_live() || render_hd(1.0);
}

static double alpha_now(void)
{
    if (!interp_live() || !g_t_prev || g_t_cur <= g_t_prev) return 1.0;
    return clampd((double)(plat_ticks_ns() - g_t_cur) / (double)(g_t_cur - g_t_prev), 0.0, 1.0);
}

/* the composite of fb into g_out; returns its width */
static int compose(const framebuffer *fb, int dx, int dy)
{
    const uint8_t *F = fb->pixels, *S = g_snap;
    int s = g_hs, VW = g_hvw, ox = (VW - SCREEN_W) / 2, W = VW * s;
    int vx = g_vp[0], vy = g_vp[1], vw = g_vp[2], vh = g_vp[3];
    bool full = vx == 0 && vw == SCREEN_W;
    /* the sides of rows outside the 3D view (the instrument panel): one plain colour, the most
     * common non-black one in the panel's outer columns (black when there is nothing else) */
    int hist[256] = {0}, side = 0;
    for (int y = 0; y < SCREEN_H; y++)
        if (y < vy || y >= vy + vh)
            for (int x = 0; x < SCREEN_W; x++)
                if (x < 8 || x >= SCREEN_W - 8) hist[F[y * SCREEN_W + x]]++;
    for (int c = 1; c < 256; c++)
        if (hist[c] > hist[side] || !side) side = hist[c] ? c : side;
    /* the panel's top edge (the coaming over the 3D view at the window's edges) continues
     * straight out: rows above the panel where the edge column is 2D down to the panel */
    int top[2] = {vy + vh, vy + vh};
    if (full && vy + vh < SCREEN_H)
        for (int k = 0; k < 2; k++) {
            int x = k ? SCREEN_W - 1 : 0;
            for (int y = vy + vh - 1; y >= vy && y >= vy + vh - 32; y--) {
                int i = y * SCREEN_W + x;
                if (F[i] == S[i]) break;
                top[k] = y;
            }
        }
    static uint8_t col[1280];
    static bool hd[1280];
    for (int y = 0; y < SCREEN_H; y++) {
        bool rowv = y >= vy && y < vy + vh;
        for (int x = 0; x < VW; x++) {
            int lx = x - ox;
            if (lx >= 0 && lx < SCREEN_W) {
                int i = y * SCREEN_W + lx;
                hd[x] = rowv && lx >= vx && lx < vx + vw && F[i] == S[i] && !g_cover[i];
                col[x] = F[i];
            } else {
                hd[x] = rowv && full && y < top[lx >= SCREEN_W];
                col[x] = (uint8_t)side;
            }
        }
        for (int r = 0; r < s; r++) {
            size_t o = ((size_t)y * s + r) * (size_t)W;
            for (int x = 0; x < VW; x++) {
                if (hd[x]) memcpy(g_out + o + (size_t)x * s, g_hd + o + (size_t)x * s, (size_t)s);
                else memset(g_out + o + (size_t)x * s, col[x], (size_t)s);
            }
        }
    }
    if (dx || dy) { /* the screen shake: the picture moves left / up, black comes in */
        int H = SCREEN_H * s, sx = dx * s, sy = dy * s;
        for (int y = 0; y < H; y++) {
            uint8_t *row = g_out + (size_t)y * W;
            if (y + sy < H) {
                const uint8_t *src = g_out + (size_t)(y + sy) * W;
                memmove(row, src + sx, (size_t)(W - sx));
                memset(row + W - sx, 0, (size_t)sx);
            } else {
                memset(row, 0, (size_t)W);
            }
        }
    }
    return W;
}

bool modern_present(const framebuffer *fb, int dx, int dy)
{
    if (!modern_on() || !g_valid || !g_world) return false;
    if (interp_live() && !render_hd(alpha_now())) return false;
    int W = compose(fb, dx, dy);
    plat_present_canvas(g_out, W, SCREEN_H * g_hs, fb->palette);
    g_t_present = plat_ticks_ns();
    return true;
}

int modern_screenshot(const framebuffer *fb, int dx, int dy, const char *path)
{
    if (!modern_on() || !g_valid || !g_world) return 0;
    if (g_modern.test_alpha >= 0 && !render_hd(g_modern.test_alpha)) return 0;
    else if (g_modern.test_alpha < 0 && interp_live() && !render_hd(alpha_now())) return 0;
    int W = compose(fb, dx, dy);
    plat_screenshot_canvas(g_out, W, SCREEN_H * g_hs, fb->palette, path);
    if (g_modern.test_alpha >= 0) render_hd(1.0);
    return 1;
}

bool modern_idle(const framebuffer *fb, int dx, int dy)
{
    if (!modern_on() || !g_valid || !interp_live()) return false;
    int hz = plat_refresh_hz();
    uint64_t period = 1000000000ull / (uint64_t)(hz > 0 ? hz : 60);
    if (plat_ticks_ns() - g_t_present >= period) modern_present(fb, dx, dy);
    else plat_delay(1);
    return true;
}
