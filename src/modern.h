/* Modern display options (Phase 4): higher-resolution 3D, widescreen, longer view distance and
 * interpolated frames, all opt-in. Without any of them (and always in headless runs unless the
 * flags are given) nothing here runs and the game is the original, pixel for pixel.
 *
 * How a frame is made (game.c): the original renderer draws the 3D view at 320x200 as always
 * (that picture drives the game and the 2D layers); g_render_snapshot keeps a copy of it before
 * the 2D layers; render_hd.c draws the same world into the hi-res canvas. At present time every
 * original pixel the 2D layers left untouched (frame == snapshot, and not covered by a cockpit
 * frame piece: modern_cover) inside the 3D viewport shows
 * the hi-res 3D, every other pixel is the 2D layer, scaled up nearest-neighbour. On a wide canvas
 * the 320-pixel layers sit in the middle; the 3D view fills the sides, and rows outside the 3D
 * viewport (the instrument panel) get a plain fill in the panel's main colour. */
#ifndef SU_MODERN_H
#define SU_MODERN_H
#include <stdbool.h>

#include "platform.h"
#include "render.h"

enum { MODERN_ASPECT_ORIGINAL = 0, MODERN_ASPECT_FIXED = 1, MODERN_ASPECT_WINDOW = 2 };

typedef struct {
    int res;            /* 3D resolution: multiple of 320x200 (1..8) */
    int aspect_mode;    /* MODERN_ASPECT_* */
    double aspect;      /* display width / height for MODERN_ASPECT_FIXED (e.g. 16/9) */
    double view;        /* view distance multiplier (1 = original) */
    bool interp;        /* draw frames between simulation steps (interactive only) */
    int win_w, win_h;   /* window size (0 = default) */
    bool fullscreen;
    double test_alpha;  /* headless test aid: shots drawn at this interpolation alpha (< 0 = off) */
} modern_opts;

extern modern_opts g_modern;

/* command line: consumes argv[*i] (and its value) if it is a modern option; returns false if not.
 * --res N, --aspect 4:3|16:9|16:10|21:9|W:H|window, --view-dist M, --interp, --no-interp,
 * --modern (preset), --classic (everything original, ignore the settings file), --window WxH,
 * --fullscreen, --interp-alpha A (headless test aid) */
bool modern_arg(int argc, char **argv, int *i);
/* the settings file $XDG_CONFIG_HOME/sturmovik/modern.cfg (key = value lines: res, aspect,
 * view_dist, interp, window, fullscreen, modern); for interactive runs, before the command line
 * options are applied (call modern_args_apply after it) */
void modern_load_settings(void);
/* apply the command-line options collected by modern_arg (they override the settings file) */
void modern_args_apply(void);
/* any modern option set (and not switched off with F11) */
bool modern_on(void);
/* F11 in flight: switch between the modern and the original display (when configured) */
void modern_toggle(void);
/* window size for plat_set_window (from the options) */
void modern_window_size(int *w, int *h);

/* ---- per frame (game.c) ---- */
/* before the frame's main render_view: arms the 3D snapshot */
void modern_frame_begin(void);
/* right after it (hidden subject still hidden): captures the poses and, without
 * interpolation, draws the hi-res view */
void modern_frame_render(rworld *w, const rcamera *cam);
/* the next frame starts a new interpolation interval (view switch) */
void modern_cut(void);
/* nothing valid to composite (a 2D-only screen took the framebuffer); cleared by the next frame */
void modern_invalidate(void);
/* present / write the composite of fb (the frame with its 2D layers, before the screen shake),
 * shifted by the shake (dx, dy in original pixels); they return false/0 when there is no modern
 * frame to show (the caller then takes the plain 320x200 path) */
bool modern_present(const framebuffer *fb, int dx, int dy);
int modern_screenshot(const framebuffer *fb, int dx, int dy, const char *path);
/* interactive frame pacing with interpolation: while waiting for the next simulation step,
 * show in-between frames at the display rate; returns false if it did nothing (caller sleeps) */
bool modern_idle(const framebuffer *fb, int dx, int dy);

/* the cockpit marks the pixels its frame pieces cover (always shown as 2D) */
void modern_cover(int x, int y);

#endif
