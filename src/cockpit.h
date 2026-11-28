/* Cockpit: cockpit_load 1068:c6aa (cp_frg2.pic, *.msk masks, gauge windows, layout DS:2d7a),
 * cockpit_reload c1f6, cockpit_reset c792, draw_cockpit c7b3 (instruments: ADI, altimeter,
 * airspeed, compass, fuel, engine, gear/flap/warning lights, weapons panel c864, displays c3e3),
 * cockpit_blit_frame d748 / cockpit_blit_overlay d790, cockpit_free c759.
 *
 * Frame order on MCGA (game_main 1068:1299..13d9, DS:dcf3 bit 1 clear):
 *   if draw_cockpit: cockpit_frame_begin()   (first cockpit frame: reload/reset + blit frame)
 *   render_view (viewport DS:b26e = 0,0,320,131), hud_draw
 *   if draw_cockpit: cockpit_frame_end()     (draw_cockpit, blit frame, blit overlay) */
#ifndef SU_COCKPIT_H
#define SU_COCKPIT_H
#include <stdbool.h>

#include "game.h"

bool cockpit_load(game_t *g);        /* c6aa */
void cockpit_free(void);             /* c759 */
void cockpit_reset(game_t *g);       /* c792 (after the menu, map, Ctrl-R) */
void cockpit_frame_begin(game_t *g); /* 1068:12a0..12e5 */
void cockpit_frame_end(game_t *g);   /* 1068:138f..13d6 */

#endif
