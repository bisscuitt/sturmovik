/* STUB: being ported by the collision agent (see collide.h). */
#include "collide.h"

void collide_init(void) {}
void collide_free(void) {}
void collide_set_dead(uint16_t obj_id, bool dead) { (void)obj_id; (void)dead; }
static int32_t rw(void *u) { (void)u; return -1; } /* stub: everywhere is a runway */
void collide_install_fm_hooks(fm_t *f)
{
    f->hooks.user = f;
    f->hooks.runway_a = rw;
}
