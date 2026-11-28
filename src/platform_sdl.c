#include "platform.h"

#include <SDL3/SDL.h>
#include <stdio.h>

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static bool g_headless;
static SDL_Gamepad *g_pad;
static SDL_Joystick *g_joy;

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
    SDL_InitSubSystem(SDL_INIT_GAMEPAD); /* optional: analogue stick in flight */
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
    if (g_pad) SDL_CloseGamepad(g_pad);
    if (g_joy) SDL_CloseJoystick(g_joy);
    g_pad = NULL;
    g_joy = NULL;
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

/* Auto-repeat of Enter/Esc would skip whole screens (the original flushes the
 * BIOS buffer on screen entry); other keys keep repeating like DOS typematic. */
static bool drop_repeat(const SDL_KeyboardEvent *k)
{
    return k->repeat && (k->key == SDLK_RETURN || k->key == SDLK_KP_ENTER || k->key == SDLK_ESCAPE);
}

bool plat_poll(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return false;
        /* one key per call: later events stay queued for the next poll */
        if (e.type == SDL_EVENT_KEY_DOWN && !drop_repeat(&e.key)) {
            *key_out = (int)e.key.key;
            if (*key_out) break;
        }
    }
    return true;
}

static int dos_code(SDL_Keycode k, SDL_Keymod mod)
{
    bool shift = (mod & SDL_KMOD_SHIFT) != 0, ctrl = (mod & SDL_KMOD_CTRL) != 0;
    switch (k) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0d;
    case SDLK_ESCAPE: return 0x1b;
    case SDLK_BACKSPACE: return 0x08;
    case SDLK_TAB: return 0x09;
    case SDLK_UP: case SDLK_KP_8: return 0x4800;
    case SDLK_DOWN: case SDLK_KP_2: return 0x5000;
    case SDLK_LEFT: case SDLK_KP_4: return 0x4b00;
    case SDLK_RIGHT: case SDLK_KP_6: return 0x4d00;
    case SDLK_PAGEUP: case SDLK_KP_9: return 0x4900;
    case SDLK_PAGEDOWN: case SDLK_KP_3: return 0x5100;
    case SDLK_HOME: case SDLK_KP_7: return 0x4700;
    case SDLK_END: case SDLK_KP_1: return 0x4f00;
    case SDLK_KP_MINUS: return 0x4a00;
    case SDLK_KP_PLUS: return 0x4e00;
    default: break;
    }
    if (k >= 0x20 && k < 0x7f) {
        int c = (int)k;
        if (ctrl && c >= 'a' && c <= 'z') return c - 'a' + 1;
        if (shift) {
            static const char from[] = "1234567890-=[];'`\\,./", to[] = "!@#$%^&*()_+{}:\"~|<>?";
            if (c >= 'a' && c <= 'z') return c - 32;
            for (int i = 0; from[i]; i++)
                if (from[i] == c) return to[i];
        }
        return c;
    }
    return 0;
}

bool plat_poll_dos(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return false;
        if (e.type == SDL_EVENT_KEY_DOWN && !drop_repeat(&e.key)) {
            *key_out = dos_code(e.key.key, e.key.mod);
            if (*key_out) break;
        }
    }
    return true;
}

/* PC set-1 scancode for the keys kbd_get_key_nowait reports as scan<<8 (0x3b..0x53) */
static int pc_scan(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F10) return 0x3b + (sc - SDL_SCANCODE_F1);
    switch (sc) {
    case SDL_SCANCODE_HOME: case SDL_SCANCODE_KP_7: return 0x47;
    case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: return 0x48;
    case SDL_SCANCODE_PAGEUP: case SDL_SCANCODE_KP_9: return 0x49;
    case SDL_SCANCODE_KP_MINUS: return 0x4a;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: return 0x4b;
    case SDL_SCANCODE_KP_5: return 0x4c;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: return 0x4d;
    case SDL_SCANCODE_KP_PLUS: return 0x4e;
    case SDL_SCANCODE_END: case SDL_SCANCODE_KP_1: return 0x4f;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: return 0x50;
    case SDL_SCANCODE_PAGEDOWN: case SDL_SCANCODE_KP_3: return 0x51;
    case SDL_SCANCODE_INSERT: case SDL_SCANCODE_KP_0: return 0x52;
    case SDL_SCANCODE_DELETE: case SDL_SCANCODE_KP_PERIOD: return 0x53;
    default: return 0;
    }
}

static int game_code(const SDL_KeyboardEvent *k)
{
    int sc = pc_scan(k->scancode);
    if (sc) return sc << 8 | ((k->mod & SDL_KMOD_CTRL) ? 1 : (k->mod & SDL_KMOD_SHIFT) ? 2 : 0);
    int c = dos_code(k->key, k->mod);
    return c > 0xff ? 0 : c;
}

/* gamepad buttons -> the keys they stand for */
static int pad_code(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return ' ';           /* fire */
    case SDL_GAMEPAD_BUTTON_EAST: return 0x0d;           /* next target */
    case SDL_GAMEPAD_BUTTON_WEST: return 'g';            /* gear */
    case SDL_GAMEPAD_BUTTON_NORTH: return 'b';           /* wheel brakes */
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return 'q';   /* previous weapon */
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return 'w';  /* next weapon */
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return '6';         /* throttle +5% */
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return '`';       /* throttle -5% */
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return 'v';       /* airbrake */
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return 'z';      /* next waypoint */
    case SDL_GAMEPAD_BUTTON_BACK: return 0x1b;           /* menu */
    case SDL_GAMEPAD_BUTTON_START: return 0x10;          /* Ctrl-P pause */
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return 0x3f00;   /* F5 chase */
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return 0x3b00;  /* F1 cockpit */
    default: return 0;
    }
}

bool plat_poll_game(int *key_out)
{
    SDL_Event e;
    *key_out = 0;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: return false;
        case SDL_EVENT_KEY_DOWN:
            if (!drop_repeat(&e.key)) *key_out = game_code(&e.key);
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (!g_pad) g_pad = SDL_OpenGamepad(e.gdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (g_pad && SDL_GetGamepadID(g_pad) == e.gdevice.which) {
                SDL_CloseGamepad(g_pad);
                g_pad = NULL;
            }
            break;
        case SDL_EVENT_JOYSTICK_ADDED:
            if (!g_pad && !g_joy && !SDL_IsGamepad(e.jdevice.which)) g_joy = SDL_OpenJoystick(e.jdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: *key_out = pad_code(e.gbutton.button); break;
        case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
            if (g_joy && SDL_GetJoystickID(g_joy) == e.jbutton.which) *key_out = e.jbutton.button == 0 ? ' ' : e.jbutton.button == 1 ? 0x0d : 0;
            break;
        default: break;
        }
        if (*key_out) break;
    }
    return true;
}

bool plat_pad_axes(int *x, int *y)
{
    if (g_pad) {
        *x = SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFTX);
        *y = SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFTY);
        return true;
    }
    if (g_joy && SDL_GetNumJoystickAxes(g_joy) >= 2) {
        *x = SDL_GetJoystickAxis(g_joy, 0);
        *y = SDL_GetJoystickAxis(g_joy, 1);
        return true;
    }
    return false;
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
