/* Front-end screens of segment 2f5e: roster, Pravda, mission select, briefing, map, loadout. */
#ifndef SU_FRONTEND_H
#define SU_FRONTEND_H
#include <stdbool.h>

#include "platform.h"

/* One-time setup: fonts, strings.bin, cfg. */
bool frontend_init(framebuffer *fb);

bool roster_screen(void);            /* 2f5e:2266; true = Enter (pilot accepted) */
bool pravda_screen(void);            /* 2f5e:17ad; true = Enter */
bool mission_select_screen(void);    /* 2f5e:111e; true = Enter */
bool briefing_screen(void);          /* 1068:7494 -> 2f5e:0126 (text pages only) */
bool show_mission_map(bool briefing);
void map_set_player(int32_t x, int32_t z, int heading); /* in-flight marker: the player object *//* 2f5e:1ba8 */
bool weapons_loadout_screen(void);   /* 2f5e:3616 (map preview, then the loadout) */
/* weapons loadout without the map preview (for --screen weapons) */
bool weapons_loadout_only(void);

/* mission_debrief 1068:7529: overlay entry 3, score_mission, brag/solitude/funeral/square picture,
 * then the MISSION OUTCOME report (promotion offer first). The mission must have been loaded
 * (briefing_screen or frontend_run) and g_career.fate/landing set (mission_evaluate_end). */
bool debrief_screen(void);

/* [title] -> [copy protection] -> roster -> Pravda -> mission select -> briefing -> map ->
 * loadout -> flight -> debrief (game_main). Returns 0 when the window was closed, 1 on quit. */
int frontend_run(void);
/* game_main's DS:00d8 (title sequence 2f5e:2c44) and DS:00d9 (copy protection 2f5e:2574) */
extern bool g_fe_title, g_fe_protect, g_fe_roster_first;

/* selected mission (scenario.bin record) */
extern char g_mission_file[16]; /* DS:e5c3 */
extern int g_mission_variant;
/* preselect scenario.bin record / briefing variant for direct --screen use (-1 = default/random) */
void frontend_select_mission(int index, int variant);
/* force the place name used by briefings (template code 5) */
void frontend_set_place(const char *name);
/* mission_init + briefing text for the selected mission (done by briefing_screen otherwise) */
bool frontend_load_mission(void);

/* edit_text_line 2f5e:276c: white field at (x,y) w px wide; returns false on Esc */
bool edit_text_line(int x, int y, int w, char *s);
/* popup_ask_key 2ea2:0aab: centred one-line popup, waits for a key */
int popup_ask_key(const char *msg);
/* draw_rank_and_medals 2f5e:0940 (roster: career ribbons; else this mission's medals) */
void draw_rank_and_medals(bool roster);

#endif
