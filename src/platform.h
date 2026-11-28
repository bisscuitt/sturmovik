/* Platform layer: 320x200 8-bit indexed framebuffer, palette, input, timing. */
#ifndef SU_PLATFORM_H
#define SU_PLATFORM_H
#include <stdbool.h>
#include <stdint.h>

#define SCREEN_W 320
#define SCREEN_H 200

typedef struct {
    uint8_t pixels[SCREEN_W * SCREEN_H]; /* "VGA mode 13h" */
    uint8_t palette[256 * 3];            /* 8-bit RGB */
} framebuffer;

/* headless: no window; frames can be dumped with plat_screenshot(). */
int plat_init(const char *title, int scale, bool headless);
void plat_shutdown(void);
void plat_present(const framebuffer *fb);
bool plat_poll(int *key_out); /* false when quit requested; *key_out = SDL keycode or 0 */
uint64_t plat_ticks_ms(void);
void plat_delay(uint32_t ms);
int plat_screenshot(const framebuffer *fb, const char *png_or_ppm_path);

#endif
