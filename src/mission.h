/* Mission data needed by the front end: briefing text, waypoints and place names.
 *
 * The briefing text is produced by the mission overlay (.S trailer blob) entry 0, which only does
 * `rep movsb` of one of N texts (docs/formats/missions.md); we extract it statically.
 *
 * Waypoints and place names come from the placement stream (1068:81d2). This is a simplified
 * loader for the front end only: it resolves positions of mode 0/1/2/4/5/6 objects, picks
 * random unused locations with random(count) in table order, and takes place names from the
 * location's name byte. The real loader belongs to the gameplay stage. */
#ifndef SU_MISSION_H
#define SU_MISSION_H
#include <stdbool.h>
#include <stdint.h>

#define MAX_WAYPOINTS 8

typedef struct {
    int32_t x, z; /* world units as in the files (s24); in memory the game keeps them <<8 */
    char name[16];
} waypoint;

typedef struct {
    char file[16];
    int year;
    int variants;      /* 0x84 n (0 = none) */
    int variant;
    char title[48];    /* 0x87 */
    int nwaypoints;    /* DS:e3d5 */
    waypoint wp[MAX_WAYPOINTS]; /* DS:e3d7 (+ names DS:e407) */
    uint8_t wp_landing[MAX_WAYPOINTS];
    int32_t start_x, start_z, start_heading; /* player start (type 0x00) */
    const char *place[16]; /* names for template code 5 nn (slot nn) */
    char briefing[0x578];
} mission_info;

extern mission_info g_mission;

/* Load mission file (e.g. "recon.s") for campaign year (0..2). variant < 0: random.
 * place_override: if non-NULL, every place name resolves to it. */
bool mission_load(const char *file, int year, int variant, const char *place_override);

#endif
