/* Front-end screens (ported from seg 2f5e). */
#ifndef SU_SCREENS_H
#define SU_SCREENS_H
#include <stdbool.h>

#include "platform.h"

/* Copy-protection glossary check (FUN_2f5e_2574). Returns true if passed.
 * auto_answer: draw and accept immediately (headless/testing). */
bool screen_protect(framebuffer *fb, unsigned seed, bool interactive, const char *shot);

#endif
