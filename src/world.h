/* World / mission containers (*.w campaign worlds, *.S missions), docs/formats/world.md.
 * Parsed like load_scenario_file 1068:81d2; positions resolved into a flat object list. */
#ifndef SU_WORLD_H
#define SU_WORLD_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t type;   /* 0..8 */
    uint8_t name;   /* name index (types 1..7), else 0xff */
    bool used;
    int32_t x, z;   /* world units */
} wloc;

/* One object record of the command stream, unresolved. */
typedef struct {
    uint8_t type;            /* object type (index into the EXE type table 3b78:0002) */
    uint8_t mode;            /* position mode 0..6 */
    int32_t pos[3];          /* mode 0/1: absolute; 4/5/6: relative offset */
    uint8_t loc_type;        /* mode 2 */
    uint8_t rel_slot;        /* mode 6 */
    uint16_t heading;        /* attr 0x80 (1/8 degree), 0 if absent */
    int16_t variant;         /* attr 0x84, -1 if absent */
    int16_t slot;            /* attr 0x86, -1 if absent */
    int16_t name;            /* attr 0x88, -1 if absent */
    uint8_t gate;            /* bit0: attr 0x82 (only tier 0), bit1: attr 0x83 (only tier < 3) */
    bool target;             /* attr 0x85 */
    const char *text;        /* types 0x28 / 0x43 */
} wrec;

typedef struct {
    char name[16];
    uint8_t *data;
    int nloc, nrec, nnames;
    wloc *loc;
    wrec *rec;
    char **names;
    const char *title;       /* 0x87 */
    int variant_count;       /* 0x84 n (random variant) */
    bool populate;           /* 0x85 seen */
    const uint8_t *blob;     /* first trailer blob (mission code), may be NULL */
    int blob_len;
} wfile;

int wfile_load(const char *name, wfile *out); /* from the EALIB archives */
void wfile_free(wfile *w);

/* A placed object in world space. */
typedef struct {
    uint8_t type;
    int32_t x, y, z;         /* world units (the engine stores them <<8 as s32 with 8 fraction bits) */
    uint16_t heading;
    uint16_t desc;           /* model descriptor (DS offset in the EXE), 0 = none */
    bool target;
    bool global;             /* dynamic class object (aircraft, helicopters, trucks): world global list */
} wobj;

typedef struct {
    int n, cap;
    wobj *o;
    bool have_start;
    int32_t start[3];        /* player start (type 0x00) */
    uint16_t start_heading;
    int32_t landing[3];
} wscene;

/* Build a scene from a world file (*.w) and optionally a mission (*.S) with the mission loader
 * (mission_load in mission.c, a port of load_scenario_file 1068:81d2; the world argument only
 * selects nothing more than the year does).
 * variant: mission variant (0x84), tier: difficulty tier DS:e667, year: campaign year 0..2,
 * seed: rng.c seed for random locations and the 0x85 location population. */
int wscene_build(wscene *sc, wfile *world, wfile *mission, int variant, int tier, int year, unsigned seed);
void wscene_free(wscene *sc);

/* EXE object-type table 3b78:0002: kind (0 class, 1 scenery, other = none) and descriptor. */
uint16_t wtype_descriptor(uint8_t type, int *kind);

#endif
