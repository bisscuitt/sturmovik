/* Cockpit (instrument panel), MCGA path: port of seg 1068 c06a..d884 and the gauge code 17a2..2150.
 *
 *   cockpit_load 1068:c6aa   cp_frg2.pic, the canopy/dashboard pieces (table DS:2d7a, d63a, masks
 *                            frg_m*.msk), misc2.pic, the three displays (c2f6: CMP compass, RWR scope,
 *                            HZ attitude ball), the needle gauges (1d2f: VSI, altimeter, airspeed)
 *   cockpit_reload c1f6      cp_frg2.pic into the back page
 *   cockpit_reset c792       forget what is on the screen (gauges, lamps, display timers)
 *   draw_cockpit c7b3        displays (c3e3), gauges (2030), RWR threat lamps (cfe7), lamps and
 *                            switches (d16f), weapons panel (c864)
 *   cockpit_blit_frame d748  re-capture the changing pieces (flag 2) from the visible page
 *   cockpit_blit_overlay d790  draw the canopy/dashboard pieces over the 3D view
 *   cockpit_free c759
 *
 * Pages. On MCGA the game renders into a back buffer (page 1) and gfx_present copies the dirty rows
 * of the clip rectangle to the screen (page 0). The cockpit draws its lamps, switches and needles
 * straight onto page 0 (cockpit_set_page_a d603, DS:2f9a = 1); the displays render on page 1 and
 * present only their own rectangle (c3e3); the frame pieces are blitted onto page 1 every frame and
 * the game's present at the end of the loop copies only the viewport rows 0..130 (DS:2d72). The
 * port keeps page 0 in cockpit.c and uses g->fb as page 1 while the frame is drawn;
 * cockpit_frame_end() then does the end-of-loop present and leaves page 0 in g->fb.
 *
 * Frame order on MCGA (game_main 1068:1299..13d9, DS:dcf3 bit 1 clear):
 *   if draw_cockpit: cockpit_frame_begin()   (first cockpit frame: reload/reset + capture pieces)
 *   render_view (viewport DS:b26e = 0,0,320,131), hud_draw
 *   if draw_cockpit: cockpit_frame_end()     (first frame: pieces + copy page; draw_cockpit, capture,
 *                                             pieces; present rows 0..130 = game_main 1068:1472)
 * game.c also: game_clock_resync() on the first cockpit frame (1068:12c0), and when the panel goes
 * off (draw_cockpit 1 -> 0, 1068:13de) black out row 199 (hline 0..319, colour 0). */
#ifndef SU_COCKPIT_H
#define SU_COCKPIT_H
#include <stdbool.h>
#include <stdint.h>

#include "game.h"

bool cockpit_load(game_t *g);        /* c6aa (after mission_apply_loadout; makes 3 random(0x40) calls) */
void cockpit_free(void);             /* c759 */
void cockpit_reset(game_t *g);       /* c792 (after the menu, map, Ctrl-R) */
void cockpit_frame_begin(game_t *g); /* 1068:12a0..12e5 */
void cockpit_frame_end(game_t *g);   /* 1068:138f..13d6 + the present 1068:1462..147e */

/* ---- state the cockpit reads that other stages own (not simulated yet; all 0 = healthy/quiet) ---- */
/* DS:e7e0..e7fd damage bytes (player_take_hit 1068:d901, damage_effects_tick dcbf; zeroed by d884).
 * The panel reads [6] (e7e6 > 1: instruments dead), [2]/[3]/[5]..., see cockpit.c. */
extern uint8_t g_damage[0x1e];
/* threat warning lamps (1068:ae9a..afcd): DS:e64c[4] radar illumination (3 s), DS:e66b[4] locks,
 * DS:e673[4] missiles in flight; the panel shows classes 0 and 2. */
extern uint8_t g_threat_illum[4];
extern int16_t g_threat_lock[4], g_threat_missile[4];
/* DS:e1e7 live projectiles (projectiles_update_all 1068:24a4): > 0 refreshes the RWR every frame */
extern int16_t g_live_projectiles;

/* damage hooks: c688 (display broken: 0 RWR, 1 HZ, 2 compass) and 1cf6/1d16 (gauges broken) */
void cockpit_break_display(int which);
void cockpit_break_gauges(void);
/* rwr_contact_add 1068:bdb1 (a new projectile appears on the RWR at once) */
void cockpit_rwr_add(robj *o);

#endif
