/* F12 key-help overlay (not in the original): the keyboard and gamepad controls drawn over
 * the paused game; any key closes it and the screen underneath is restored. */
#ifndef SU_HELP_H
#define SU_HELP_H
#include "game.h"

#define KEY_F12 0x8600 /* BIOS extended code for F12 (F11 = 0x8500) */

void help_draw(uint8_t *pixels); /* draw the overlay into a 320x200 frame */
void help_show(game_t *g);       /* draw, wait for a key, restore */
#endif
