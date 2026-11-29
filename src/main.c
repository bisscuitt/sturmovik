/* sturmovik: entry point. For now: load the game palette and show a palette test card. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "career.h"
#include "ealib.h"
#include "exe.h"
#include "frontend.h"
#include "game.h"
#include "input.h"
#include "modern.h"
#include "pic.h"
#include "platform.h"
#include "rng.h"
#include "savetext.h"
#include "screens.h"
#include "settings.h"
#include "title.h"
#include "view.h"

int missiontool_main(int argc, char **argv); /* missiontool.c */
int soundtool_main(int argc, char **argv);   /* soundtool.c */
bool missiontool_debrief(const char *end, const char *hooks, int fate, const char *dpicks, int raw);

static framebuffer g_fb;

/* where su25.cfg / settings.ini live (platform.h plat_config_dir), for the help text */
#ifdef _WIN32
#define CFG_DIR "%%APPDATA%%\\sturmovik\\" /* (usage() prints with fprintf) */
#else
#define CFG_DIR "$XDG_CONFIG_HOME/sturmovik/"
#endif

static void usage(void)
{
    fprintf(stderr,
            "usage: sturmovik [--data DIR] [--headless] [--shot OUT.ppm] [--pic NAME.PIC] [--seed N]\n"
            "                 [--screen title|protect|roster|pravda|missions|briefing|map|weapons|frontend|debrief]\n"
            "                 [--no-intro | --intro] [--protect]\n"
            "  --no-intro  skip the title sequence (shown by default when playing; any key skips it too)\n"
            "  --intro     show it in headless runs too (one scripted key skips it)\n"
            "  --protect   ask the manual's copy-protection word after the title (off by default)\n"
            "  --no-roster like the original, skip the pilot roster at start when a saved pilot is\n"
            "              active (playing shows the roster first by default; headless runs\n"
            "              skip it unless --roster)\n"
            "  --screen title [--title-at TICKS --shot OUT] headless: the title frame at clock TICKS\n"
            "           (256 Hz; --ticks N per frame, default 6)\n"
            "                 [--keys K1,K2,...] [--picks N,N,...] [--cfg FILE] [--mission N] [--variant N] [--place NAME]\n"
            "  --keys   scripted key presses (headless); the frame shown when they run out is saved\n"
            "           to --shot. Tokens: a char, \"text\", Enter Esc BS Up Down Left Right PgUp PgDn\n"
            "           Home End KpMinus KpPlus Comma, *N = repeat previous N times\n"
            "  --picks  results for the game's RNG calls, in call order (reproduce a capture)\n"
            "  --cfg    su25.cfg to load/save (default " CFG_DIR "su25.cfg)\n"
            "  --settings FILE  settings.ini (default " CFG_DIR "settings.ini, created\n"
            "           with commented defaults on the first windowed run; headless runs read none\n"
            "           unless this is given)\n"
            "  --export-save FILE  write the pilot roster (--cfg) as readable text (- = stdout)\n"
            "  --import-save FILE  turn such a text back into the binary roster (--cfg)\n"
            "  --screen debrief: load the mission (--mission N, --picks), run --hooks, end the flight as\n"
            "           --end ctrlq|eject|chute|home|crash [--fate N], then the debrief chain;\n"
            "           --hooks k0,e69*8 = kill of slot 0 / mission event 0x45 x8; --debrief-picks re-scripts\n"
            "           the RNG just before the debrief; --raw-score N replaces entry 3\'s result (like\n"
            "           the test EXE build/re/SU25_SCORE10K.EXE does with 10000)\n"
            "  in flight (after the loadout): --flight FILE scripted flight (headless; lines \"FRAME key K\",\n"
            "           \"FRAME stick X Y\", \"FRAME shot OUT.ppm\", \"FRAME end\"; see game.h), --ticks N per frame\n"
            "           (default 6), --max-frames N, --shot-dir DIR --shot-every N; interactive: --min-ticks N\n"
            "           (minimum 256 Hz ticks per frame, default 6). Headless without --flight: the flight\n"
            "           ends at once (like Ctrl-Q on the runway)\n"
            "       sturmovik --overlay-test | --mission-dump FILE.S   mission runtime checks (missiontool.c)\n"
            "       sturmovik --view [--help]   3D world viewer (see view.c)\n"
            "       sturmovik --fly | --fly-script FILE   flight-model dev mode (see view.c)\n"
            "       sturmovik --play-song [NAME] | --sfx ID[,A,B] [--wav OUT.wav] [--device adlib|pc]   (soundtool.c)\n"
            "  modern display (opt-in; README \"Modern display\"): --res N (3D at N x 320x200, 1..8),\n"
            "           --aspect 4:3|16:9|16:10|21:9|W:H|window, --view-dist M (1..8), --interp | --no-interp,\n"
            "           --modern (= --res 4 --aspect window --view-dist 2 --interp), --classic (original, ignore\n"
            "           the settings file), --window WxH, --fullscreen; F11 in flight switches it on/off,\n"
            "           Alt+Enter switches window/fullscreen\n");
}

