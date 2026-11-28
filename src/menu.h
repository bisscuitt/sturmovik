/* In-flight menu bar (seg 2d62): menubar_layout 000e, inflight_menu 068c (Esc), menus ?, SOUND,
 * CONTROL, VIEW, SIM; About box 0b0d; confirm_exit_to_dos 2ea2:0acf (Ctrl-C). */
#ifndef SU_MENU_H
#define SU_MENU_H
#include <stdbool.h>

#include "game.h"

void menu_init(game_t *g);          /* menubar_layout 2d62:000e */
/* Esc in flight. Returns false if the mission should end now (SIM menu "end mission"). */
bool menu_run(game_t *g);
/* Ctrl-C: true = quit the program */
bool menu_confirm_exit(game_t *g);

#endif
