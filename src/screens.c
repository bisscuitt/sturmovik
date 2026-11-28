#include "screens.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ealib.h"
#include "font.h"
#include "pic.h"
#include "rng.h"

/* VGA palette indices used by the front end */
enum { COL_BLACK = 0, COL_DKRED = 4, COL_WHITE = 15, COL_GREY = 7 };

/* strings2.bin: leading NUL, then NUL-separated English/Russian pairs (FUN_2f5e_2502/2532). */
typedef struct {
    uint8_t *data;
    size_t len;
    const char *str[400];
    int n;
} stringlist;

static int strings_load(const char *name, stringlist *sl)
{
    sl->data = ea_load(name, &sl->len);
    if (!sl->data) return -1;
    sl->n = 0;
    size_t i = 1; /* skip leading NUL */
    while (i < sl->len && sl->n < 400) {
        const char *s = (const char *)sl->data + i;
        size_t l = strnlen(s, sl->len - i);
        if (l == 0 || i + l >= sl->len) break;
        /* stop at the binary tail: require printable ASCII */
        bool ok = true;
        for (size_t k = 0; k < l; k++)
            if ((uint8_t)s[k] < 0x20 || (uint8_t)s[k] > 0x7F) ok = false;
        if (!ok) break;
        sl->str[sl->n++] = s;
        i += l + 1;
    }
    return 0;
}

bool screen_protect(framebuffer *fb, unsigned seed, bool interactive, const char *shot)
{
    font prop, cyr;
    picture clip;
    stringlist sl;
    if (font_load("prop.fnt", &prop) || font_load("CYRILLIC.FNT", &cyr) || pic_load("clipB2.pic", &clip) ||
        strings_load("strings2.bin", &sl)) {
        fprintf(stderr, "protect: missing assets\n");
        return false;
    }
    int pairs = sl.n / 2;
    /* r = random(0x9f) (2f5e:2627): only the first 159 of the 175 pairs can be asked */
    if (seed) rng_seed((uint16_t)seed);
    int pick = (int)rng_random(0x9f);
    if (pick >= pairs) pick = pairs ? pairs - 1 : 0;
    const char *english = sl.str[pick * 2], *russian = sl.str[pick * 2 + 1];

    bool passed = false;
    int tries = 0;
    char input[40] = {0};
    for (;;) {
        pic_blit(&clip, fb->pixels, SCREEN_W, SCREEN_H, 0, 0, -1);
        uint8_t *px = fb->pixels;
        font_draw(&prop, px, SCREEN_W, SCREEN_H, 0x20, 0x20, "Essential phrases for the Soviet attack pilot", COL_DKRED);
        font_draw(&prop, px, SCREEN_W, SCREEN_H, 0x20, 0x66, "In English means:", COL_BLACK);
        font_draw(&cyr, px, SCREEN_W, SCREEN_H, 0x30, 0x2a, "RUSSLP - AODMJKSLJK", COL_BLACK);
        font_draw(&cyr, px, SCREEN_W, SCREEN_H, 0x60, 0x38, "SMPCARB", COL_BLACK);
        font_draw(&cyr, px, SCREEN_W, SCREEN_H, 0x20, 0x4a, russian, COL_BLACK);
        /* input field (FUN_2f5e_276c): white bar y 140..148 over x 50..199, black underline at y 149,
         * 8x9 grey block cursor */
        for (int y = 140; y < 149; y++)
            for (int x = 50; x < 200; x++) px[y * SCREEN_W + x] = COL_WHITE;
        for (int x = 50; x < 200; x++) px[149 * SCREEN_W + x] = COL_BLACK;
        int cx = font_draw(&prop, px, SCREEN_W, SCREEN_H, 50, 140, input, COL_BLACK);
        for (int y = 140; y < 149; y++)
            for (int x = cx; x < cx + 8 && x < 200; x++) px[y * SCREEN_W + x] = COL_GREY;

        if (!interactive) {
            if (shot) plat_screenshot(fb, shot);
            fprintf(stderr, "protect: word #%d '%s' = '%s'\n", pick, russian, english);
            passed = true;
            break;
        }
        plat_present(fb);
        int key;
        if (!plat_poll(&key)) break;
        if (!key) { plat_delay(16); continue; }
        size_t l = strlen(input);
        if (key == '\r') {
            if (l && strcasecmp(input, english) == 0) { passed = true; break; }
            if (!l) continue; /* an empty answer does not count (2f5e:26b3) */
            input[0] = 0;
            if (++tries > 2) { /* three misses: fatal_exit(strings.bin[0x85]) */
                fprintf(stderr, "You have failed to answer this question correctly. "
                                "Please read your Su-25 Stormovik user's manual\n");
                break;
            }
        } else if (key == '\b') {
            if (l) input[l - 1] = 0;
        } else if (key == 27) {
            input[0] = 0; /* edit_text_line returns on Esc; the quiz asks again */
        } else if (key < 128 && isprint(key) && l + 1 < sizeof input) {
            input[l] = (char)key;
            input[l + 1] = 0;
        }
    }
    free(sl.data);
    pic_free(&clip);
    font_free(&prop);
    font_free(&cyr);
    return passed;
}
