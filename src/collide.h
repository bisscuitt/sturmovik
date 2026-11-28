/* Collision and surface queries (seg 32e6) + the FM's runway/home hooks (1068:7c52/7d7e/7cdb).
 * STUB: being ported by the collision agent. */
#ifndef SU_COLLIDE_H
#define SU_COLLIDE_H
#include <stdbool.h>
#include <stdint.h>

#include "fm.h"

void collide_init(void);
void collide_free(void);
void collide_set_dead(uint16_t obj_id, bool dead);
void collide_install_fm_hooks(fm_t *f);

#endif
