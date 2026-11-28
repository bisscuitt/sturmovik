# Missions (`*.S`, `scenario.bin`)

Generated with `tools/mission.py --asm build/assets build/missions`. That writes one
`build/missions/<NAME>.txt` per mission (title, objectives, placed objects, briefing and debriefing
text, call scan) and `build/missions/summary.md`. The container itself is described in
[`world.md`](world.md).

## scenario.bin

The mission menu has 31 records of 60 bytes each:

```
char name[45]      menu text, NUL padded
char file[13]      "recon.s" ...
u8   0
u8   campaign mask: 1 = 1991, 2 = 1992, 4 = 1993, 0xFF = practice (free flight)
```

The list order is the campaign order: 10 missions each for 1991, 1992 and 1993, then practice.

## Mission layer (on top of the container)

* `0x87` sets the in-game title. It is often a working name: "GIG EM", "DIE HARD", "GET GORBY".
* `0x84 n` picks one of `n` random variants. Objects with attribute `0x84 v` exist only in
  variant `v`. Missions with variants also have one briefing per variant.
* **Targets** are the objects that carry attribute **0x85** (sets object flag bit 2). In TANKS these are
  exactly the four vehicles of each group. The extra escorts are gated by difficulty
  (`0x82`/`0x83`) and are not targets.
