/* Sound dev tool: render the original music / sound effects to WAV (or play them).
 *
 *   sturmovik --play-song [NAME.SNG] [--wav OUT.wav] [--seconds S] [--loops N]
 *   sturmovik --sfx ID[,A,B] [--wav OUT.wav] [--seconds S]
 *   common: [--data DIR] [--device adlib|pc] [--log REGS.txt]
 *
 * Without --wav the sound goes to the default audio device (platform.h).  --log writes every OPL
 * register write (or PIT/speaker change) as "tick reg value" lines, the format
 * tests/sound/drvtrace.py produces from the same driver under unicorn. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ealib.h"
#include "platform.h"
#include "sound.h"
#ifdef STURMOVIK_CLASSIC_WIN
#include "hwsound_win32.h"
#include "settings.h"
#endif

static void put32(FILE *f, uint32_t v) { fputc(v & 0xff, f), fputc(v >> 8 & 0xff, f), fputc(v >> 16 & 0xff, f), fputc(v >> 24, f); }
static void put16(FILE *f, uint16_t v) { fputc(v & 0xff, f), fputc(v >> 8, f); }

static int write_wav(const char *path, const int16_t *s, size_t n, int rate)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite("RIFF", 1, 4, f);
    put32(f, (uint32_t)(36 + n * 2));
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 1);
    put32(f, (uint32_t)rate);
    put32(f, (uint32_t)rate * 2);
    put16(f, 2);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, (uint32_t)(n * 2));
    for (size_t i = 0; i < n; i++) put16(f, (uint16_t)s[i]);
    fclose(f);
    return 0;
}

int soundtool_main(int argc, char **argv)
{
    const char *data = "su25", *wav = NULL, *song = NULL, *sfx = NULL, *log = NULL;
    int device = SND_ADLIB, loops = 1;
    double seconds = -1;
    bool want_song = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--play-song")) {
            want_song = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') song = argv[++i];
        } else if (!strcmp(argv[i], "--sfx") && i + 1 < argc) sfx = argv[++i];
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) log = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--loops") && i + 1 < argc) loops = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--device") && i + 1 < argc) {
            const char *d = argv[++i];
            device = !strcmp(d, "pc") ? SND_PC : !strcmp(d, "adlib") ? SND_ADLIB : atoi(d);
        } else {
            fprintf(stderr, "usage: sturmovik --play-song [NAME] | --sfx ID[,A,B]  [--wav OUT] [--seconds S] [--loops N]\n"
                            "                 [--device adlib|pc] [--data DIR] [--log REGS.txt]\n");
            return 2;
        }
    }
    if (ea_open(data) != 0) {
        fprintf(stderr, "cannot open game archives in '%s'\n", data);
        return 1;
    }
    if (log) sound_log_writes(log);
#ifdef STURMOVIK_CLASSIC_WIN
    /* live playback on the classic Windows backend: the settings' [sound] hardware choice and
     * the real-OPL hook before the driver's init writes (the game does this in plat_init) */
    if (!wav) {
        settings_init(NULL, true);
        hwsound_setup();
    }
#endif
    if (!sound_init(device)) return 1;
    int id = -1, a = 0, b = 0;
    if (sfx) sscanf(sfx, "%i,%i,%i", &id, &a, &b);
    if (seconds < 0) seconds = want_song ? 600 : 20;
    int max_ticks = (int)(seconds * 256);

    if (!wav) { /* real-time playback */
        if (!sound_audio_open()) return 1;
        if (want_song) sound_song_play(song);
        else sfx_play_args(id, a, b);
        uint64_t t0 = plat_ticks_ms();
        while (plat_ticks_ms() - t0 < (uint64_t)(seconds * 1000)) {
            plat_delay(50);
            if (want_song ? (int)sound_song_loops() >= loops : !sfx_busy()) break;
        }
        plat_delay(300);
        sound_shutdown();
        ea_close();
        return 0;
    }

    size_t cap = (size_t)(max_ticks + 512) * 256, n = 0;
    int16_t *buf = malloc(cap * sizeof *buf);
    if (!buf) return 1;
    if (want_song) {
        if (!sound_song_play(song)) return 1;
    } else {
        sfx_play_args(id, a, b);
    }
    int tail = -1; /* ticks rendered after the end condition */
    for (int t = 0; t < max_ticks; t++) {
        n += (size_t)sound_render(buf + n, 1);
        bool end = want_song ? (int)sound_song_loops() >= loops : !sfx_busy();
        if (end && tail < 0) tail = 0;
        if (tail >= 0 && ++tail > 128) break; /* half a second of release */
    }
    if (want_song) sound_song_stop();
    n += (size_t)sound_render(buf + n, 64);
    sound_log_writes(NULL);
    int r = write_wav(wav, buf, n, sound_rate());
    fprintf(stderr, "%s: %.2f s\n", wav, (double)n / sound_rate());
    free(buf);
    sound_shutdown();
    ea_close();
    return r ? 1 : 0;
}
