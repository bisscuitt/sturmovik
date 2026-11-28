/* Mission overlay: the native 8086 code blob at the end of each *.S (docs/re/subsystems.md sec. 5).
 *
 * load_scenario_file 1068:81d2 copies the blob to offset 0 of a fresh far segment (far pointer
 * DS:0e80). It starts with u16 entry[4] (briefing, kill, event, debrief), cs:0008 holds the
 * caller's DS (cs:000a in ESCORT/IL86, cs:000b in AWAC/PILOTS) and the rest of the first bytes
 * the mission's state. The entries are MS C cdecl far functions
 * that only touch their own segment and the caller's buffers, so a small 8086 interpreter with a
 * fake memory runs them exactly as the original does:
 *
 *   seg BLOB  (CS = DS inside the entries)  the blob, persistent between calls
 *   seg GAME  the caller's DGROUP: only the mission slot table DS:e3c6 (5 object words) and the
 *             slot place-name bytes DS:e3d0[5] are filled in
 *   seg DST   the 0x578-byte text buffer of mission_briefing / mission_debrief
 *   seg STACK private stack
 *
 * Unknown opcodes and accesses outside these areas stop the run with a message on stderr. */
#ifndef SU_OVERLAY_H
#define SU_OVERLAY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OVL_TEXT_SIZE 0x578 /* far_alloc(0x578) in 1068:7494 / 1068:7529 */

typedef struct overlay overlay;

/* Copies the blob. Returns NULL if it is malformed (shorter than the entry table). */
overlay *overlay_create(const uint8_t *blob, size_t len);
void overlay_destroy(overlay *o);

/* entry 0, called by mission_briefing 1068:7494 with (dst, DS:e3c6, variant DS:b4a6, rand16(),
 * year DS:e668). slots: the 5 words of DS:e3c6 (nonzero = an object is registered), names: DS:e3d0. */
bool overlay_briefing(overlay *o, char dst[OVL_TEXT_SIZE], const uint16_t slots[5], const uint8_t names[5],
                      int variant, int rnd, int year);
/* entry 1, mission_notify_kill 1068:762a: index of the killed object in the slot table */
bool overlay_kill(overlay *o, int target_index);
/* entry 2, mission_notify_event 1068:765e */
bool overlay_event(overlay *o, int code);
/* entry 3, mission_debrief 1068:7529 with (dst, landing DS:e5f8, year DS:e668); returns the raw
 * score in AX (the EXE sign-extends it for score_mission). */
bool overlay_debrief(overlay *o, char dst[OVL_TEXT_SIZE], int landing, int year, int16_t *score);

/* the blob from cs:0008 on: the state bytes and the saved-DS word (at cs:0008 in most missions,
 * cs:000a in ESCORT/IL86, cs:000b in AWAC/PILOTS) */
const uint8_t *overlay_state(const overlay *o, size_t *len);

/* instruction statistics over all runs: opcode byte -> count (for the coverage check) */
const unsigned long *overlay_opcode_counts(void);
/* print a trace of every executed instruction to stderr */
void overlay_set_trace(bool on);

#endif
