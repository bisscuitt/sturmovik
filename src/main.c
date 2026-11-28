/* sturmovik: entry point. For now: load the game palette and show a palette test card. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ealib.h"
#include "pic.h"
#include "platform.h"
#include "screens.h"
#include "view.h"

static framebuffer g_fb;

static void usage(void)
{
    fprintf(stderr, "usage: sturmovik [--data DIR] [--headless] [--shot OUT.ppm] [--pic NAME.PIC] [--screen protect] [--seed N]\n"
                    "       sturmovik --view [--help]   3D world viewer (see view.c)\n");
}

int main(int argc, char **argv)
{
    const char *data = "su25", *shot = NULL, *picname = "LOAD2.PIC", *screen = NULL;
    unsigned seed = 1;
    bool headless = false;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--view")) return view_main(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--headless")) headless = true;
        else if (!strcmp(argv[i], "--pic") && i + 1 < argc) picname = argv[++i];
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) screen = argv[++i];
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else { usage(); return 2; }
    }
    if (ea_open(data) != 0) {
        fprintf(stderr, "cannot open game archives in '%s' (need original SU25.0-SU25.6)\n", data);
        return 1;
    }
    size_t n;
    uint8_t *pal = ea_load("palette.2", &n);
    if (!pal || n < 768) { fprintf(stderr, "palette.2 missing\n"); return 1; }
    memcpy(g_fb.palette, pal, 768);
    free(pal);

    if (screen) {
        if (plat_init("Sturmovik", 3, headless || shot) != 0) return 1;
        bool ok = false;
        if (!strcmp(screen, "protect")) ok = screen_protect(&g_fb, seed, !(headless || shot), shot);
        plat_shutdown();
        ea_close();
        return ok ? 0 : 1;
    }

    picture pic;
    if (pic_load(picname, &pic) == 0) {
        pic_blit(&pic, g_fb.pixels, SCREEN_W, SCREEN_H, (SCREEN_W - pic.w) / 2, (SCREEN_H - pic.h) / 2, -1);
        pic_free(&pic);
    } else {
        fprintf(stderr, "cannot load %s, showing palette\n", picname);
        for (int y = 0; y < SCREEN_H; y++)
            for (int x = 0; x < SCREEN_W; x++)
                g_fb.pixels[y * SCREEN_W + x] = (uint8_t)((y * 16 / SCREEN_H) * 16 + x * 16 / SCREEN_W);
    }

    if (plat_init("Sturmovik", 3, headless || shot) != 0) return 1;
    if (shot) {
        plat_screenshot(&g_fb, shot);
    } else {
        int key;
        while (plat_poll(&key) && key != 27) {
            plat_present(&g_fb);
            plat_delay(16);
        }
    }
    plat_shutdown();
    ea_close();
    return 0;
}