* **Slots:** attribute **0x86 n** (n < 5) registers the object in mission slot n: DS:e3c6[n] = object,
  DS:e3d0[n] = name index (the picked location's name), position for mode 6. The anchor is usually a
  `type 0x02` "no object" at a random location of type 7 (or 6/5), and the group is positioned with
  mode 6 relative to it. The mission code's kill hook gets the slot index of a destroyed object, and
  template code `05 nn` prints slot nn's place name.
* The `0x43` objects (`u8 index, name`) are the map waypoints, in index order (TAKEOFF = 0, LANDING
  last); the `0x28` objects repeat the names into a list the game never reads.

## Trailer blob: mission overlay

The trailer is one blob of 922–6763 bytes, loaded as a code segment:

```
u16 entry[4]       offsets of 4 far functions (each: push bp; ...; mov cs:[8],ds; DS=CS; ...; retf)
u16 saved_ds       cs:0008  (written by every entry)
u8  state[]        cs:000A.. state bytes set by the handlers
... briefing text, code, debriefing text pool, main logic
```

* **entry 0** `(char far *dst, int *slots, int variant, int rand, int year)` copies the briefing into
  `dst`. It uses either `mov si,imm; mov cx,imm; rep movsb` (one text) or offset and length tables
  indexed by `2*variant`; no shipped overlay reads the other arguments. The engine runs it in
  `src/overlay.c`; `mission.py` follows the operands to extract each briefing statically.
* **entries 1 and 2** are small handlers. Entry 1 often stores its argument or sets `cs:000A`, sometimes
  dispatching through a jump table (`jmp cs:[bx+tbl]`). Entry 2 is often empty.
* Between the end of entry 2 and entry 3 sits the **debriefing pool**: success, partial-success and
  failure messages, often one set per variant. Each message begins with template code `07` (the
  fate/landing story), and entry 3 appends the tail `02 06 02 08 02 09 00` (section break, mission and
  total score, promotion + medals + PERSONNEL REPORT, aircraft damage report).
* **entry 3** `(char far *dst, int landing, int year)` picks the debriefing from the state bytes and
  returns the raw score (1000 success, 500 partial, 0 failure). Examples: RECON = 8 events 0x45
  (camera photos of a locked objective) and target slot 0 untouched; TANKS = 4 slot kills (500 for 1..3); ESCORT = event 0
  (pickup) and no kill.
* Text control bytes: `01` paragraph break, `0A` newline, `05 nn` insert place name `nn`.
* **Calls:** there are **no `call`/`lcall`/`int` instructions** in any of the 31 overlays. The
  overlays are self-contained: the EXE calls the four entries (docs/re/subsystems.md sec. 5 has the
  ABI), and the entries only read and write their own segment and the caller-supplied buffers.
* Flags in the command stream: `0x8a` (FREE.S) disables scoring and the end picture; `0x8b`
  (SHIP.S) debriefs even a dead pilot (event 0x46) and shows "square" instead of "brag".

## Summary

Targets are the objects with attribute 0x85. When the type has a different display name, the
summary uses the display name from the class table. Counts add up all variants: for example,
BARGE ×5 means one barge per variant.

| # | mission (scenario.bin) | file | campaign | in-game title | variants | targets (attr 0x85) | waypoints |
|---|---|---|---|---|---|---|---|
| 0 | Fly Low-Altitude Reconnaissance | `RECON.S` | 1991 | SNAPSHOT | 3 | FACTORY ×1, HANGAR ×1, AMMO DUMP ×1 | FACTORY, HANGAR, AMMO DUMP |
| 1 | Eliminate Terrorist Operatives I | `TFOOT1.S` | 1991 | BAD GUYS | - | S-60 ×1, TRUCK ×3 | TERRORISTS |
| 2 | Sink Munitions Barge | `BARGE.S` | 1991 | SINK IT | 5 | BARGE ×5 | BARGE |
| 3 | Destroy Artillery Site | `ARTIL.S` | 1991 | GIG EM | - | S-23 ×5 | ARTILLERY |
| 4 | Attack Armored Infantry Unit | `ARMTROOP.S` | 1991 | BAG THE armtroopS | 2 | M-113 ×5, BMP-2 ×3 | M113'S, BMP2's |
| 5 | Ambush Tank Division | `TANKS.S` | 1991 | GET THE TANKS | 2 | M-1 ABRAMS ×1, M-2 BRADLEY ×3, T-80 ×1, BMP-2 ×3 | ARMOR GROUP |
| 6 | Search and Destroy Truck Convoy | `CONVOY.S` | 1991 | STOP THE TRUCK | - | TRUCK ×3 | CONVOY START, CONVOY END |
| 7 | Bomb Terrorist Bunkers | `BUNKER.S` | 1991 | BAG THE BUNKERS | 2 | BUNKER ×6 | BUNKERS |
| 8 | Strike Occupied Industrial Building | `DIEHARD.S` | 1991 | DIE HARD | 5 | OFFICES ×5 | BUILDING |
| 9 | Escort Rescue Operations | `ESCORT.S` | 1991 | GET GORBY | - | – | PICKUP SPOT |
| 10 | Eliminate Terrorist Operatives II | `TFOOT2.S` | 1992 | Radar | - | RADAR VEHICLE ×1, MAN WITH AK-47 ×1, TRUCK ×2 | RADAR SITE |
| 11 | Destroy Arms Factory | `FACTORY.S` | 1992 | Arms Factory | - | FACTORY ×1 | ARMS FACTORY |
| 12 | Bomb Fuel Dump | `FUEL.S` | 1992 | FUEL DUMP | - | LNG GAS TANK ×4 | FUEL DUMP |
| 13 | Block Terrorist Ground Support | `BRIDGE.S` | 1992 | BRIDGE | 5 | BRIDGE ×5 | BRIDGE |
| 14 | Intercept AWACS Plane | `AWAC.S` | 1992 | DOUBLE TAKE | - | AWACS ×1 | AWAC ORIGIN, ENEMY DEST |
| 15 | Escort Commercial Airliner | `IL86.S` | 1992 | BIG BROTHER | - | – | SCHLIEBEN |
| 16 | Protect Ejected Pilots Until Rescue | `PILOTS.S` | 1992 | PROTECTOR | - | PILOT ×2 | PILOTS |
| 17 | Support Su-25 Air Strike | `SUPPORT.S` | 1992 | SUPPORT | - | T-80 ×4 | TANKS |
| 18 | Search and Destroy Escorted Truck Convoy | `CONVOY2.S` | 1992 | TRUCKING | - | TRUCK ×3 | TRUCK ORIGIN, TRUCK DEST |
| 19 | Repel Terrorist Offensive | `ASSAULT.S` | 1992 | LAST TRY | - | COMMAND VEHICLE ×1, M-113 ×4 | LAND ASSAULT |
| 20 | Eliminate Terrorist Operatives III | `TFOOT3.S` | 1993 | Radar | - | SA-9 STRELLA SAM ×1, T-80 ×2, BMP-2 ×2 | SAM SITE |
| 21 | Clear Flight Corridor | `SAMS.S` | 1993 | SAM HUNT | - | SA-9 STRELLA SAM ×4 | TORGAU, JUTERBOG |
| 22 | Intercept Terrorist Leader | `INTERCEP.S` | 1993 | TERROR LIFT | - | UH-60 BLACKHAWK ×1 | RADE, WURZEN |
| 23 | Destroy Command Post | `BUNKER3.S` | 1993 | HEADQUARTERS | - | BUNKER ×4, UH-60 BLACKHAWK ×1 | HEADQUARTERS |
| 24 | Protect Soviet Air Base | `REPEL.S` | 1993 | FULL SKIES | - | A-10 THUNDERBOLT ×1, AH-64 APACHE ×1, UH-60 BLACKHAWK ×1, KA-34 URAGAN ×1 | – |
| 25 | Attack Terrorist Air Base | `AIRPORT.S` | 1993 | AIRPORT STRIKE | 2 | A-10 THUNDERBOLT ×2, F-16 FALCON ×2, F-117 STEALTH ×4 | AIRFIELD |
| 26 | Bomb Ammunition Storage Facility | `AMMO.S` | 1993 | AMMO DUMP | - | AMMO DUMP ×5 | AMMO DUMP |
| 27 | Search and Destroy Stealth Fighters | `F117.S` | 1993 | TERROR LIFT | - | F-117 STEALTH ×2 | KROPSTADT, TORGAU |
| 28 | Rescue President's Plane | `GORBY.S` | 1993 | SAVE GORBY | - | MIG-29 STREKAYEA ×4 | HILLMERSDORF, HIRSCHFELD, SCHWEINITZ |
| 29 | Strike Terrorist Headquarters | `SHIP.S` | 1993 | SINK IT | 5 | CARGO SHIP ×5 | SHIP |
| 30 | Practice: Su-25 Stormovik Flight Simulator | `FREE.S` | practice | FREE FLIGHT | - | – | – |
