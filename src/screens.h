/* Front-end screens (ported from seg 2f5e). */
#ifndef SU_SCREENS_H
#define SU_SCREENS_H
#include <stdbool.h>

#include "platform.h"

/* Copy-protection glossary check copy_protection_quiz 2f5e:2574. Returns true if passed; false
 * after three wrong answers (the original then quits with strings.bin entry 0x85) or when the
 * window is closed. The word is random(0x9f) of the game's RNG; seed != 0 reseeds it first.
 * auto_answer: draw and accept immediately (headless/testing). */
bool screen_protect(framebuffer *fb, unsigned seed, bool interactive, const char *shot);

#endif
