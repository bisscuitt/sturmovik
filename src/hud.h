/* Head-up display: hud_init 1068:b0c0, draw_hud 1068:b1ae (heading tape, speed/altitude ladders,
 * G, weapon/ammo line, messages, "<< OBJECTIVE >>"), HUD colour DS:e6d9 (h/H keys),
 * hud messages (hud_message_4s / _n). Draws into the frame after render_view (game_main 1068:138c). */
#ifndef SU_HUD_H
#define SU_HUD_H
#include "game.h"

void hud_init(game_t *g);            /* 1068:b0c0 (game_main 1068:0341) */
void hud_draw(game_t *g);            /* 1068:b1ae */
void hud_color_next(void);           /* 'h' 1068:b120 */
void hud_color_prev(void);           /* 'H' 1068:b13b */
void hud_message(const char *text, int seconds);

#endif
