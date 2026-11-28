/* Head-up display: port of hud_init 1068:b0c0, draw_hud 1068:b1ae and its call tree (MCGA path):
 *   heading tape draw_compass_tape ba58, altitude / speed ladders hud_draw_number_tape bbab,
 *   climb scale hud_draw_vsi b68c, throttle scale hud_draw_throttle b73b, "G:%d.%d", zoom "X2",
 *   weapon line "%s:%d" (names DS:1efc), waypoint arrow "<|" / " |>" / "<|>", target name and
 *   "<< OBJECTIVE >>", "T" (time x2), "STALL", the look marker (update_look_marker 1ec0:b2f0),
 *   the keyboard/mouse stick cursor hud_draw_stick_cursor ba09, the message line
 *   (hud_message_set b7ff / _4s b849 / _n b85d / hud_message_draw b871) and the windscreen bullet
 *   holes (gunsight_load b8a7, gunsight_draw b97f, hit b8de).
 * HUD colour DS:e6d9 (index) / DS:e6dd (colour word): per time of day from DS:253c at hud_init,
 * 'h'/'H' cycle it through palette 0..15.
 *
 * Drawn after render_view into the 3D viewport (clip = g->viewport, centre = the projection
 * centre), before the cockpit panel. Everything is drawn only while not ejected and while the HUD
 * is not damaged (DS:e7e5 <= 1); the message line, stick cursor and the instruments only in the
 * cockpit view (DS:d95b) or with the "HUD in outside views" option (cfg byte 9, DS:010f). */
#ifndef SU_HUD_H
#define SU_HUD_H
#include <stdint.h>

#include "game.h"

void hud_init(game_t *g);            /* 1068:b0c0 (game_main 1068:0341) */
void hud_free(void);                 /* 1068:b11b (gunsight_free b8c5) */
void hud_draw(game_t *g);            /* 1068:b1ae */
void hud_color_next(void);           /* 'h' 1068:b120 */
void hud_color_prev(void);           /* 'H' 1068:b13b */
/* hud_message_set 1068:b7ff: the original has hud_message_4s (4 s) and hud_message_n (1 s) */
void hud_message(const char *text, int seconds);
void hud_message_clear(void);        /* 1068:b7f9 */

/* DS:e6dd, the HUD colour word (colour | 0xff00); the targeting callback (target boxes 1068:3157)
 * and the cockpit displays (1068:c5cc) draw with it */
uint16_t hud_color_word(void);
/* DS:e6e5 = 1: recompute the look marker (update_look_marker 1ec0:b2f0) at the next hud_draw.
 * The original sets it at mission start, after the in-flight menu (1068:04e7) and in
 * set_view_mode (1068:16cc, before it zeroes the look angles). hud_draw also sets it by itself
 * when g->view_mode changes. Backspace (panel toggle) does NOT recompute it (original quirk). */
void hud_look_reset(void);
/* DS:e7e5: HUD damage; > 1 switches the HUD off (damage_effects_tick, not ported yet) */
void hud_set_damage(uint8_t level);
/* FUN_1068_b8de: a hit on the windscreen adds a bullet hole (and maybe a second one), at most 2
 * calls count; drawn by gunsight_draw b97f in the cockpit view. Uses the RNG like the original. */
void hud_windscreen_hit(void);

#endif
