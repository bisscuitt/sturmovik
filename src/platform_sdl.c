#include "platform.h"

#include <SDL3/SDL.h>
#include <stdio.h>

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static bool g_headless;

int plat_init(const char *title, int scale, bool headless)
{
    g_headless = headless;
    if (headless) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return -1;
    }
    if (headless) return 0;
    if (!SDL_CreateWindowAndRenderer(title, SCREEN_W * scale, SCREEN_H * scale * 6 / 5, SDL_WINDOW_RESIZABLE, &g_win, &g_ren)) {
        fprintf(stderr, "SDL window: %s\n", SDL_GetError());
        return -1;
    }
    /* 320x200 on a 4:3 CRT: stretch to 320x240 aspect */
    SDL_SetRenderLogicalPresentation(g_ren, SCREEN_W, SCREEN_H * 6 / 5, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_NEAREST);
    return 0;
}

void plat_shutdown(void)
{
    if (g_tex) SDL_DestroyTexture(g_tex);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    SDL_Quit();
}

void plat_present(const framebuffer *fb)
{
    if (g_headless) return;
    void *px;
    int pitch;
    if (!SDL_LockTexture(g_tex, NULL, &px, &pitch)) return;
    for (int y = 0; y < SCREEN_H; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)px + y * pitch);
        const uint8_t *src = fb->pixels + y * SCREEN_W;
        for (int x = 0; x < SCREEN_W; x++) {
            const uint8_t *c = fb->palette + src[x] * 3;
            row[x] = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
        }
    }
    SDL_UnlockTexture(g_tex);
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_tex, NULL, NULL);
    SDL_RenderPresent(g_ren);
}

bool plat_poll(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return false;
        if (e.type == SDL_EVENT_KEY_DOWN && !*key_out) *key_out = (int)e.key.key;
    }
    return true;
}

uint64_t plat_ticks_ms(void) { return SDL_GetTicks(); }
void plat_delay(uint32_t ms) { SDL_Delay(ms); }

int plat_screenshot(const framebuffer *fb, const char *path)
{
    /* PPM (P6), dependency free; convert with ImageMagick if needed */
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fwrite(fb->palette + fb->pixels[i] * 3, 1, 3, f);
    fclose(f);
    return 0;
}