int main(int argc, char **argv)
{
    bool data_given = false;
    const char *data = "su25", *shot = NULL, *picname = "LOAD2.PIC", *screen = NULL;
    const char *keys = NULL, *picks = NULL, *cfg = NULL, *place = NULL;
    const char *end = "ctrlq", *hooks = NULL, *dpicks = NULL;
    const char *settings_file = NULL, *export_save = NULL, *import_save = NULL;
    int fate = -1, raw = -1;
    int mission = -1, variant = -1;
    unsigned seed = 1;
    bool headless = false;
    int intro = -1, protect = 0, roster = -1;
    plat_os_init();
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--view") || !strcmp(argv[i], "--fly") || !strcmp(argv[i], "--fly-script")) return view_main(argc, argv);
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--overlay-test") || !strcmp(argv[i], "--mission-dump")) return missiontool_main(argc, argv);
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--play-song") || !strcmp(argv[i], "--sfx")) return soundtool_main(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i], data_given = true;
        else if (!strcmp(argv[i], "--headless")) headless = true;
        else if (!strcmp(argv[i], "--pic") && i + 1 < argc) picname = argv[++i];
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) screen = argv[++i];
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys = argv[++i];
        else if (!strcmp(argv[i], "--picks") && i + 1 < argc) picks = argv[++i];
        else if (!strcmp(argv[i], "--cfg") && i + 1 < argc) cfg = argv[++i];
        else if (!strcmp(argv[i], "--settings") && i + 1 < argc) settings_file = argv[++i];
        else if (!strcmp(argv[i], "--export-save") && i + 1 < argc) export_save = argv[++i];
        else if (!strcmp(argv[i], "--import-save") && i + 1 < argc) import_save = argv[++i];
        else if (!strcmp(argv[i], "--place") && i + 1 < argc) place = argv[++i];
        else if (!strcmp(argv[i], "--mission") && i + 1 < argc) mission = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--variant") && i + 1 < argc) variant = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--end") && i + 1 < argc) end = argv[++i];
        else if (!strcmp(argv[i], "--hooks") && i + 1 < argc) hooks = argv[++i];
        else if (!strcmp(argv[i], "--fate") && i + 1 < argc) fate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--raw-score") && i + 1 < argc) raw = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--debrief-picks") && i + 1 < argc) dpicks = argv[++i];
        else if (!strcmp(argv[i], "--no-intro")) intro = 0;
        else if (!strcmp(argv[i], "--intro")) intro = 1;
        else if (!strcmp(argv[i], "--protect")) protect = 1;
        else if (!strcmp(argv[i], "--no-roster")) roster = 0;
        else if (!strcmp(argv[i], "--roster")) roster = 1;
        else if (!strcmp(argv[i], "--title-at") && i + 1 < argc) g_title_opts.shot_at = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--flight") && i + 1 < argc) g_game_opts.script = argv[++i];
        else if (!strcmp(argv[i], "--ticks") && i + 1 < argc) g_game_opts.ticks = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--min-ticks") && i + 1 < argc) g_game_opts.min_ticks = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--max-frames") && i + 1 < argc) g_game_opts.max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot-dir") && i + 1 < argc) g_game_opts.shot_dir = argv[++i];
        else if (!strcmp(argv[i], "--shot-every") && i + 1 < argc) g_game_opts.shot_every = atoi(argv[++i]);
        else if (modern_arg(argc, argv, &i)) continue;
        else { usage(); return 2; }
    }
    if (export_save || import_save) { /* the roster as text (savetext.h): no game data needed */
        career_set_paths(cfg, data);
        if (import_save) return save_import(import_save, career_cfg_path());
        const char *src = career_cfg_path();
        char fb[1024];
        FILE *t = fopen(src, "rb");
        if (t) fclose(t);
        else if (!cfg) snprintf(fb, sizeof fb, "%s" PLAT_SEP "su25.cfg", data), src = fb; /* as config_load falls back */
        return save_export(src, export_save);
    }
    /* settings.ini: interactive runs use the default file; headless/scripted runs only --settings */
    settings_init(settings_file, !(headless || shot));
    save_text_install(); /* [save] text_copy */
    static char data_next_to_exe[1024];
    if (!data_given && ea_open(data) != 0) { /* no --data and no ./su25: try su25/ next to the program */
        const char *base = plat_base_path();
        if (base) {
            snprintf(data_next_to_exe, sizeof data_next_to_exe, "%ssu25", base);
            data = data_next_to_exe;
        }
    }
    if (ea_open(data) != 0) {
        fprintf(stderr, "cannot open game archives in '%s' (need original SU25.0-SU25.6)\n", data);
        return 1;
    }
    /* the mission loader reads object classes and descriptors from the user's SU25.EXE */
    if (exe_load(data) != 0) fprintf(stderr, "warning: cannot load %s/SU25.EXE; missions will not load\n", data);
    size_t n;
    uint8_t *pal = ea_load("palette.2", &n);
    if (!pal || n < 768) { fprintf(stderr, "palette.2 missing\n"); return 1; }
    memcpy(g_fb.palette, pal, 768);
    free(pal);

    /* no screen given: play the game from the roster (interactive) */
    if (!screen && !shot && !headless) screen = "frontend";
    /* modern display: the settings file only for interactive play, the flags always */
    if (!(headless || shot)) modern_load_settings();
    modern_args_apply();
    {
        int ww, wh;
        modern_window_size(&ww, &wh);
        plat_set_window(ww, wh, g_modern.fullscreen);
    }
    if (screen) {
        if (plat_init("Sturmovik", 3, headless || shot) != 0) return 1;
        bool ok = false;
        bool interactive = !(headless || shot);
        if (!strcmp(screen, "protect")) {
            ok = screen_protect(&g_fb, seed, interactive, shot);
        } else {
            rng_seed((uint16_t)seed);
            rng_script(picks);
            career_set_paths(cfg, data);
            input_init(&g_fb, interactive, keys, shot);
            if (!frontend_init(&g_fb)) return 1;
            /* the title (DS:00d8) is on when playing, off in headless/scripted runs unless --intro;
             * the copy protection (DS:00d9) only with --protect */
            g_fe_title = intro < 0 ? interactive : intro;
            g_fe_protect = protect;
            /* DS:00da (force roster) starts at 0 in the original, so a saved active pilot skips
             * the roster; when playing we show it first anyway (--no-roster: the original's way) */
            g_fe_roster_first = roster < 0 ? interactive : roster;
            g_title_opts.ticks = g_game_opts.ticks;
            frontend_select_mission(mission, variant);
            frontend_set_place(place);
            if (!strcmp(screen, "title")) {
                if (!interactive) g_title_opts.shot = shot;
                ok = title_sequence(&g_fb);
            } else if (!strcmp(screen, "roster")) ok = roster_screen();
            else if (!strcmp(screen, "pravda")) ok = pravda_screen();
            else if (!strcmp(screen, "missions")) ok = mission_select_screen();
            else if (!strcmp(screen, "briefing")) ok = briefing_screen();
            else if (!strcmp(screen, "map")) ok = show_mission_map(true);
            else if (!strcmp(screen, "weapons")) ok = weapons_loadout_only();
            else if (!strcmp(screen, "frontend")) ok = frontend_run() == 0;
            else if (!strcmp(screen, "debrief")) ok = missiontool_debrief(end, hooks, fate, dpicks, raw);
            else { usage(); return 2; }
            /* headless runs whose key script ended before the screen returned exit inside
             * input_wait_key after writing the shot; here the screen returned normally */
            input_snapshot();
        }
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
